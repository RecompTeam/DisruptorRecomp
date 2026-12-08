#include "game/render/portal_reach.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <unordered_map>
#include <vector>

namespace {

using namespace disruptor::portal_reach;
namespace sector_reach = disruptor::sector_reach;

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL: " << message << '\n';
}

double degrees_between(const Wedge &wedge) {
    const double left = std::atan2(wedge.left.z, wedge.left.x), right = std::atan2(wedge.right.z, wedge.right.x);
    double angle = (left - right) * 180.0 / std::acos(-1.0);
    if (angle < 0.0) angle += 360.0;
    return angle;
}

double length(const Ray &ray) { return std::hypot(ray.x, ray.z); }

void test_a_span_at_the_frame_edge_reaches_past_it() {
    expect(turn_guarded_left(0u) == static_cast<uint32_t>(-kTurnGuard) && turn_guarded_left(1u) == 1u &&
               turn_guarded_left(160u) == 160u,
           "only a left end at the frame's edge reaches past it");
    expect(turn_guarded_right(kFrameEdge) == kFrameEdge + 8u && turn_guarded_right(319u) == 319u &&
               turn_guarded_right(321u) == 321u,
           "only a right end at the frame's edge reaches past it");
    const double half_step = std::acos(-1.0) / 256.0;
    for (const double focal : {160.0, 120.0, 91.43, 60.0})
        expect(focal * std::tan(std::atan(160.0 / focal) + half_step) - 160.0 < kTurnGuard,
               "the guard covers half a heading step at every aspect");
}

constexpr Wedge kScreen{{-1448, 1448}, {1448, 1448}};  /* the walk's first wedge, 45 degrees each side of +z */

void test_widened() {
    const Wedge wider = widened(kScreen, kWedgeSlack);
    expect(std::abs(degrees_between(kScreen) - 90.0) < 0.1, "the first wedge spans 90 degrees");
    expect(std::abs(degrees_between(wider) - 102.0) < 0.1, "each ray turns 6 degrees outward");
    expect(std::abs(length(wider.left) - length(kScreen.left)) <= 1.0 &&
               std::abs(length(wider.right) - length(kScreen.right)) <= 1.0,
           "a turned ray keeps its length");
    expect(wider.left.x == -wider.right.x && wider.left.z == wider.right.z, "a wedge about +z stays symmetric");

    const Wedge narrow{{-100, 1000}, {-60, 1000}};
    const Wedge opened = widened(narrow, kWedgeSlack);
    expect(std::abs(degrees_between(opened) - degrees_between(narrow) - 12.0) < 0.2, "a narrow wedge opens by 12 degrees");
    expect(turn(opened) < 0, "the turned wedge keeps its sense");
}

void test_refused() {
    const Wedge reversed{kScreen.right, kScreen.left};
    const Wedge same = widened(reversed, kWedgeSlack);
    expect(same.left.x == reversed.left.x && same.right.z == reversed.right.z, "a wedge of the other sense is left alone");
    const Wedge sliver{{-60, 1000}, {-100, 1000}};
    const Wedge kept_sliver = widened(sliver, kWedgeSlack);
    expect(kept_sliver.left.x == sliver.left.x && kept_sliver.right.x == sliver.right.x,
           "a narrow wedge of the other sense is not turned over into this one");

    const Wedge large{{-kLargestRay, 100}, {100, 100}};
    const Wedge kept = widened(large, kWedgeSlack);
    expect(kept.left.x == large.left.x && kept.left.z == large.left.z, "a ray past the largest the walk builds is left alone");

    const Wedge wide{{-1000, 10}, {1000, 10}};
    const Wedge whole = widened(wide, kWedgeSlack);
    expect(whole.left.x == wide.left.x && whole.right.x == wide.right.x, "a wedge the turn would take past a half turn is left alone");

    const Wedge flat{{0, 0}, {0, 0}};
    expect(widened(flat, kWedgeSlack).left.x == 0, "an empty wedge is left alone");
}

struct Memory {
    std::unordered_map<uint32_t, uint32_t> words;
    uint32_t read(uint32_t address) const { return words.contains(address) ? words.at(address) : 0u; }
};

constexpr uint32_t kList = 0x80079D18u;

void test_spans() {
    Memory memory;
    memory.words[kList] = (100u << 16) | 200u;
    memory.words[kList + 8u] = (0u << 16) | 320u;
    memory.words[kList + 16u] = (250u << 16) | 320u;
    memory.words[kList + 24u] = 0xDEADBEEFu;
    const auto read = [&memory](uint32_t address) { return memory.read(address); };
    const auto write = [&memory](uint32_t address, uint32_t word) { memory.words[address] = word; };

    Spans spans;
    expect(!spans.open(), "nothing is open at first");
    spans.open(kList, kList + 24u, 8u, read, write);
    expect(spans.open(), "three spans are open");
    expect(memory.read(kList) == kFullSpan && memory.read(kList + 16u) == kFullSpan, "every listed span reaches 0 to 320");
    expect(memory.read(kList + 24u) == 0xDEADBEEFu, "the word past the list's end is not touched");

    spans.open(kList, kList + 24u, 8u, read, write);
    memory.words[kList + 16u] = (10u << 16) | 20u;
    spans.close(read, write);
    expect(memory.read(kList) == ((100u << 16) | 200u), "a span is put back");
    expect(memory.read(kList + 8u) == kFullSpan, "a span that was whole stays whole");
    expect(memory.read(kList + 16u) == ((10u << 16) | 20u), "a span the game changed meanwhile is its own");
    expect(!spans.open(), "after closing nothing is open");

    spans.open(kList, kList + 8u, 8u, read, write);
    spans.forget();
    spans.close(read, write);
    expect(memory.read(kList) == kFullSpan, "after a state load nothing is put back");

    spans.open(kList + 8u, kList, 8u, read, write);
    expect(!spans.open(), "an end before the list opens nothing");

    Spans many;
    many.open(kList, kList + 8u * (kMostRooms + 4u), 8u, read, write);
    expect(memory.read(kList + 8u * kMostRooms) == 0u, "no more spans open than there are rooms");
}

constexpr View kAhead{256, 0}; /* the camera looks along +z */
constexpr Wedge kInner{{-500, 1448}, {500, 1448}};
constexpr Wedge kMargin{{1500, 1448}, {1726, 1448}}; /* 46 to 50 degrees right of +z, inside the wider wedge only */

int same_column(int x) { return x; }
int squashed(int x) { return 160 + (x - 160) * 3 / 4; }

bool equal(const Wedge &one, const Wedge &other) {
    return one.left.x == other.left.x && one.left.z == other.left.z && one.right.x == other.right.x &&
           one.right.z == other.right.z;
}

void test_overlap() {
    expect(equal(overlap(kInner, kScreen), kInner), "a wedge inside another is all of their overlap");
    const Wedge partial = overlap({{-500, 1448}, {2000, 1448}}, kScreen);
    expect(partial.left.x == -500 && partial.right.x == 1448, "a ray past the other wedge gives way to its ray");
    expect(turn(overlap(kMargin, kScreen)) > 0, "wedges side by side overlap in nothing");
    expect(turn(overlap({{1448, 1448}, {1726, 1448}}, kScreen)) == 0, "wedges that touch overlap in a ray, as the game's tests take it");
}

void test_facing() {
    const sector_reach::Portal portal{100, 50, 300, 150};
    expect(facing(portal, -100, -50) == 0, "a camera on the portal's line sees it edge-on");
    expect(facing(portal, 0, 10) == -2000, "elsewhere the cross of its ends from the camera, as the walk takes it");
}

void test_listed() {
    expect(listed(kScreen, kAhead, same_column), "the first wedge lists its room");
    expect(!listed(kMargin, kAhead, same_column), "a wedge wholly right of the screen does not");
    expect(!listed({{-1726, 1448}, {-1500, 1448}}, kAhead, same_column), "nor one wholly left of it");
    expect(listed({{-300, 100}, {-200, 100}}, kAhead, same_column), "a wedge just left of the screen near the eye still does");
    expect(listed({{200, 100}, {300, 100}}, kAhead, same_column), "near the eye a wedge reaches 8 columns further in");
    expect(!listed({{200, 128}, {300, 128}}, kAhead, same_column), "from 128 ahead it does not");
    expect(listed(kMargin, kAhead, squashed), "the wide picture's squash brings a wedge past 4:3 onto the screen");
    expect(column({0, 1000}, kAhead, 160, same_column).x == 160 && column({0, -5}, kAhead, 160, same_column).ahead == 1,
           "a ray ahead lands mid-screen, one behind counts as just ahead");
}

const auto kNever = [](const Wedge &) { return false; };
const auto kLists = [](const Wedge &own) { return listed(own, kAhead, same_column); };

void test_sight() {
    Sight sight;
    sight.clear();
    expect(sight.seen(9u) && !sight.judged(), "before a walk every room is seen");

    const Visit open{};
    expect(sight.enter(0u, 1u, kScreen, open, kLists) && sight.seen(1u) && sight.judged(), "the first room is seen");
    expect(sight.enter(1u, 2u, kInner, open, kLists) && sight.seen(2u), "a room through a portal on the screen is seen");
    expect(!sight.enter(1u, 3u, kMargin, open, kLists) && !sight.seen(3u), "a room only the wider wedge reaches is not");
    expect(!sight.enter(2u, 4u, kInner, open, kLists) && !sight.seen(4u), "nor anything past it");

    Visit unloaded;
    unloaded.loaded = false;
    expect(sight.enter(1u, 5u, kInner, unloaded, kLists) && !sight.seen(5u), "the game enters a room out of memory and lists nothing");
    expect(!sight.enter(2u, 6u, kInner, open, kLists) && !sight.seen(6u), "and walks no further from it");

    expect(sight.enter(1u, 7u, {{500, 1448}, {-500, 1448}}, open, kLists) && sight.seen(7u), "a wedge of the other sense is not judged");
    expect(sight.enter(2u, 8u, kMargin, open, kLists) && sight.seen(8u), "nor what lies past it");

    Visit companions;
    companions.companions = {10u, 11u};
    sight.enter(1u, 9u, kInner, companions, kLists);
    expect(sight.seen(10u) && sight.seen(11u), "a room kept lists its companions");
    Visit refused = companions;
    refused.companions = {30u, 31u};
    sight.enter(1u, 29u, kMargin, refused, kLists);
    expect(!sight.seen(29u) && !sight.seen(30u), "a room refused lists none");

    Visit door = companions;
    door.door_open = false;
    door.companions = {13u, sector_reach::kNoSector};
    sight.enter(1u, 12u, kInner, door, kLists);
    expect(sight.seen(12u) && !sight.seen(13u), "a closed door keeps its room and stops the companions");
    expect(!sight.enter(2u, 14u, kInner, open, kLists) && !sight.seen(14u), "and the walk past it");

    sight.enter(1u, 2u, kInner, open, kNever);
    expect(sight.enter(2u, 15u, kInner, open, kLists) && sight.seen(15u), "a room listed before is not tested again");
    sight.enter(1u, 16u, kInner, open, kNever);
    expect(!sight.seen(16u), "a new room the test refuses is not seen");

    expect(sight.enter(sector_reach::kDepthCap, 17u, kMargin, open, kLists) && !sight.seen(17u), "past the depth cap nothing is judged");
    expect(sight.enter(1u, 18u, {{1448, 1448}, {1726, 1448}}, open, [](const Wedge &) { return true; }),
           "a portal touching the wedge's edge is walked through, as the game's tests take it");
    const uint8_t expected[] = {1u, 2u, 7u, 8u, 9u, 10u, 11u, 12u, 15u, 18u};
    bool ordered = sight.order_count() == sizeof expected;
    for (uint32_t index = 0; ordered && index < sight.order_count(); ++index) ordered = sight.order()[index] == expected[index];
    expect(ordered, "rooms are listed in the order the game's walk lists them");

    sight.enter(1u, kMostRooms, kInner, open, kLists);
    expect(!sight.judged() && sight.seen(3u), "a room the walk enters unread leaves every room seen");
    sight.enter(0u, 1u, kScreen, open, kLists);
    expect(sight.judged() && !sight.seen(3u) && sight.order_count() == 1u, "the next walk starts over");
    expect(sight.seen(sector_reach::kNoSector), "the list's empty room is always kept");
}

void test_projected_guard_sight() {
    Sight reference;
    PresentationSight guard;
    const Visit open{};
    const PresentationVisit proven_open{true};
    reference.enter(0u, 1u, kScreen, open, kLists);
    guard.enter(0u, 1u, kScreen, proven_open);
    reference.enter(1u, 3u, kMargin, open, kLists);
    guard.enter(1u, 3u, kMargin, proven_open);
    expect(!reference.seen(3u) && guard.proven(3u), "the projected guard proves the open room at the reference edge without changing gameplay sight");
    const PresentationVisit closed{};
    guard.enter(1u, 4u, kMargin, closed);
    guard.enter(2u, 5u, kMargin, proven_open);
    expect(!guard.proven(4u) && !guard.proven(5u), "a closed door cannot prove a projected path to another room");
    guard.enter(1u, 6u, {{500, 1448}, {-500, 1448}}, proven_open);
    guard.enter(2u, 7u, kMargin, proven_open);
    expect(!guard.proven(6u) && !guard.proven(7u), "an unknown wedge does not prove a projected path");
    guard.clear();
    expect(!guard.proven(3u), "the guard proof is local to one traversal");
    guard.enter(2u, 8u, kMargin, proven_open);
    expect(!guard.proven(8u), "a traversal missing its root cannot grant proof");
    guard.enter(0u, 1u, kScreen, proven_open);
    guard.enter(2u, 8u, kMargin, proven_open);
    expect(!guard.proven(8u), "a skipped parent cannot reuse a path proof");
    const PresentationVisit unloaded{};
    guard.enter(1u, 9u, kMargin, unloaded);
    guard.enter(2u, 10u, kMargin, proven_open);
    expect(!guard.proven(9u) && !guard.proven(10u), "an unloaded room ends the proven path");
    guard.enter(0u, 1u, kScreen, proven_open);
    guard.enter(1u, 2u, kMargin, proven_open);
    guard.enter(2u, 3u, kMargin, proven_open);
    guard.enter(1u, 4u, kMargin, closed);
    guard.enter(4u, 5u, kMargin, proven_open);
    guard.enter(3u, 6u, kMargin, proven_open);
    expect(!guard.proven(5u) && !guard.proven(6u), "a skipped depth after a closed sibling cannot resurrect an abandoned path");
}

void test_the_game_walk_spans() {
    Sight sight;
    sight.clear();
    const Visit open{};
    const auto measure = [](const Wedge &own) { return measured(own, kAhead, same_column); };
    constexpr Wedge inset_root{{-1440, 1448}, {1421, 1448}};
    constexpr Wedge left_portal{kScreen.left, kInner.left}, right_portal{kInner.right, kScreen.right};
    const Span screen = measure(inset_root), inner = measure(kInner);
    sight.enter(0u, 1u, inset_root, open, kLists, measure);
    expect(screen.left == 1 && screen.right == 319 && sight.span(1u).left == kWholeSpan.left &&
               sight.span(1u).right == kWholeSpan.right,
           "a rounded root wedge still leaves the camera room its full span");
    const Wedge fitted_root = viewport_wedge(inset_root, widened(inset_root, kWedgeSlack), kAhead, same_column);
    sight.enter(0u, 1u, fitted_root, open, kLists, measure);
    sight.enter(1u, 2u, kInner, open, kLists, measure);
    expect(sight.span(2u).left == inner.left && sight.span(2u).right == inner.right && inner.left > 0 &&
               inner.right < static_cast<int32_t>(kFullSpan),
           "a room reached through a portal keeps the span of its wedge");
    sight.enter(1u, 20u, left_portal, open, kLists, measure);
    sight.enter(1u, 21u, right_portal, open, kLists, measure);
    expect(sight.span(20u).left == 0 && sight.span(20u).right == measure(left_portal).right &&
               sight.span(21u).right == static_cast<int32_t>(kFullSpan) && sight.span(21u).left == measure(right_portal).left,
           "first portals reaching each side of the viewport keep the edge without opening their inner boundary");
    sight.enter(1u, 3u, kMargin, open, kLists, measure);
    expect(sight.span(3u).left == 0 && sight.span(3u).right == static_cast<int32_t>(kFullSpan), "a room it does not list counts whole");
    sight.enter(1u, 2u, kScreen, open, kLists, measure);
    expect(sight.span(2u).left == 0 && sight.span(2u).right == static_cast<int32_t>(kFullSpan), "a room it meets twice is whole");
    Visit companions;
    companions.companions = {10u, sector_reach::kNoSector};
    sight.enter(1u, 9u, kInner, companions, kLists, measure);
    expect(sight.span(10u).left == 0 && sight.span(10u).right == static_cast<int32_t>(kFullSpan), "a companion is listed whole");
    Sight blind;
    blind.clear();
    blind.enter(0u, 1u, kScreen, open, kLists);
    expect(blind.span(1u).left == 0 && blind.span(1u).right == static_cast<int32_t>(kFullSpan), "without a measure a room is whole");
}

void test_a_face_beside_its_span() {
    const auto at = [](int32_t a, int32_t b, int32_t c, int32_t d) {
        return std::array<uint32_t, 4>{static_cast<uint16_t>(a) | 0x00400000u, static_cast<uint16_t>(b) | 0x00400000u,
                                       static_cast<uint16_t>(c) | 0x00400000u, static_cast<uint16_t>(d) | 0x00400000u};
    };
    expect(beside_span(at(10, 20, 30, 49), 50, 200) && beside_span(at(201, 250, 300, 400), 50, 200), "all left or all right is beside");
    expect(!beside_span(at(10, 20, 30, 50), 50, 200) && !beside_span(at(200, 250, 300, 400), 50, 200),
           "a corner on the span's edge keeps the face, as the game's sides take it");
    expect(!beside_span(at(10, 20, 300, 400), 50, 200), "a face across the span is kept");
    expect(beside_span(at(-20, -30, -9, -10), -8, 328), "screen x is signed");

    disruptor::portal_reach::Span band{};
    expect(room_band(50, 200, band) && band.left == 50 && band.right == 200, "both room edges remain available after projection");
    expect(room_band(50, 320, band) && band.left == 50 && band.right == disruptor::portal_reach::kBandFar, "the screen's right edge stays open");
    expect(room_band(0, 200, band) && band.left == -disruptor::portal_reach::kBandFar && band.right == 200, "the screen's left edge stays open");
    expect(!room_band(-8, 328, band) && !room_band(0, 320, band), "a full-screen span has no internal edge");
    const auto turned=source_span({40,240},0.4);
    expect(turned.inner && turned.band.left == -140 && turned.band.right == 360,
           "an internal portal edge outside the original viewport remains an internal source edge");
    const auto edge=source_span({0,240},0.4);
    expect(edge.band.left == disruptor::portal_reach::kBandFar * -1 && edge.band.right == 360,
           "the viewport edge remains open after undoing the visibility compression");
    expect(disruptor::portal_reach::kWholeFace.left > disruptor::portal_reach::kWholeFace.right, "a whole face has no band");
}

struct Bytes {
    std::unordered_map<uint32_t, uint8_t> bytes;
    uint32_t byte(uint32_t address) const { return bytes.contains(address) ? bytes.at(address) : 0u; }
    uint32_t half(uint32_t address) const { return byte(address) | byte(address + 1u) << 8; }
    uint32_t word(uint32_t address) const { return half(address) | half(address + 2u) << 16; }
    void set_byte(uint32_t address, uint32_t value) { bytes[address] = static_cast<uint8_t>(value); }
    void set_word(uint32_t address, uint32_t value) {
        for (uint32_t index = 0; index < 4u; ++index) set_byte(address + index, value >> (8u * index));
    }
};

struct CheckedBytes : Bytes {
    mutable uint32_t invalid_reads = 0u;
    uint32_t byte(uint32_t address) const {
        if (address < 0x80000000u || address > 0x801FFFFFu) ++invalid_reads;
        return Bytes::byte(address);
    }
    uint32_t word(uint32_t address) const {
        if (address < 0x80000000u || address > 0x801FFFFCu || (address & 3u)) ++invalid_reads;
        return Bytes::word(address);
    }
};

void test_presentation_visit() {
    CheckedBytes memory;
    constexpr uint32_t sector_slot = sector_reach::kSectors + 4u * 3u;
    constexpr uint32_t sector = 0x80100000u, objects = 0x80110000u, door = 0x80120000u;
    for (uint32_t missing : {0u, 0x90000000u, 0x801FFFFCu}) {
        memory.set_word(sector_slot, missing);
        expect(!presentation_visit_at(memory, 3u).open, "invalid or truncated sectors never prove visibility");
    }
    memory.set_word(sector_slot, sector);
    memory.set_byte(sector + kSectorDoor, 2u);
    for (uint32_t missing : {0u, 0x90000000u, 0x801FFFFCu}) {
        memory.set_word(kObjects, missing);
        expect(!presentation_visit_at(memory, 3u).open, "the door table must cover its requested slot");
    }
    memory.set_word(kObjects, objects);
    for (uint32_t missing : {0u, 0x90000000u, 0x801FFFFCu}) {
        memory.set_word(objects + 8u, missing);
        expect(!presentation_visit_at(memory, 3u).open, "the door object must cover both state bytes");
    }
    memory.set_word(objects + 8u, door);
    expect(!presentation_visit_at(memory, 3u).open, "a known closed door is not presentation authority");
    memory.set_byte(door + 5u, 1u);
    memory.set_byte(sector + kSectorCompanions, 4u);
    memory.set_byte(sector + kSectorCompanions + 1u, 5u);
    memory.set_word(sector_reach::kSectors + 4u * 4u, 0x90000000u);
    memory.set_word(sector_reach::kSectors + 4u * 5u, sector + 0x100u);
    memory.set_byte(sector + 0x100u + kSectorDoor, sector_reach::kNoSector);
    const auto opened = presentation_visit_at(memory, 3u);
    expect(opened.open && opened.companions[0] == sector_reach::kNoSector && opened.companions[1] == 5u,
           "only a valid companion with a proven open sector earns presentation authority");
    constexpr uint32_t companion = sector + 0x200u, companion_door = door + 0x100u;
    memory.set_word(sector_reach::kSectors + 4u * 4u, companion);
    memory.set_byte(companion + kSectorDoor, 3u);
    memory.set_word(objects + 12u, 0x90000000u);
    expect(presentation_visit_at(memory, 3u).companions[0] == sector_reach::kNoSector,
           "a valid companion sector with an invalid door object is not proven");
    memory.set_word(objects + 12u, companion_door);
    expect(presentation_visit_at(memory, 3u).companions[0] == sector_reach::kNoSector,
           "a valid companion behind its own closed door is not proven");
    memory.set_byte(companion_door + 1u, 1u);
    expect(presentation_visit_at(memory, 3u).companions[0] == 4u,
           "the same companion is proven once its valid door opens");
    expect(memory.invalid_reads == 0u, "a failed visibility proof never reads outside main RAM");
}

void test_visit_and_view() {
    Bytes memory;
    constexpr uint32_t kSector = 0x80100000u, kDoorObject = 0x80120000u, kObjectList = 0x80110000u;
    memory.set_word(sector_reach::kSectors + 4u * 3u, kSector);
    memory.set_word(sector_reach::kSectors + 4u * 4u, 0x80100100u);
    memory.set_byte(kSector + kSectorDoor, sector_reach::kNoSector);
    memory.set_byte(kSector + kSectorCompanions, 4u);
    memory.set_byte(kSector + kSectorCompanions + 1u, 5u);
    Visit visit = visit_at(memory, 3u);
    expect(visit.loaded && visit.door_open && visit.companions[0] == 4u && visit.companions[1] == sector_reach::kNoSector,
           "a companion out of memory is not listed");
    memory.set_byte(kSector + kSectorCompanions, sector_reach::kNoSector);
    memory.set_word(sector_reach::kSectors + 4u * 5u, 0x80100200u);
    visit = visit_at(memory, 3u);
    expect(visit.companions[0] == sector_reach::kNoSector && visit.companions[1] == sector_reach::kNoSector,
           "without a first companion the second is not looked at");
    memory.set_byte(kSector + kSectorCompanions, 4u);
    memory.set_word(sector_reach::kSectors + 4u * 4u, 0u);
    visit = visit_at(memory, 3u);
    expect(visit.companions[0] == sector_reach::kNoSector && visit.companions[1] == 5u,
           "a first companion out of memory is passed over for the second");

    memory.set_byte(kSector + kSectorDoor, 2u);
    memory.set_word(kObjects, kObjectList);
    memory.set_word(kObjectList + 8u, kDoorObject);
    expect(!visit_at(memory, 3u).door_open, "a door whose bytes 1 and 5 are both 0 is closed");
    memory.set_byte(kDoorObject + 5u, 1u);
    expect(visit_at(memory, 3u).door_open, "either byte set opens it");
    expect(!visit_at(memory, 6u).loaded, "a room without a sector is out of memory");

    memory.set_byte(kHeading, 7u);
    memory.set_word(kCosines + 14u, 0xFF1Eu);
    memory.set_word(kSines + 14u, 0x0079u);
    const View view = view_at(memory);
    expect(view.cosine == -226 && view.sine == 121, "the view's halfwords are signed");
}

void test_objects() {
    Memory memory;
    constexpr uint32_t kRoom = 3u, kSector = 0x80100000u;
    memory.words[kObjectTables[0] + 4u * kRoom] = 0xA;
    memory.words[kObjectTables[2] + 4u * kRoom] = 0xC;
    memory.words[sector_reach::kSectors + 4u * kRoom] = kSector;
    memory.words[kSector + kSectorObjects] = 0xD;
    const auto read = [&memory](uint32_t address) { return memory.read(address); };
    std::vector<uint32_t> written;
    const auto write = [&](uint32_t address, uint32_t word) {
        written.push_back(address);
        memory.words[address] = word;
    };

    Objects objects;
    objects.hide(kRoom, read, write);
    expect(objects.hidden() && written.size() == 3u, "only the heads that hold a list are emptied");
    expect(memory.read(kObjectTables[0] + 4u * kRoom) == 0u && memory.read(kObjectTables[2] + 4u * kRoom) == 0u &&
               memory.read(kSector + kSectorObjects) == 0u,
           "every list of the room is empty while hidden");
    objects.show(read, write);
    expect(!objects.hidden() && memory.read(kObjectTables[0] + 4u * kRoom) == 0xA && memory.read(kSector + kSectorObjects) == 0xD,
           "showing gives every head back");

    objects.hide(kRoom, read, write);
    memory.words[kObjectTables[2] + 4u * kRoom] = 0x99;
    objects.show(read, write);
    expect(memory.read(kObjectTables[2] + 4u * kRoom) == 0x99 && memory.read(kObjectTables[0] + 4u * kRoom) == 0xA,
           "a head the game set meanwhile stays");

    objects.hide(kRoom, read, write);
    objects.forget();
    objects.show(read, write);
    expect(memory.read(kObjectTables[0] + 4u * kRoom) == 0u, "after a state load nothing is given back");

    memory.words[sector_reach::kSectors + 4u * 4u] = 0x1234u;
    memory.words[0x1234u + kSectorObjects] = 0xE;
    objects.hide(4u, read, write);
    expect(memory.read(0x1234u + kSectorObjects) == 0xE, "a sector word that is no address is not followed");
}

void test_keep() {
    Sight sight;
    const Visit open{};
    sight.enter(0u, 1u, kScreen, open, kLists);
    sight.enter(1u, 2u, kInner, open, kLists);
    sight.enter(1u, 3u, kMargin, open, kLists);
    sight.enter(1u, 4u, kInner, open, kLists);

    Memory memory;
    const uint32_t rooms[] = {1u, 3u, 4u, 2u, sector_reach::kNoSector};
    for (uint32_t index = 0; index < 5u; ++index) {
        memory.words[kList + 8u * index] = 0x100u + index;
        memory.words[kList + 8u * index + kRoomByte] = 0xAB00u | rooms[index];
    }
    memory.words[kList + 40u] = 0xDEADBEEFu;
    const auto read = [&memory](uint32_t address) { return memory.read(address); };
    const auto write = [&memory](uint32_t address, uint32_t word) { memory.words[address] = word; };

    expect(keep(kList, kList + 40u, 8u, sight, read, write) == kList + 32u, "the room only the wider walk reached leaves the list");
    expect(memory.read(kList + kRoomByte) == 0xAB01u && memory.read(kList + 8u + kRoomByte) == 0xAB02u &&
               memory.read(kList + 16u + kRoomByte) == 0xAB04u && memory.read(kList + 24u + kRoomByte) == 0xABFFu,
           "the rest stand in the game's order, an empty entry last");
    expect(memory.read(kList) == 0x100u && memory.read(kList + 8u) == 0x103u && memory.read(kList + 16u) == 0x102u,
           "each entry keeps its span");
    expect(memory.read(kList + 40u) == 0xDEADBEEFu, "nothing past the old end is written");

    expect(keep(kList, kList + 8u * (kMostRooms + 1u), 8u, sight, read, write) == kList + 8u * (kMostRooms + 1u),
           "a list longer than the rooms there are is left alone");
    Sight unjudged;
    unjudged.clear();
    memory.words[kList + kRoomByte] = 3u;
    expect(keep(kList, kList + 8u, 8u, unjudged, read, write) == kList + 8u && memory.read(kList + kRoomByte) == 3u,
           "without a judged walk the list is the game's");
    Sight blind;
    blind.enter(0u, 1u, kScreen, open, kLists);
    blind.enter(1u, 2u, kInner, open, kLists);
    blind.enter(1u, kMostRooms, kInner, open, kLists);
    memory.words[kList + kRoomByte] = 2u;
    memory.words[kList + 8u + kRoomByte] = 1u;
    keep(kList, kList + 16u, 8u, blind, read, write);
    expect(memory.read(kList + kRoomByte) == 2u, "nor after a room the walk entered unread");
}

void test_beside() {
    const sector_reach::Portal at_wall{11392, 2432, 11392, 2944};
    expect(near_segment(at_wall, 11404, 2616, 12) && !near_segment(at_wall, 11404, 2616, 11),
           "the measured camera stands 12 units from the portal's segment");
    expect(near_segment(at_wall, 11404, 2300, 133) && !near_segment(at_wall, 11404, 2300, 132),
           "past an end the distance is to that end, 132.5 here");
    expect(near_segment(sector_reach::Portal{5, 5, 5, 5}, 8, 9, 5) && !near_segment(sector_reach::Portal{5, 5, 5, 5}, 8, 9, 4),
           "a portal of no length is its point");
    expect(!beside(sector_reach::Portal{1128, 999, 1129, 1255}, 1000, 1000, kAhead),
           "a segment 128.003 units away is past the reach, with no rounding down");
    const View measured{-132, 220};
    expect(beside(at_wall, 11404, 2616, measured), "the measured portal runs past the camera, one end ahead and one behind");
    expect(beside(at_wall, 11264, 2616, measured), "128 units from the segment, still running past the eye, it is beside");
    expect(!beside(at_wall, 11263, 2616, measured), "129 units away it is the walk's own to judge");
    expect(!beside(sector_reach::Portal{900, 1500, 1100, 1500}, 1000, 1000, kAhead), "a portal wholly ahead is the walk's");
    expect(!beside(sector_reach::Portal{900, 950, 1100, 950}, 1000, 1000, kAhead), "so is one wholly behind");
    expect(beside(sector_reach::Portal{1030, 900, 1030, 1100}, 1000, 1000, kAhead), "a portal from behind the eye to ahead is beside it");
}

constexpr uint32_t kEnd = 0x800717CCu;

struct Map {
    Bytes memory;
    static constexpr uint32_t kSector = 0x80100000u, kBesideSector = 0x80100100u, kAheadSector = 0x80100200u, kPortals = 0x80102000u;
    Map() {
        memory.set_word(kList, kFullSpan);
        memory.set_word(kList + kRoomByte, 1u);
        memory.set_word(sector_reach::kSectors + 4u * 1u, kSector);
        memory.set_word(sector_reach::kSectors + 4u * 2u, kBesideSector);
        memory.set_word(sector_reach::kSectors + 4u * 3u, kAheadSector);
        for (const uint32_t sector : {kSector, kBesideSector, kAheadSector}) memory.set_byte(sector + kSectorDoor, sector_reach::kNoSector);
        memory.set_word(kSector + kSectorPortals, kPortals);
        portal(kPortals, 1030, 900, 1030, 1100, 2u, 0u);
        portal(kPortals + kPortalStride, 900, 1500, 1100, 1500, 3u, 0xFFu);
        for (uint32_t room = 0; room < kMostRooms; ++room) memory.set_byte(kListedAt + room, 0xFFu);
        memory.set_byte(kListedAt + 1u, 0u);
        memory.set_word(kEnd, kList + 8u);
    }
    void portal(uint32_t gate, uint32_t x0, uint32_t z0, uint32_t x1, uint32_t z1, uint32_t room, uint32_t last) {
        memory.set_word(gate, x0 | z0 << 16);
        memory.set_word(gate + 4u, x1 | z1 << 16);
        memory.set_byte(gate + sector_reach::kPortalSector, room);
        memory.set_byte(gate + kPortalLast, last);
    }
    uint32_t add(Beside &beside, std::span<const uint8_t> exterior = {}, int32_t x = 1000, int32_t z = 1000,
                 uint32_t camera_room = 1u, uint32_t end = kList + 8u) {
        return beside.add(kList, end, 8u, x, z, kAhead, camera_room, memory,
                          [this](uint32_t address, uint32_t word) { memory.set_word(address, word); },
                          [this](uint32_t address, uint32_t byte) { memory.set_byte(address, byte); }, exterior);
    }
    void close(Beside &beside) {
        beside.close(kEnd, [this](uint32_t address) { return memory.word(address); },
                     [this](uint32_t address) { return memory.byte(address); },
                     [this](uint32_t address, uint32_t word) { memory.set_word(address, word); },
                     [this](uint32_t address, uint32_t byte) { memory.set_byte(address, byte); });
    }
};

void test_beside_rooms() {
    Map map;
    Beside beside;
    const uint32_t end = map.add(beside);
    map.memory.set_word(kEnd, end);
    expect(end == kList + 16u && beside.added() == 1u, "the room behind the portal running past the camera is added, not the one ahead");
    expect(beside.added_at(kList + 8u) && !beside.added_at(kList) && !beside.added_at(kList + 16u), "its entry is known as added, the game's are not");
    expect(map.memory.word(kList + 8u) == kFullSpan && map.memory.byte(kList + 8u + kRoomByte) == 2u,
           "it is drawn over the whole width");
    expect(map.memory.byte(kListedAt + 2u) == 1u, "its gate byte names its entry, as the walk sets it");
    map.close(beside);
    expect(map.memory.word(kEnd) == kList + 8u && map.memory.byte(kListedAt + 2u) == 0xFFu && beside.added() == 0u,
           "closing takes it out of the list and gives its gate byte back");
    expect(map.memory.word(kList + 8u) == 0u && map.memory.word(kList + 8u + kRoomByte) == 0u,
           "and the words under it are the game's again");

    map.memory.set_word(kEnd, map.add(beside));
    map.memory.set_byte(kListedAt + 2u, 7u);
    map.memory.set_word(kEnd, kList + 24u);
    map.close(beside);
    expect(map.memory.byte(kListedAt + 2u) == 7u && map.memory.word(kEnd) == kList + 24u, "what the game set meanwhile stays");

    map.memory.set_byte(kListedAt + 2u, 0xFFu);
    map.memory.set_word(kEnd, map.add(beside));
    map.memory.set_word(kEnd, kList + 24u);
    map.close(beside);
    expect(map.memory.byte(kListedAt + 2u) == 1u && map.memory.byte(kList + 8u + kRoomByte) == 2u,
           "a list the game wrote past the added entry is its own: neither the entry nor its gate byte is touched");

    map.memory.set_byte(kListedAt + 2u, 0xFFu);
    map.memory.set_word(kEnd, map.add(beside));
    map.memory.set_word(kList + 8u + kRoomByte, 9u);
    map.close(beside);
    expect(map.memory.word(kEnd) == kList + 16u && map.memory.byte(kListedAt + 2u) == 1u,
           "a list the game rebuilt to the same end is its own too: nothing is put back");

    map.memory.set_byte(kListedAt + 2u, 0xFFu);
    map.memory.set_word(kEnd, map.add(beside));
    beside.forget();
    map.close(beside);
    expect(map.memory.word(kEnd) == kList + 16u, "after a state load nothing is taken out");

    Map listed;
    listed.memory.set_word(kList + kRoomByte, 2u);
    listed.memory.set_word(sector_reach::kSectors + 4u * 2u, Map::kSector);
    Beside again;
    expect(listed.add(again) == kList + 8u, "a room already listed is not added twice");

    Map shut;
    shut.memory.set_byte(Map::kBesideSector + kSectorDoor, 4u);
    shut.memory.set_word(kObjects, 0x80110000u);
    shut.memory.set_word(0x80110000u + 16u, 0x80120000u);
    Beside door;
    expect(shut.add(door) == kList + 16u, "a room whose own door is shut is still added, as the walk lists it");

    Map behind_door;
    behind_door.memory.set_byte(Map::kSector + kSectorDoor, 4u);
    behind_door.memory.set_word(kObjects, 0x80110000u);
    behind_door.memory.set_word(0x80110000u + 16u, 0x80120000u);
    Beside walled;
    expect(behind_door.add(walled) == kList + 8u, "nor a room past a listed room whose own door is shut, as the walk stops there");
    const std::array<uint8_t, 3> exterior{3u, 3u, 4u};
    behind_door.memory.set_word(kEnd, behind_door.add(walled, exterior));
    expect(behind_door.memory.word(kEnd) == kList + 16u && behind_door.memory.byte(kList + 8u + kRoomByte) == 3u,
           "only the resident exterior room is drawn with the door shut");
    behind_door.close(walled);
    expect(behind_door.memory.word(kEnd) == kList + 8u && behind_door.memory.byte(kListedAt + 3u) == 0xFFu,
           "the extra room is removed from the gameplay list");

    Map gone;
    gone.memory.set_word(sector_reach::kSectors + 4u * 2u, 0u);
    Beside unloaded;
    expect(gone.add(unloaded) == kList + 8u, "nor one out of memory");

    Beside odd;
    expect(odd.add(kList, kList + 4u, 8u, 1000, 1000, kAhead, 1u, map.memory, [](uint32_t, uint32_t) {}, [](uint32_t, uint32_t) {}) ==
               kList + 4u && odd.added() == 0u,
           "a list that is not whole entries is left alone");
}

void test_closed_door_camera_side() {
    Map map;
    map.memory.set_byte(Map::kSector + kSectorDoor, 3u);
    map.memory.set_word(kObjects, 0x80110000u);
    map.memory.set_word(0x80110000u + 12u, 0x80120000u);
    map.portal(Map::kPortals, 4160u, 5440u, 4352u, 5440u, 2u, 0u);
    map.portal(Map::kPortals + kPortalStride, 4352u, 5344u, 4160u, 5344u, 3u, 0xFFu);

    constexpr uint32_t kSavedSpan = 0x1234u, kSavedRoomWord = 0x45u;
    map.memory.set_word(kList + 8u, kSavedSpan);
    map.memory.set_word(kList + 8u + kRoomByte, kSavedRoomWord);

    Beside beside;
    constexpr uint32_t kCameraSideCases[][2]{{5434u, 2u}, {5354u, 3u}};
    for (const auto &[z, room] : kCameraSideCases) {
        const uint32_t end = map.add(beside, {}, 4248, static_cast<int32_t>(z));
        map.memory.set_word(kEnd, end);
        expect(end == kList + 16u && map.memory.byte(kList + 8u + kRoomByte) == room,
               "a closed door's threshold lists just the adjoining room on the camera side");
        expect(beside.camera_side(room) && !beside.camera_side(room == 2u ? 3u : 2u) &&
                   map.memory.byte(kListedAt + room) == 1u,
               "the camera-side room draws its objects with its mesh");
        map.close(beside);
        expect(map.memory.word(kEnd) == kList + 8u && map.memory.byte(kListedAt + room) == 0xFFu &&
                   !beside.camera_side(room) && map.memory.word(kList + 8u) == kSavedSpan &&
                   map.memory.word(kList + 8u + kRoomByte) == kSavedRoomWord,
               "after drawing the game's room list, entry marker and object visibility are restored");
    }
    expect(map.add(beside, {}, 4248, 5434, 3u) == kList + 8u,
           "a closed door in a different sector still stops the walk");
    expect(map.add(beside, {}, 4248, 5392) == kList + 8u,
           "from the middle of a closed door neither side is inferred");
    expect(map.add(beside, {}, INT32_MIN, INT32_MIN) == kList + 8u,
           "holding a camera at the minimum signed coordinates cannot put it within reach of either portal");

    constexpr uint32_t kOtherSector = 0x80100400u, kOtherPortal = Map::kPortals + 2u * kPortalStride;
    map.memory.set_word(sector_reach::kSectors + 4u * 4u, kOtherSector);
    map.memory.set_byte(kOtherSector + kSectorDoor, sector_reach::kNoSector);
    map.memory.set_word(kOtherSector + kSectorPortals, kOtherPortal);
    map.portal(kOtherPortal, 4240u, 5376u, 4240u, 5472u, 2u, 0xFFu);
    map.memory.set_word(kList + kRoomByte, 4u);
    map.memory.set_word(kList + 8u + kRoomByte, 1u);
    const uint32_t open_neighbor = map.add(beside, {}, 4248, 5434, 3u, kList + 16u);
    expect(open_neighbor == kList + 24u && map.memory.byte(kList + 16u + kRoomByte) == 2u && !beside.camera_side(2u),
           "the earlier open room independently lists the neighbor");
    map.memory.set_word(kEnd, open_neighbor);
    map.close(beside);
    const uint32_t earlier = map.add(beside, {}, 4248, 5434, 1u, kList + 16u);
    expect(earlier == kList + 24u && beside.added() == 1u && beside.camera_side(2u),
           "an earlier room may already have added the camera-side room, which still draws its objects");
    map.memory.set_word(kEnd, earlier);
    map.close(beside);
    map.memory.set_word(kList + kRoomByte, 1u);

    map.memory.set_word(sector_reach::kSectors + 4u * 2u, 0u);
    expect(map.add(beside, {}, 4248, 5434) == kList + 8u,
           "the nearby room is drawn only while resident in memory");
    map.memory.set_word(sector_reach::kSectors + 4u * 2u, Map::kBesideSector);

    map.portal(Map::kPortals, 0u, 96u, 192u, 96u, 2u, 0u);
    map.portal(Map::kPortals + kPortalStride, 384u, 0u, 192u, 0u, 3u, 0xFFu);
    const uint32_t offset = map.add(beside, {}, 264, 56);
    expect(offset == kList + 16u && beside.camera_side(3u),
           "offset door portals use the distance to their segments including the endpoints");
    map.memory.set_word(kEnd, offset);
    map.close(beside);

    map.memory.set_word(kList + kRoomByte, sector_reach::kNoSector);
    map.memory.set_word(sector_reach::kSectors + 4u * sector_reach::kNoSector, Map::kSector);
    expect(map.add(beside, {}, 264, 56, sector_reach::kNoSector) == kList + 8u && !beside.camera_side(3u),
           "the empty slot cannot serve as the camera sector even if the table word resembles a closed door");
    map.memory.set_word(kList + kRoomByte, 1u);

    const uint32_t last_entry = kList + 8u * (sector_reach::kNoSector - 1u), full = last_entry + 8u;
    for (uint32_t entry = kList + 8u; entry < full; entry += 8u)
        map.memory.set_word(entry + kRoomByte, 200u);
    const uint32_t filled = map.add(beside, {}, 264, 56, 1u, last_entry);
    expect(filled == full && map.memory.byte(kListedAt + 3u) == sector_reach::kNoSector - 1u,
           "the final entry uses the last valid room marker");
    map.memory.set_word(kEnd, filled);
    map.close(beside);
    expect(map.add(beside, {}, 264, 56, 1u, full) == full && !beside.camera_side(3u) &&
               map.memory.byte(kListedAt + 3u) == sector_reach::kNoSector,
           "a full list cannot append a room with the unlisted marker as its index");
}

void test_keep_bounds() {
    Sight sight;
    const Visit open{};
    sight.enter(0u, 1u, kScreen, open, kLists);
    Memory memory;
    const auto read = [&memory](uint32_t address) { return memory.read(address); };
    const auto write = [&memory](uint32_t address, uint32_t word) { memory.words[address] = word; };
    expect(keep(kList, kList + 8u * kMostRooms + 1u, 8u, sight, read, write) == kList + 8u * kMostRooms + 1u,
           "a list that is not whole entries is left alone");
    expect(keep(kList, kList + 16u, 0u, sight, read, write) == kList + 16u, "so is one with no stride");
}

void test_triton_arch_spans_the_portal() {
    constexpr uint32_t mesh = 0x80145D38u;
    Memory memory;
    memory.words[mesh] = 0xA80FFu;
    memory.words[mesh + 4u] = 0x128u;
    memory.words[mesh + 0x494u] = 0x00002174u;
    memory.words[mesh + 0x9F8u] = 0x1C08D300u;
    const auto read = [&memory](uint32_t address) { return memory.read(address); };
    expect(triton_arch_mesh(mesh, read), "the stock Triton arch mesh matches");
    expect(triton_arch_face(mesh, mesh + 0x49Cu) && triton_arch_face(mesh, mesh + 0x4F4u) &&
               triton_arch_face(mesh, mesh + 0x674u) && triton_arch_face(mesh, mesh + 0x9A4u) &&
               triton_arch_face(mesh, mesh + 0x9FCu), "both ends and the inner ring keep ordinary depth");
    expect(!triton_arch_face(0u, mesh + 0x4F4u) && !triton_arch_face(mesh, mesh + 0x4F0u) &&
               !triton_arch_face(mesh, mesh + 0x67Cu) && !triton_arch_face(mesh, mesh + 0xA04u),
           "nearby wall and floor faces keep their portal rules");
    memory.words[mesh + 0x494u] = 0u;
    expect(!triton_arch_mesh(mesh, read), "different geometry keeps its portal rules");
}

void test_prison_road_slope() {
    constexpr uint32_t mesh = 0x801D253Cu;
    Memory memory;
    memory.words[0x80071518u] = 14u;
    memory.words[mesh] = 0x6C01u;
    memory.words[mesh + 4u] = 0x10u;
    memory.words[mesh + 0x474u] = 0x07C20368u;
    unsigned reads = 0;
    const auto read = [&memory, &reads](uint32_t address) {
        ++reads;
        return memory.read(address);
    };
    expect(prison_road_slope(130u, mesh, read), "the Prison road slope keeps ordinary depth");
    expect(!prison_road_slope(129u, mesh, read), "another room keeps its portal rules");
    reads = 0;
    expect(!prison_road_slope(130u, 0x801FFB8Cu, read) && reads == 0u,
           "a mesh whose signature would leave RAM is rejected before any reads");
    memory.words[0x80071518u] = 12u;
    expect(!prison_road_slope(130u, mesh, read), "the same sector ID in another level keeps its portal rules");
    memory.words[0x80071518u] = 14u;
    memory.words[mesh + 0x474u] = 0u;
    expect(!prison_road_slope(130u, mesh, read), "a changed mesh keeps its portal rules");
}

}  // namespace

int main() {
    constexpr uint32_t part = 0x8014A274u;
    const auto read = [](uint32_t address) -> uint32_t {
        if (address == 0x1F800054u) return part;
        if (address == part) return 0x760FFu;
        return address == part + 4u ? 0xE8u : 0u;
    };
    expect(console_wall(0x2789F12Cu, 0x26498200u, part + 1484u, read), "the console wall spans the portal");
    expect(!console_wall(0x2789F12Cu, 0x26498200u, part + 1492u, read), "a different mesh record keeps its clipping");
    expect(!console_wall(0x2789F12Cu, 0x26498000u, part + 1484u, read), "a changed face keeps its clipping");
    test_a_span_at_the_frame_edge_reaches_past_it();
    test_widened();
    test_refused();
    test_spans();
    test_overlap();
    test_facing();
    test_listed();
    test_sight();
    test_projected_guard_sight();
    test_the_game_walk_spans();
    test_a_face_beside_its_span();
    test_visit_and_view();
    test_presentation_visit();
    test_objects();
    test_keep();
    test_beside();
    test_beside_rooms();
    test_closed_door_camera_side();
    test_keep_bounds();
    test_triton_arch_spans_the_portal();
    test_prison_road_slope();
    if (g_failures != 0) return 1;
    std::cout << "portal reach: PASS\n";
    return 0;
}
