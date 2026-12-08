#pragma once

#include <algorithm>
#include <array>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <span>

#include "game/render/sector_reach.h"

/* The portal walk (0x8003A0F0) keeps a room only where the wedge through its portals reaches the screen, and the visible
 * loop (0x80041114) drops a room's polygon lying wholly beside that wedge's span. A ceiling seen over a wall is neither:
 * it shows the frame's clear colour. The rooms' spans are opened to the whole screen for the visible loop and the walk's
 * wedge is turned a little outward at every portal. A room only the wider walk reaches keeps its mesh and nothing else:
 * its objects are not drawn and the list the game reads afterwards holds the rooms of its own walk. */
namespace disruptor::portal_reach {

inline constexpr uint32_t kFullSpan = 320u;    /* the word of a span from 0 to 320: the right bound low, the left high */
inline constexpr uint32_t kMostRooms = 256u;   /* a room is a byte and the walk lists it once */
inline constexpr double kWedgeSlack = 6.0;     /* degrees: 3 left a corner open in one view of the hall, 6 closed it */
inline constexpr int32_t kLargestRay = 16384;  /* the walk's rays reached 1934 over three capsules */
inline constexpr uint32_t kFrameEdge = 320u;
inline constexpr int32_t kTurnGuard = 8;  /* squashed pixels a half heading step brings in at the frame's edge: 4.0 at 4:3, 6.2 at 32:9 */

/* A span's end at the frame's edge reaches its guard; an inner end stays where its portal put it. */
inline uint32_t turn_guarded_left(uint32_t left) {
    return left == 0u ? static_cast<uint32_t>(-kTurnGuard) : left;
}
inline uint32_t turn_guarded_right(uint32_t right) {
    return right == kFrameEdge ? kFrameEdge + kTurnGuard : right;
}
inline constexpr uint32_t kRoomByte = 4u;      /* of a visible list entry, the span word before it */
/* The heads the visible loop's object passes walk for a room: 0x8003BBE0, 0x8003C000, 0x8003CB38, a word a room each. */
inline constexpr std::array<uint32_t, 3> kObjectTables{0x80074024u, 0x80077BF4u, 0x80078004u};
inline constexpr uint32_t kSectorObjects = 8u; /* 0x8003B78C walks the list at this word of the room's sector */

struct Ray {
    int32_t x, z;
};

/* The walk's two rays as it passes them in $a0 to $a3: the left one turns from the right one the negative way. */
struct Wedge {
    Ray left, right;
};

constexpr int64_t turn(const Wedge &wedge) {
    return int64_t{wedge.left.x} * wedge.right.z - int64_t{wedge.left.z} * wedge.right.x;
}

inline Ray rotated(const Ray &ray, double radians) {
    const double cosine = std::cos(radians), sine = std::sin(radians);
    return {static_cast<int32_t>(std::lround(ray.x * cosine - ray.z * sine)),
            static_cast<int32_t>(std::lround(ray.x * sine + ray.z * cosine))};
}

constexpr bool usable(const Ray &ray) {
    return ray.x > -kLargestRay && ray.x < kLargestRay && ray.z > -kLargestRay && ray.z < kLargestRay;
}

/* The wedge with each ray turned `degrees` outward, or the same wedge when it is not one the walk builds. */
inline Wedge widened(const Wedge &wedge, double degrees) {
    if (turn(wedge) >= 0 || !usable(wedge.left) || !usable(wedge.right)) return wedge;
    const double radians = degrees * std::acos(-1.0) / 180.0;
    const Wedge wider{rotated(wedge.left, radians), rotated(wedge.right, -radians)};
    return turn(wider) < 0 ? wider : wedge;
}

constexpr bool ram_word(uint32_t address) { return (address & 0xFFE00003u) == 0x80000000u; }

constexpr int64_t cross(const Ray &one, const Ray &other) {
    return int64_t{one.x} * other.z - int64_t{one.z} * other.x;
}

/* The rays two wedges both hold, as the walk narrows its wedge to a portal (0x8003ABD0): turned the wrong way when none. */
constexpr Wedge overlap(const Wedge &one, const Wedge &other) {
    return {cross(one.left, other.left) >= 0 ? one.left : other.left,
            cross(one.right, other.right) <= 0 ? one.right : other.right};
}

inline constexpr uint32_t kHeading = 0x80077624u; /* a byte, the index of the two tables of signed halfwords */
inline constexpr uint32_t kCosines = 0x80057798u;
inline constexpr uint32_t kSines = 0x80057998u;

struct View {
    int32_t cosine, sine;
};

template <class Memory>
View view_at(const Memory &memory) {
    const uint32_t heading = memory.byte(kHeading);
    return {static_cast<int16_t>(memory.half(kCosines + 2u * heading)), static_cast<int16_t>(memory.half(kSines + 2u * heading))};
}

struct Column {
    int32_t x, ahead;
};

/* A ray on the screen as the walk puts it before the nudge near the eye, `centre` 160 left and 162 right (0x8003A4BC). */
template <typename Project>
Column column(const Ray &ray, const View &view, int32_t centre, Project project) {
    using sector_reach::difference, sector_reach::low, sector_reach::sum;
    const int32_t across = difference(low(view.cosine, ray.x), low(view.sine, ray.z)) >> 8;
    const int32_t ahead = std::max(sum(low(view.sine, ray.x), low(view.cosine, ray.z)) >> 8, 1);
    return {std::clamp(project(sum(low(across, 160) / ahead, centre)), 0, static_cast<int32_t>(kFullSpan)), ahead};
}

struct Span {
    int32_t left, right;
};
inline constexpr Span kWholeSpan{0, static_cast<int32_t>(kFullSpan)};

/* The span the walk gives a room it meets first with this wedge (0x8003A4A8..0x8003A698). */
template <typename Project>
Span measured(const Wedge &wedge, const View &view, Project project) {
    constexpr int32_t kFull = static_cast<int32_t>(kFullSpan);
    Column left = column(wedge.left, view, 160, project), right = column(wedge.right, view, 162, project);
    if (left.ahead < 128) left.x = std::max(left.x - 8, 0);
    if (right.ahead < 128) right.x = std::min(right.x + 8, kFull);
    return {left.x, right.x};
}

template <typename Project>
Ray fit_screen_edge(Ray inner, Ray outer, const View &view, int32_t centre, int32_t edge, Project project) {
    if (column(inner, view, centre, project).x == edge || column(outer, view, centre, project).x != edge) return inner;
    for (;;) {
        const Ray middle{std::midpoint(inner.x, outer.x), std::midpoint(inner.z, outer.z)};
        if (middle.x == inner.x && middle.z == inner.z) return outer;
        if (column(middle, view, centre, project).x == edge) outer = middle;
        else inner = middle;
    }
}

// The guest rounds the root's yaw to table entries, so fit any inset ray within the already widened walk.
template <typename Project>
Wedge viewport_wedge(const Wedge &root, const Wedge &wider, const View &view, Project project) {
    return {fit_screen_edge(root.left, wider.left, view, 160, 0, project),
            fit_screen_edge(root.right, wider.right, view, 162, static_cast<int32_t>(kFullSpan), project)};
}

/* Whether the walk lists a room it meets first with this wedge: not when the wedge lies wholly beside the screen (0x8003A69C). */
template <typename Project>
bool listed(const Wedge &wedge, const View &view, Project project) {
    const Span span = measured(wedge, view, project);
    return span.left < static_cast<int32_t>(kFullSpan) && span.right > 0; /* its exception under 9 ahead is inside the nudge's 128 */
}

/* Whether a face the mesh renderer keeps lies wholly beside a span, as its drop test (0x80046C1C) takes the corners' screen x. */
inline bool beside_span(const std::array<uint32_t, 4> &screen, int32_t left, int32_t right) {
    bool all_left = true, all_right = true;
    for (const uint32_t word : screen) {
        const int32_t x = static_cast<int16_t>(word & 0xFFFFu);
        all_left = all_left && x < left;
        all_right = all_right && x > right;
    }
    return all_left || all_right;
}

inline constexpr int32_t kBandFar = 1 << 20;  /* a band's side with no edge, as PSX_SUPPLEMENTAL_FAR */
inline constexpr Span kWholeFace{kBandFar, -kBandFar};

// These four panels beside console 02 span the portal through which their room was listed.
template <typename Read>
bool console_wall(uint32_t first, uint32_t second, uint32_t next_face, Read read) {
    constexpr std::array<uint32_t, 4> first_words{0x2609911Cu, 0x2789F12Cu, 0x284A2124u, 0x290A511Cu};
    constexpr std::array<uint32_t, 4> second_words{0x26C9D200u, 0x26498200u, 0x27C9E200u, 0x288A1200u};
    for (unsigned i = 0; i < first_words.size(); ++i) {
        if (first != first_words[i] || second != second_words[i]) continue;
        const uint32_t part = read(0x1F800054u);
        return ram_word(part) && part <= 0x80200000u - 0x760u && next_face == part + 1476u + 8u * i &&
               read(part) == 0x760FFu && read(part + 4u) == 0xE8u;
    }
    return false;
}

template <typename Read>
bool triton_arch_mesh(uint32_t mesh, Read read) {
    return ram_word(mesh) && mesh <= 0x80200000u - 0xA80u &&
           read(mesh) == 0xA80FFu && read(mesh + 4u) == 0x128u &&
           read(mesh + 0x494u) == 0x00002174u && read(mesh + 0x9F8u) == 0x1C08D300u;
}

constexpr bool triton_arch_face(uint32_t mesh, uint32_t next_face) {
    const uint32_t offset = next_face - mesh;
    return mesh != 0u && (offset & 7u) == 4u &&
           ((offset >= 0x49Cu && offset <= 0x674u) || (offset >= 0x9A4u && offset <= 0x9FCu));
}

// The Prison slope extends beyond the portal that lists it and needs ordinary depth against the sky.
template <typename Read>
bool prison_road_slope(uint32_t room, uint32_t mesh, Read read) {
    return room == 130u && ram_word(mesh) && mesh <= 0x80200000u - 0x478u && (read(0x80071518u) & 0xFFu) == 14u &&
           read(mesh) == 0x6C01u && read(mesh + 4u) == 0x10u && read(mesh + 0x474u) == 0x07C20368u;
}

/* Pinned corners cannot prove that a precisely projected near face stays inside its room. */
inline bool room_band(int32_t left, int32_t right, Span &band) {
    const bool past_left = left > 0;
    const bool past_right = right < static_cast<int32_t>(kFrameEdge);
    band = {past_left ? left : -kBandFar, past_right ? right : kBandFar};
    return past_left || past_right;
}

struct SourceSpan { Span comparison{}, band{}; bool inner = false; };

/* The visibility walk compresses the source wedge for a tilted view. Polygon bounds are in the actual source projection. */
inline SourceSpan source_span(Span measured, double visibility_factor) {
    const double scale = std::isfinite(visibility_factor) && visibility_factor > 0.0 ? std::clamp(visibility_factor, 0.05, 1.0) : 1.0;
    const auto left = [scale](int32_t x) { return static_cast<int32_t>(std::clamp(std::floor(160.0 + (x - 160.0) / scale),-double(kBandFar),double(kBandFar))); };
    const auto right = [scale](int32_t x) { return static_cast<int32_t>(std::clamp(std::ceil(160.0 + (x - 160.0) / scale),-double(kBandFar),double(kBandFar))); };
    SourceSpan result;
    result.comparison = {left(static_cast<int32_t>(turn_guarded_left(static_cast<uint32_t>(measured.left)))),
                         right(static_cast<int32_t>(turn_guarded_right(static_cast<uint32_t>(measured.right))))};
    result.band = {measured.left > 0 ? left(measured.left) : -kBandFar,
                   measured.right < static_cast<int32_t>(kFrameEdge) ? right(measured.right) : kBandFar};
    result.inner = measured.left > 0 || measured.right < static_cast<int32_t>(kFrameEdge);
    return result;
}

inline constexpr uint32_t kListedAt = 0x80076E64u; /* a byte a room: its entry in the visible list, 255 while unlisted */

/* The cross of a portal's ends seen from the camera, as the walk takes it at 0x8003ABF4: 0 when the camera stands on its line. */
constexpr int32_t facing(const sector_reach::Portal &portal, int32_t x, int32_t z) {
    using sector_reach::difference, sector_reach::low;
    return difference(low(difference(portal.second_x, x), difference(portal.first_z, z)),
                      low(difference(portal.second_z, z), difference(portal.first_x, x)));
}

inline constexpr uint32_t kObjects = 0x80071424u; /* $gp + 0x2D8, a word an object */
inline constexpr uint32_t kSectorDoor = 41u;      /* an object that ends the walk while both its bytes 1 and 5 are 0 */
inline constexpr uint32_t kSectorCompanions = 44u; /* two rooms the walk lists whole with a room it keeps (0x8003A748) */

/* What the walk finds in a room's sector once it keeps the room. */
struct Visit {
    bool loaded = true;
    bool door_open = true;
    std::array<uint32_t, 2> companions{sector_reach::kNoSector, sector_reach::kNoSector};
};

template <class Memory>
bool door_open_at(const Memory &memory, uint32_t sector) {
    const uint32_t door = memory.byte(sector + kSectorDoor);
    if (door == sector_reach::kNoSector) return true;
    const uint32_t object = memory.word(memory.word(kObjects) + 4u * door);
    return !ram_word(object) || memory.byte(object + 1u) != 0u || memory.byte(object + 5u) != 0u;
}

template <class Memory>
Visit visit_at(const Memory &memory, uint32_t room) {
    Visit visit;
    const auto loaded = [&memory](uint32_t other) { return memory.word(sector_reach::kSectors + 4u * other) != 0u; };
    const uint32_t sector = memory.word(sector_reach::kSectors + 4u * room);
    visit.loaded = sector != 0u;
    if (!ram_word(sector)) return visit;
    visit.door_open = door_open_at(memory, sector);
    const uint32_t first = memory.byte(sector + kSectorCompanions), second = memory.byte(sector + kSectorCompanions + 1u);
    if (first == sector_reach::kNoSector) return visit;
    if (loaded(first)) visit.companions[0] = first;
    if (second != sector_reach::kNoSector && loaded(second)) visit.companions[1] = second;
    return visit;
}

struct PresentationVisit {
    bool open = false;
    std::array<uint32_t, 2> companions{sector_reach::kNoSector, sector_reach::kNoSector};
};

constexpr bool ram_field(uint32_t address, uint32_t last_byte) {
    return ram_word(address) && address <= 0x801FFFFFu - last_byte;
}

template <class Memory>
bool presentation_open_sector(const Memory &memory, uint32_t sector) {
    if (!ram_field(sector, kSectorCompanions + 1u)) return false;
    const uint32_t door = memory.byte(sector + kSectorDoor);
    if (door == sector_reach::kNoSector) return true;
    const uint32_t objects = memory.word(kObjects);
    if (!ram_field(objects, 4u * door + 3u)) return false;
    const uint32_t object = memory.word(objects + 4u * door);
    return ram_field(object, 5u) && (memory.byte(object + 1u) != 0u || memory.byte(object + 5u) != 0u);
}

/* Missing pointers must not turn the original walk's optimistic visibility into depth authority. */
template <class Memory>
PresentationVisit presentation_visit_at(const Memory &memory, uint32_t room) {
    PresentationVisit visit;
    if (room >= kMostRooms || room == sector_reach::kNoSector) return visit;
    const uint32_t sector = memory.word(sector_reach::kSectors + 4u * room);
    visit.open = presentation_open_sector(memory, sector);
    if (!visit.open) return visit;
    const uint32_t first = memory.byte(sector + kSectorCompanions), second = memory.byte(sector + kSectorCompanions + 1u);
    if (first == sector_reach::kNoSector) return visit;
    const std::array<uint32_t, 2> companions{first, second};
    for (size_t i = 0; i < companions.size(); ++i) {
        const uint32_t companion = companions[i];
        if (companion != sector_reach::kNoSector &&
            presentation_open_sector(memory, memory.word(sector_reach::kSectors + 4u * companion)))
            visit.companions[i] = companion;
    }
    return visit;
}

/* By depth, the wedge the game's own walk is handed: what the wider walk is handed narrowed by the parent's own. */
class Sight {
public:
    /* Before any walk of a frame every room counts as seen. */
    void clear() {
        reach_.fill(Reach::Unknown);
        walked_ = false;
    }

    template <typename Lists>
    bool enter(uint32_t depth, uint32_t room, const Wedge &wedge, const Visit &visit, Lists lists) {
        return enter(depth, room, wedge, visit, lists, [](const Wedge &) { return kWholeSpan; });
    }

    /* The walk entering `room` at `depth` with `wedge`, before it is widened. `lists` is the game's test of a new room,
     * `measure` the span it gives one. Returns whether the game's own walk enters it too. */
    template <typename Lists, typename Measure>
    bool enter(uint32_t depth, uint32_t room, const Wedge &wedge, const Visit &visit, Lists lists, Measure measure) {
        if (depth >= sector_reach::kDepthCap) return true;
        if (depth == 0u) {
            seen_.reset();
            order_count_ = 0u;
            walked_ = true;
            blind_ = false;
        }
        Reach reach = turn(wedge) < 0 ? Reach::Open : Reach::Unknown;
        Wedge own = wedge;
        if (depth != 0u && reach_[depth - 1u] != Reach::Open) {
            reach = reach_[depth - 1u];
        } else if (depth != 0u && reach == Reach::Open) {
            own = overlap(wedge, own_[depth - 1u]);
            if (turn(own) > 0) reach = Reach::Shut;
        }
        const bool entered = reach != Reach::Shut;
        if (room >= kMostRooms && entered) blind_ = true;
        bool kept = false;
        if (entered && room < kMostRooms && room != sector_reach::kNoSector) {
            if (!visit.loaded)
                reach = Reach::Shut;
            else if (reach == Reach::Open && !seen_.test(room) && !lists(own))
                reach = Reach::Shut;
            else
                kept = true;
        }
        if (kept) {
            // The camera's room has no portal edge to clip against.
            list(room, depth != 0u && reach == Reach::Open ? measure(own) : kWholeSpan);
            for (const uint32_t companion : visit.companions)
                if (visit.door_open && companion < kMostRooms && companion != sector_reach::kNoSector) list(companion, kWholeSpan);
            if (!visit.door_open) reach = Reach::Shut;
        }
        reach_[depth] = reach;
        own_[depth] = own;
        return entered;
    }

    /* A room the walk entered without telling which leaves every room seen. */
    bool seen(uint32_t room) const {
        return !walked_ || blind_ || room >= kMostRooms || room == sector_reach::kNoSector || seen_.test(room);
    }
    /* The span the game's own walk gives a room it lists: a room it meets twice is whole. */
    Span span(uint32_t room) const { return room < kMostRooms && seen_.test(room) ? spans_[room] : kWholeSpan; }
    /* Whether this frame's walk tells the game's rooms from the wider walk's. */
    bool judged() const { return walked_ && !blind_; }
    /* The rooms in the order the game's walk lists them. */
    const uint8_t *order() const { return order_.data(); }
    uint32_t order_count() const { return order_count_; }

private:
    void list(uint32_t room, Span span) {
        if (seen_.test(room)) {
            spans_[room] = kWholeSpan;
            return;
        }
        spans_[room] = span;
        seen_.set(room);
        order_[order_count_++] = static_cast<uint8_t>(room);
    }

    enum class Reach : uint8_t { Unknown, Open, Shut };
    std::array<Reach, sector_reach::kDepthCap> reach_{};
    std::array<Wedge, sector_reach::kDepthCap> own_{};
    std::bitset<kMostRooms> seen_{};
    std::array<Span, kMostRooms> spans_{};
    std::array<uint8_t, kMostRooms> order_{};
    uint32_t order_count_ = 0u;
    bool walked_ = false;
    bool blind_ = false;
};

/* The real widened walk already tested its wedge; only a loaded, open path is proof for presentation. */
class PresentationSight {
public:
    void clear() {
        open_.fill(false);
        rooms_.reset();
        begun_ = false;
        last_depth_ = 0u;
    }

    void enter(uint32_t depth, uint32_t room, const Wedge &wedge, const PresentationVisit &visit) {
        if (depth >= sector_reach::kDepthCap) return;
        if (depth == 0u) {
            clear();
            begun_ = true;
        }
        if (depth <= last_depth_)
            std::fill(open_.begin() + depth, open_.begin() + last_depth_ + 1u, false);
        else
            std::fill(open_.begin() + last_depth_ + 1u, open_.begin() + depth, false);
        const bool path = begun_ && depth <= last_depth_ + 1u && (depth == 0u || open_[depth - 1u]) &&
                          usable(wedge.left) && usable(wedge.right) && turn(wedge) < 0 && visit.open &&
                          room < kMostRooms && room != sector_reach::kNoSector;
        last_depth_ = depth;
        open_[depth] = path;
        if (!open_[depth]) return;
        rooms_.set(room);
        for (const uint32_t companion : visit.companions)
            if (companion < kMostRooms && companion != sector_reach::kNoSector) rooms_.set(companion);
    }

    bool proven(uint32_t room) const { return room < kMostRooms && rooms_.test(room); }

private:
    std::array<bool, sector_reach::kDepthCap> open_{};
    std::bitset<kMostRooms> rooms_{};
    uint32_t last_depth_ = 0u;
    bool begun_ = false;
};

/* The object lists of the rooms the game's walk does not reach, emptied while the visible loop draws. */
class Objects {
public:
    template <typename Read, typename Write>
    void hide(uint32_t room, Read read, Write write) {
        for (const uint32_t table : kObjectTables) empty(table + 4u * room, read, write);
        const uint32_t sector = read(sector_reach::kSectors + 4u * room);
        if (ram_word(sector)) empty(sector + kSectorObjects, read, write);
    }

    /* A head the game set meanwhile is its own and stays. */
    template <typename Read, typename Write>
    void show(Read read, Write write) {
        for (uint32_t index = 0; index < count_; ++index)
            if (read(saved_[index].address) == 0u) write(saved_[index].address, saved_[index].word);
        count_ = 0u;
    }

    void forget() { count_ = 0u; }
    bool hidden() const { return count_ != 0u; }

private:
    template <typename Read, typename Write>
    void empty(uint32_t address, Read read, Write write) {
        const uint32_t word = read(address);
        if (word == 0u || count_ == saved_.size()) return;
        saved_[count_++] = {address, word};
        write(address, 0u);
    }

    struct Saved {
        uint32_t address, word;
    };
    std::array<Saved, kMostRooms * (kObjectTables.size() + 1u)> saved_{};
    uint32_t count_ = 0u;
};

/* Rewrites the visible list with the seen rooms' entries, in the order the game's walk lists them: the list's new end. */
template <typename Read, typename Write>
uint32_t keep(uint32_t first, uint32_t end, uint32_t stride, const Sight &sight, Read read, Write write) {
    struct Entry {
        uint32_t span, room;
    };
    if (!sight.judged() || stride == 0u || end < first || (end - first) % stride != 0u || (end - first) / stride > kMostRooms)
        return end;
    std::array<Entry, kMostRooms> entries{};
    std::array<bool, kMostRooms> written{};
    uint32_t count = 0u;
    for (uint32_t entry = first; entry < end; entry += stride, ++count)
        entries[count] = {read(entry), read(entry + kRoomByte)};
    std::array<int32_t, kMostRooms> at{};
    at.fill(-1);
    for (uint32_t index = 0; index < count; ++index) {
        const uint32_t room = entries[index].room & 0xFFu;
        if (sight.seen(room) && at[room] < 0) at[room] = static_cast<int32_t>(index);
    }
    uint32_t kept = first;
    const auto put = [&](uint32_t index) {
        write(kept, entries[index].span);
        write(kept + kRoomByte, entries[index].room);
        written[index] = true;
        kept += stride;
    };
    for (uint32_t order = 0; order < sight.order_count(); ++order)
        if (const int32_t index = at[sight.order()[order]]; index >= 0 && !written[index]) put(static_cast<uint32_t>(index));
    for (uint32_t index = 0; index < count; ++index)
        if (!written[index] && sight.seen(entries[index].room & 0xFFu)) put(index);
    return kept;
}

inline constexpr uint32_t kSectorPortals = 20u; /* a sector's word: its portals, kPortalStride bytes each */
inline constexpr uint32_t kPortalStride = 16u;
inline constexpr uint32_t kPortalLast = 14u;    /* a portal's byte: 255 on its room's last (0x8003AF1C) */
inline constexpr uint32_t kMostPortals = 64u;
inline constexpr int64_t kBesideReach = 128;     /* floor-plan units, the walk's near-eye region; 12 measured at a wall */

struct SegmentDistance {
    double squared, scale;
    bool within(double reach) const { return squared <= reach * reach * scale; }
};

// Store the squared distance as a ratio so the per-portal reach test needs no division.
inline SegmentDistance segment_distance(const sector_reach::Portal &portal, int32_t x, int32_t z) {
    const double dx = static_cast<double>(portal.second_x) - portal.first_x;
    const double dz = static_cast<double>(portal.second_z) - portal.first_z;
    const double px = static_cast<double>(x) - portal.first_x, pz = static_cast<double>(z) - portal.first_z;
    const double length = dx * dx + dz * dz, along = px * dx + pz * dz;
    if (along <= 0.0) return {px * px + pz * pz, 1.0};
    if (along >= length) {
        const double qx = px - dx, qz = pz - dz;
        return {qx * qx + qz * qz, 1.0};
    }
    const double across = px * dz - pz * dx;
    return {across * across, length};
}

inline bool near_segment(const sector_reach::Portal &portal, int32_t x, int32_t z, double reach) {
    return segment_distance(portal, x, z).within(reach);
}

/* Whether a portal runs past the camera: one end ahead of the eye, the other at or behind it, within reach. The walk
 * projects such a portal's far side behind the eye and never lists its room, while a wide picture shows the room. */
inline bool beside(const sector_reach::Portal &portal, int32_t x, int32_t z, const View &view) {
    const auto ahead = [&](int32_t px, int32_t pz) {
        return int64_t{view.sine} * (int64_t{px} - x) + int64_t{view.cosine} * (int64_t{pz} - z);
    };
    return (ahead(portal.first_x, portal.first_z) > 0) != (ahead(portal.second_x, portal.second_z) > 0) &&
           near_segment(portal, x, z, kBesideReach);
}

// The two opposed portals bound the threshold that the player can still occupy after its door shuts.
template <class Memory>
uint32_t closed_door_camera_side(const Memory &memory, uint32_t sector, int32_t x, int32_t z) {
    const uint32_t first_gate = memory.word(sector + kSectorPortals);
    if (!ram_word(first_gate) || first_gate > 0x80200000u - 2u * kPortalStride ||
        memory.byte(first_gate + kPortalLast) == 0xFFu) return sector_reach::kNoSector;
    const uint32_t second_gate = first_gate + kPortalStride;
    if (memory.byte(second_gate + kPortalLast) != 0xFFu) return sector_reach::kNoSector;
    const auto first = sector_reach::portal_at(memory, first_gate), second = sector_reach::portal_at(memory, second_gate);
    const Ray edge{first.second_x - first.first_x, first.second_z - first.first_z};
    const Ray opposite{second.second_x - second.first_x, second.second_z - second.first_z};
    if (cross(edge, opposite) != 0 || int64_t{edge.x} * opposite.x + int64_t{edge.z} * opposite.z >= 0)
        return sector_reach::kNoSector;
    if (cross(edge, {first.first_x, first.first_z}) == cross(edge, {second.first_x, second.first_z}))
        return sector_reach::kNoSector;
    const SegmentDistance first_distance = segment_distance(first, x, z), second_distance = segment_distance(second, x, z);
    const double first_squared = first_distance.squared * second_distance.scale;
    const double second_squared = second_distance.squared * first_distance.scale;
    if (first_squared == second_squared) return sector_reach::kNoSector;
    const bool first_side = first_squared < second_squared;
    if (!(first_side ? first_distance : second_distance).within(kBesideReach)) return sector_reach::kNoSector;
    return memory.byte((first_side ? first_gate : second_gate) + sector_reach::kPortalSector);
}

/* Rooms behind a portal of a listed room that runs past the camera, added to the visible list while the visible loop
 * draws, each with its gate byte set as the walk sets it (0x80076E64). If the camera is in a closed doorway, its room
 * on the camera side is added for drawing. Closing takes the added entries out again. */
class Beside {
public:
    /* The list's new end. */
    template <class Memory, typename Write, typename WriteByte>
    uint32_t add(uint32_t first, uint32_t end, uint32_t stride, int32_t x, int32_t z, const View &view, uint32_t camera_room,
                 const Memory &memory, Write write, WriteByte write_byte, std::span<const uint8_t> exterior = {},
                 uint32_t maximum_rooms = sector_reach::kNoSector) {
        forget();
        maximum_rooms = std::min(maximum_rooms, sector_reach::kNoSector);
        if (stride == 0u || end < first || (end - first) % stride != 0u || (end - first) / stride > maximum_rooms)
            return end;
        std::bitset<kMostRooms> listed;
        for (uint32_t entry = first; entry < end; entry += stride) listed.set(memory.byte(entry + kRoomByte) & 0xFFu);
        const uint32_t limit = first + maximum_rooms * stride;
        uint32_t at = end;
        const auto can_add = [&](uint32_t room) { return room != sector_reach::kNoSector && !listed.test(room) && at < limit; };
        const auto add_loaded = [&](uint32_t room) {
            const uint32_t index = (at - first) / stride;
            added_[count_++] = {room, memory.byte(kListedAt + room) & 0xFFu, index, at, memory.word(at),
                                memory.word(at + kRoomByte)};
            write(at, kFullSpan);
            write(at + kRoomByte, room);
            write_byte(kListedAt + room, index);
            listed.set(room);
            at += stride;
        };
        for (uint32_t entry = first; entry < end; entry += stride) {
            const uint32_t source = memory.byte(entry + kRoomByte) & 0xFFu;
            if (source == sector_reach::kNoSector) continue;
            const uint32_t sector = memory.word(sector_reach::kSectors + 4u * source);
            if (!ram_word(sector)) continue;
            if (!door_open_at(memory, sector)) {
                if (source != camera_room) continue;
                const uint32_t room = closed_door_camera_side(memory, sector, x, z);
                if (room == sector_reach::kNoSector || !ram_word(memory.word(sector_reach::kSectors + 4u * room))) continue;
                if (can_add(room)) add_loaded(room);
                if (listed.test(room)) camera_side_room_ = room;
                continue;
            }
            uint32_t gate = memory.word(sector + kSectorPortals);
            for (uint32_t walked = 0u; ram_word(gate) && walked < kMostPortals; ++walked, gate += kPortalStride) {
                const uint32_t room = memory.byte(gate + sector_reach::kPortalSector) & 0xFFu;
                if (can_add(room) && beside(sector_reach::portal_at(memory, gate), x, z, view) &&
                    memory.word(sector_reach::kSectors + 4u * room) != 0u) add_loaded(room);
                if ((memory.byte(gate + kPortalLast) & 0xFFu) == 0xFFu) break;
            }
        }
        for (const uint8_t room : exterior)
            if (can_add(room) && ram_word(memory.word(sector_reach::kSectors + 4u * room))) add_loaded(room);
        old_end_ = end;
        new_end_ = at;
        return at;
    }

    /* While the list's end and every added entry are still as added: the end, the words under the added entries and the
     * gate bytes that still hold them back, so the memory is the game's own. A list the game has written since is its
     * own: untouched. */
    template <typename Read, typename ReadByte, typename Write, typename WriteByte>
    void close(uint32_t end_address, Read read, ReadByte read_byte, Write write, WriteByte write_byte) {
        bool ours = count_ != 0u && read(end_address) == new_end_;
        for (uint32_t index = 0; ours && index < count_; ++index)
            ours = read(added_[index].address) == kFullSpan && read(added_[index].address + kRoomByte) == added_[index].room;
        if (ours) {
            for (uint32_t index = 0; index < count_; ++index)
                if ((read_byte(kListedAt + added_[index].room) & 0xFFu) == added_[index].entry)
                    write_byte(kListedAt + added_[index].room, added_[index].gate);
            write(end_address, old_end_);
            for (uint32_t index = count_; index-- > 0u;) {
                write(added_[index].address, added_[index].span);
                write(added_[index].address + kRoomByte, added_[index].room_word);
            }
        }
        forget();
    }

    /* After a state load the list is the loaded one: nothing is taken out. */
    void forget() { count_ = 0u; camera_side_room_ = sector_reach::kNoSector; }
    uint32_t added() const { return count_; }
    bool camera_side(uint32_t room) const { return room != sector_reach::kNoSector && room == camera_side_room_; }
    /* Whether a visible list entry is one this frame added. */
    bool added_at(uint32_t entry) const { return count_ != 0u && entry >= old_end_ && entry < new_end_; }

private:
    struct Added {
        uint32_t room, gate, entry, address, span, room_word;
    };
    std::array<Added, kMostRooms> added_{};
    uint32_t count_ = 0u, old_end_ = 0u, new_end_ = 0u;
    uint32_t camera_side_room_ = sector_reach::kNoSector;
};

/* The visible list's spans while the visible loop draws with them opened: every way a frame ends puts them back. */
class Spans {
public:
    template <typename Read, typename Write>
    void open(uint32_t first, uint32_t end, uint32_t stride, Read read, Write write) {
        if (end < first) return;
        for (uint32_t entry = first; entry < end && count_ < kMostRooms; entry += stride) {
            saved_[count_++] = {entry, read(entry)};
            write(entry, kFullSpan);
        }
    }

    /* A span the game changed since it was opened is its own and stays. */
    template <typename Read, typename Write>
    void close(Read read, Write write) {
        for (uint32_t index = 0; index < count_; ++index)
            if (read(saved_[index].address) == kFullSpan) write(saved_[index].address, saved_[index].word);
        count_ = 0u;
    }

    /* After a state load the list is the loaded one: nothing is put back. */
    void forget() { count_ = 0u; }
    bool open() const { return count_ != 0u; }

private:
    struct Saved {
        uint32_t address, word;
    };
    std::array<Saved, kMostRooms> saved_{};
    uint32_t count_ = 0u;
};

}  // namespace disruptor::portal_reach
