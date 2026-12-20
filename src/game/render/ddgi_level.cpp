#include "game/render/ddgi_level.h"

#include "game/guest.h"
#include "game/render/far_rendering.h"
#include "game/render/mover_steps.h"
#include "game/render/room_surfaces.h"
#include "game_host.h"
#include "gpu_ddgi.h"
#include "mod_plugins.h"
#include "game/render/portal_reach.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <list>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace disruptor::ddgi_level {
namespace {

/* The level's rooms as the renderer 0x80040E68 walks them and the mesh renderer 0x80046134 reads their meshes. */
constexpr uint32_t kRoomCount = 0x800715A0u;   /* gp+1108, set at level load 0x80016EB4 */
constexpr uint32_t kRoomOrder = 0x80075E9Cu;   /* the rooms' indices in load order */
constexpr uint32_t kRooms = 0x800776E4u;       /* room pointers by index */
constexpr uint32_t kTextures = 0x8007162Cu;    /* gp+0x4E0: two words a texture, clut and uv0, tpage and uv1 */
constexpr uint32_t kRamEnd = 0x80200000u;
constexpr int kMostRooms = 256;
constexpr int kMostChunks = 512;
constexpr int kMostEntries = 1024;              /* a face's corner is a 10-bit index */
constexpr int kMostTriangles = GPU_DDGI_LEVEL_TRIS;
constexpr int32_t kMostOrigin = 1 << 24;   /* room origins times 8 stay well inside 32 bits */
constexpr int kEveryDraws = 30;

bool in_ram(uint32_t address, uint32_t bytes) { return address >= 0x80000000u && address < kRamEnd && kRamEnd - address >= bytes; }

int32_t signed_word(uint32_t address) { return static_cast<int32_t>(psx_mod_read_word(address)); }

struct Corner {
    float world[3];
    uint8_t light[3];
};

/* 0x800464F0's near colour: 2 x a byte below 128, else the 15-bit entry byte - 128 steps down from the vertex words. */
template <class ReadByte>
bool vertex_light(uint8_t byte, uint32_t block, uint32_t end, uint8_t out[3], const ReadByte &read_byte) {
    if (byte < 128u) {
        out[0] = out[1] = out[2] = static_cast<uint8_t>(2u * byte);
        return true;
    }
    const uint32_t back = 2u * (byte - 127u);
    if (end - block < back) return false;
    const uint32_t entry = end - back;
    const uint32_t colour = read_byte(entry) | static_cast<uint32_t>(read_byte(entry + 1)) << 8;
    out[0] = static_cast<uint8_t>((colour & 31u) << 3);
    out[1] = static_cast<uint8_t>(((colour >> 5) & 31u) << 3);
    out[2] = static_cast<uint8_t>(((colour >> 10) & 31u) << 3);
    return true;
}

uint32_t balcony_door_leaf(uint8_t sector, uint32_t mesh, const int32_t origin[3]) {
    if ((sector != 126u && sector != 127u) || origin[1] != 12032 || origin[2] != 1408) return 0;
    const bool east = sector == 127u;
    const uint32_t offset = east ? 0xFCu : 0xF4u;
    if (origin[0] != (east ? 12416 : 11840) || !in_ram(mesh, offset + 0x238u) ||
        psx_mod_read_word(mesh) != ((offset << 8) | 0xFFu)) return 0;
    const uint32_t leaf = mesh + offset;
    return psx_mod_read_word(leaf) == 0x238FFu && psx_mod_read_word(leaf + 4u) == 0x40u ? leaf : 0u;
}

class LevelReader {
public:
    void invalidate() { ranges_.clear(); }
    uint64_t geometry_revision() const { return geometry_revision_; }

    bool read_level(std::vector<GpuDdgiTriangle> &out, uint64_t &digest, const std::bitset<256> &moving = {}) {
        const uint8_t *ram = psx_level_cache_ram();
        const auto additions = disruptor_room_additions();
        if (ram && !ranges_.empty() && psx_mod_read_word(kRoomCount) == cached_rooms_ &&
            psx_mod_read_word(kTextures) == cached_textures_ && additions == additions_ &&
            cached_moving_ == moving && source_matches(ram)) {
            digest = cached_digest_;
            refresh_materials(out);
            return true;
        }
        ranges_.clear();
        bytes_.clear();
        face_tiles_.clear();
        used_tiles_.reset();
        ++geometry_revision_;
        additions_ = additions;
        cache_ram_ = ram;
        caching_ = ram != nullptr;
        bool ok = read(out, digest, nullptr, nullptr, &moving);
        if (!ok || !caching_) ranges_.clear();
        else { cached_digest_ = digest; cached_moving_ = moving; }
        caching_ = false;
        return ok;
    }

    /* The faces of every room, or false when a structure does not read as the mesh renderer's. */
    bool read(std::vector<GpuDdgiTriangle> &out, uint64_t &digest, std::bitset<256> *remaining = nullptr,
              std::array<float, kMostRooms> *ceilings = nullptr, const std::bitset<256> *moving = nullptr) {
        out.clear();
        digest = faces_ = materials_ = 1469598103934665603ull;
        stand_ins_ = 0;
        const uint32_t rooms = psx_mod_read_word(kRoomCount), textures = psx_mod_read_word(kTextures);
        if (rooms == 0 || rooms > kMostRooms || !in_ram(textures, 8)) return false;
        if (caching_) {
            cached_rooms_ = rooms;
            cached_textures_ = textures;
            retain(kRoomOrder, rooms);
            retain(room_surfaces::kMission, 1u);
            retain(room_surfaces::kLoaded, 1u);
            retain(training_exit_trim::kTextureCountAddress, 4u);
        }
        mix(digest, rooms);
        for (uint32_t i = 0; i < rooms; ++i) {
            const auto sector = psx_mod_read_byte(kRoomOrder + i);
            if (remaining && !remaining->test(sector)) continue;
            if (remaining) remaining->reset(sector);
            const uint32_t room = psx_mod_read_word(kRooms + 4u * sector);
            if (!in_ram(room, 0x24)) return false;
            retain(kRooms + 4u * sector, 4);
            retain(room + 0x10, 0x14);
            const uint32_t mesh = psx_mod_read_word(room + 0x10);
            const int32_t origin[3] = {signed_word(room + 0x18), signed_word(room + 0x1C), signed_word(room + 0x20)};
            for (const int32_t value : origin)
                if (value <= -kMostOrigin || value >= kMostOrigin) return false;
            mix(digest, mesh);
            const bool mover = moving && moving->test(sector);
            mix(digest, mover);
            for (const int32_t value : origin) mix(digest, static_cast<uint32_t>(value));
            const size_t first = out.size();
            // A moving door is drawn by the game at its current height, while the night mask keeps its mesh for the whole area.
            const uint32_t moving_door = remaining ? balcony_door_leaf(sector, mesh, origin) : 0u;
            if (mesh && !read_mesh(mesh, origin, textures, out, digest, moving_door, mover)) return false;
            if (moving && mesh && additions_ != DISRUPTOR_NO_ADDITIONS &&
                !read_additions(sector, room, mesh, origin, textures, out, digest))
                return false;
            if (ceilings) {
                float &top = (*ceilings)[sector];
                top = static_cast<float>(origin[2]);
                for (size_t face = first; face < out.size(); ++face)
                    for (const auto &point : out[face].world) top = std::max(top, -point[1] / 8.0f);
            }
        }
        return true;
    }

    bool read_moving_sector(uint8_t sector, std::vector<GpuDdgiTriangle> &out, uint32_t &mesh) {
        const uint32_t room = psx_mod_read_word(kRooms + 4u * sector), textures = psx_mod_read_word(kTextures);
        if (!in_ram(room, 0x24) || !in_ram(textures, 8)) return false;
        mesh = psx_mod_read_word(room + 0x10);
        if (!mesh) return false;
        const uint8_t *ram = psx_level_cache_ram();
        if (ram && !ranges_.empty() && cached_sector_ == sector && cached_textures_ == textures && source_matches(ram)) {
            refresh_materials(out);
            return true;
        }
        out.clear();
        ranges_.clear();
        bytes_.clear();
        face_tiles_.clear();
        used_tiles_.reset();
        cache_ram_ = ram;
        caching_ = ram != nullptr;
        cached_sector_ = sector;
        cached_textures_ = textures;
        retain(kRooms + 4u * sector, 4);
        retain(room + 0x10, 0x14);
        const int32_t origin[3] = {signed_word(room + 0x18), signed_word(room + 0x1C), signed_word(room + 0x20)};
        for (const int32_t value : origin) {
            if (value <= -kMostOrigin || value >= kMostOrigin) { ranges_.clear(); caching_ = false; return false; }
        }
        uint64_t digest = 1469598103934665603ull;
        const bool read = read_mesh(mesh, origin, textures, out, digest, 0u, true, true);
        if (!read || !caching_) ranges_.clear();
        caching_ = false;
        return read;
    }

    uint64_t faces() const { return faces_; }
    int stand_ins() const { return stand_ins_; }
    uint64_t materials() const { return materials_; }

private:
    static void mix(uint64_t &digest, uint32_t value) { digest = (digest ^ value) * 1099511628211ull; }

    bool read_additions(uint32_t sector, uint32_t room, uint32_t mesh, const int32_t origin[3], uint32_t textures,
                        std::vector<GpuDdgiTriangle> &out, uint64_t &digest) {
        const Guest guest;
        if (sector == room_surfaces::kTrainingStart) {
            const uint32_t tile = textures + 8u * room_surfaces::kGrilleTrim;
            if (in_ram(tile, 8u)) retain(tile, 8u);
        } else if (sector == room_surfaces::kPillars || sector == training_exit_trim::kSector) {
            for (const uint32_t tile : {8u, training_exit_trim::kJambMaterial, training_exit_trim::kCeilingMaterial})
                if (in_ram(textures + 8u * tile, 8u)) retain(textures + 8u * tile, 8u);
        }
        const auto append = [&](const auto &words) {
            return read_mesh<true>(0, origin, textures, out, digest, 0, false, false, words);
        };
        if (additions_ == DISRUPTOR_ALL_ADDITIONS && !room_surfaces::visit(guest, sector, room, mesh, textures, append))
            return false;
        const auto *tile = room_surfaces::deck(guest, mesh);
        return !tile || append(*tile);
    }

    template <bool Authored = false>
    bool read_mesh(uint32_t at, const int32_t origin[3], uint32_t textures, std::vector<GpuDdgiTriangle> &out,
                   uint64_t &digest, uint32_t moving_door, bool mover = false, bool moving_only = false,
                   std::span<const uint32_t> words = {}) {
        const auto contains = [words](uint32_t address, uint32_t bytes) {
            if constexpr (Authored) return address <= words.size_bytes() && bytes <= words.size_bytes() - address;
            else return in_ram(address, bytes);
        };
        const auto word_at = [words](uint32_t address) {
            if constexpr (Authored) return words[address / 4u];
            else return psx_mod_read_word(address);
        };
        const auto byte_at = [&word_at](uint32_t address) {
            if constexpr (Authored) return static_cast<uint8_t>(word_at(address & ~3u) >> (8u * (address & 3u)));
            else return psx_mod_read_byte(address);
        };
        for (int chunk = 0; chunk < kMostChunks; ++chunk) {
            if (!contains(at, 4)) return false;
            const uint32_t header = word_at(at), size = header >> 8;
            if (header & 0x80000000u) {
                if constexpr (!Authored) retain(at, 4);
                return true;
            }
            if (size < 16 || !contains(at, size)) return false;
            const uint32_t lights = word_at(at + 4);
            if (lights >= size) return false;
            const uint32_t end = at + size;
            if constexpr (!Authored) retain(at, size);
            mix(digest, header);
            mix(digest, lights);
            /* 0x800461AC: a block whose low byte names a room draws only while that room is unseen, a stand-in for it. */
            const bool stand_in = (header & 255u) != 255u;
            if (stand_in || (moving_door != 0u && at == moving_door) || (moving_only && chunk == 0)) {
                stand_ins_ += stand_in;
                at = end;
                continue;
            }
            uint32_t vertex = at + 8 + lights;
            entries_.clear();
            for (;;) {
                if (vertex + 4 > end) return false;
                const uint32_t word = word_at(vertex);
                vertex += 4;
                if (word == 0xFFFFFFFFu) break;
                mix(digest, word);
                const int32_t a = static_cast<int32_t>((word >> 20) & 1023u), b = static_cast<int32_t>((word >> 10) & 1023u),
                              c = static_cast<int32_t>(word & 1023u);
                Corner corner{{static_cast<float>(-(origin[1] * 8 + b * 16)), static_cast<float>(-(origin[2] * 8 + c * 16)),
                               static_cast<float>(origin[0] * 8 + a * 16)},
                              {}};
                for (uint32_t copy = 0; copy <= word >> 30; ++copy) {
                    const uint32_t record = static_cast<uint32_t>(entries_.size());  /* each record its own light byte */
                    if (record >= lights ||
                        !vertex_light(byte_at(at + 8 + record), at + 8, at + 8 + lights, corner.light, byte_at))
                        return false;
                    entries_.push_back(corner);
                }
                if (entries_.size() > kMostEntries) return false;
            }
            mix(digest, static_cast<uint32_t>(entries_.size()));
            uint32_t face = vertex;
            for (;;) {
                if (face + 4 > end) return false;
                const uint32_t first = word_at(face);
                if (first == 0xFFFFFFFFu) break;
                if (face + 8 > end) return false;
                const uint32_t second = word_at(face + 4);
                face += 8;
                mix(faces_, first);
                mix(faces_, second);
                const uint32_t refs[4] = {first >> 22, (first >> 12) & 1023u, second >> 22, (second >> 12) & 1023u};
                if (refs[0] >= entries_.size() || refs[1] >= entries_.size() || refs[2] >= entries_.size() ||
                    refs[3] >= entries_.size())
                    return false;
                const uint32_t tile = (first >> 2) & 1023u;
                const uint32_t texture = textures + tile * 8u;
                if (!in_ram(texture, 8)) return false;
                const uint32_t clut_uv = psx_mod_read_word(texture), page_uv = psx_mod_read_word(texture + 4);
                mix(materials_, clut_uv);
                mix(materials_, page_uv);
                if (caching_) {
                    used_tiles_.set(tile);
                    tile_words_[tile] = {clut_uv, page_uv};
                    face_tiles_.push_back(static_cast<uint16_t>(tile));
                }
                const uint32_t corner[4] = {refs[0], refs[1], refs[3], refs[2]};
                for (const auto &three : kHalves) {
                    if (out.size() >= kMostTriangles) return false;
                    GpuDdgiTriangle triangle{};
                    for (int k = 0; k < 3; ++k) {
                        for (int axis = 0; axis < 3; ++axis) triangle.world[k][axis] = entries_[corner[three[k]]].world[axis];
                        for (int channel = 0; channel < 3; ++channel)
                            triangle.colour[k][channel] = entries_[corner[three[k]]].light[channel];
                    }
                    set_material(triangle, three, {clut_uv, page_uv});
                    triangle.flags = static_cast<uint8_t>(1u | (mover && chunk > 0 ? GPU_DDGI_TRI_MOVING : 0u));
                    out.push_back(triangle);
                }
            }
            if (face + 4 != end) return false;
            at = face + 4;
        }
        return false;
    }

    using Tile = std::array<uint32_t, 2>;
    struct Range { uint32_t address, size; size_t offset; };

    void retain(uint32_t address, uint32_t size) {
        if (!caching_) return;
        if (size > 0x200000u - bytes_.size()) { caching_ = false; return; }
        const uint8_t *first = cache_ram_ + (address - 0x80000000u);
        ranges_.push_back({address, size, bytes_.size()});
        bytes_.insert(bytes_.end(), first, first + size);
    }

    bool source_matches(const uint8_t *ram) const {
        for (const auto &range : ranges_)
            if (std::memcmp(ram + (range.address - 0x80000000u), bytes_.data() + range.offset, range.size)) return false;
        return true;
    }

    static void set_material(GpuDdgiTriangle &triangle, const int (&half)[3], Tile words) {
        const uint8_t u = static_cast<uint8_t>(words[0]), v = static_cast<uint8_t>(words[0] >> 8);
        const uint8_t uv[4][2] = {{u, v}, {static_cast<uint8_t>(words[1]), static_cast<uint8_t>(words[1] >> 8)},
                                  {u, static_cast<uint8_t>(v + 31)}, {static_cast<uint8_t>(u + 31), static_cast<uint8_t>(v + 31)}};
        for (int i = 0; i < 3; ++i) std::memcpy(triangle.uv[i], uv[half[i]], 2);
        triangle.clut = static_cast<uint16_t>(words[0] >> 16);
        triangle.texpage = static_cast<uint16_t>(words[1] >> 16);
    }

    void refresh_materials(std::vector<GpuDdgiTriangle> &out) {
        std::bitset<1024> changed;
        for (size_t tile = 0; tile < tile_words_.size(); ++tile) {
            if (!used_tiles_[tile]) continue;
            const uint32_t at = cached_textures_ + static_cast<uint32_t>(tile) * 8;
            Tile words{psx_mod_read_word(at), psx_mod_read_word(at + 4)};
            if (words != tile_words_[tile]) { tile_words_[tile] = words; changed.set(tile); }
        }
        if (changed.none()) return;
        materials_ = 1469598103934665603ull;
        for (size_t face = 0; face < face_tiles_.size(); ++face) {
            const auto tile = face_tiles_[face];
            const Tile words = tile_words_[tile];
            mix(materials_, words[0]);
            mix(materials_, words[1]);
            if (changed[tile])
                for (int half = 0; half < 2; ++half) set_material(out[2 * face + half], kHalves[half], words);
        }
    }

    const uint8_t *cache_ram_ = nullptr;
    bool caching_ = false;
    uint32_t cached_rooms_ = 0, cached_textures_ = 0;
    uint32_t cached_sector_ = 256u;
    DisruptorRoomAdditions additions_ = DISRUPTOR_NO_ADDITIONS;
    uint64_t cached_digest_ = 0, geometry_revision_ = 0;
    std::bitset<256> cached_moving_;
    std::vector<Range> ranges_;
    std::vector<uint8_t> bytes_;
    std::vector<uint16_t> face_tiles_;
    std::bitset<1024> used_tiles_;
    std::array<Tile, 1024> tile_words_{};
    static constexpr int kHalves[2][3] = {{0, 1, 2}, {2, 1, 3}};  /* wound alike, as the frame recorder's */
    std::vector<Corner> entries_;
    uint64_t faces_ = 0, materials_ = 0;
    int stand_ins_ = 0;
};

LevelReader g_reader;
struct MovingSector { uint32_t mesh = 0; uint8_t sector = 0; LevelReader reader; std::vector<GpuDdgiTriangle> faces; };
std::array<MovingSector, disruptor::movers::kMostMovers> g_moving_parts;
std::bitset<256> g_moving_sectors;
std::bitset<256> g_published_moving;
std::vector<GpuDdgiTriangle> g_moving_faces;
uint32_t g_moving_pose = 0;
size_t g_moving_count = 0;
bool g_moving_complete = false;

bool read_mover_sectors(std::bitset<256> &sectors) {
    sectors.reset();
    const uint32_t count = psx_mod_read_word(disruptor::movers::kMoverCount);
    const uint32_t list = psx_mod_read_word(disruptor::movers::kMoverList);
    if (!count) return true;
    if (count > disruptor::movers::kMostMovers || !in_ram(list, count * 4u)) return false;
    for (uint32_t index = 0; index < count; ++index) {
        const uint32_t mover = psx_mod_read_word(list + 4u * index);
        if (!in_ram(mover, 16u)) return false;
        const uint8_t sector = psx_mod_read_byte(mover + 14u);
        if (sector != disruptor::movers::kNoSector) sectors.set(sector);
    }
    return true;
}
std::vector<GpuDdgiTriangle> g_faces;
uint64_t g_published_geometry = 0;
uint64_t g_published = 0, g_shape = 0, g_face_words = 0, g_materials = 0;
int g_draws = kEveryDraws; /* the first draw with lighting on reads at once */
bool g_told = false;

struct NightRooms {
    std::bitset<256> rooms;
    std::array<std::array<uint32_t, 7>, kMostRooms> layouts{};
    uint32_t textures = 0, generation = 0;
    bool operator==(const NightRooms &) const = default;
};
struct NightArea {
    NightRooms key;
    std::vector<PsxNightVertex> vertices;
    int id = 0;
};
constexpr size_t kNightAreaLimit = 64;
std::list<std::shared_ptr<const NightArea>> night_areas;
std::mutex night_mutex;
int next_night_id = 1;
uint32_t night_generation = 0;
std::atomic<bool> night_requested{false};
NightRooms failed_rooms;
uint32_t failed_at = 0;

void add_unloaded_portals(NightArea &area, const std::array<float, kMostRooms> &ceilings) {
    namespace portal = disruptor::portal_reach;
    for (unsigned sector = 0; sector < kMostRooms; ++sector) {
        if (!area.key.rooms.test(sector)) continue;
        const uint32_t room = psx_mod_read_word(kRooms + 4u * sector);
        uint32_t gate = psx_mod_read_word(room + portal::kSectorPortals);
        for (unsigned i = 0; i < portal::kMostPortals && in_ram(gate, portal::kPortalStride); ++i, gate += portal::kPortalStride) {
            const uint32_t a = psx_mod_read_word(gate), b = psx_mod_read_word(gate + 4);
            if (a == 0xFFFFFFFFu) break;
            const uint8_t next = psx_mod_read_byte(gate + sector_reach::kPortalSector);
            if (next != sector_reach::kNoSector && !area.key.rooms.test(next)) {
                const uint32_t heights = psx_mod_read_word(gate + 8);
                const float low = static_cast<int16_t>(heights), high = std::min(ceilings[sector], float(static_cast<int16_t>(heights >> 16)));
                const float ax = static_cast<int16_t>(a), az = static_cast<int16_t>(a >> 16);
                const float bx = static_cast<int16_t>(b), bz = static_cast<int16_t>(b >> 16);
                if (low < high) {
                    for (const int corner : {0, 1, 2, 2, 1, 3})
                        area.vertices.push_back({{corner & 1 ? bx : ax, corner < 2 ? low : high, corner & 1 ? bz : az},
                                                 {az - bz, bx - ax}, static_cast<uint16_t>(corner), 0xFFFFu});
                }
            }
            if (psx_mod_read_byte(gate + portal::kPortalLast) == 255u) break;
        }
    }
}
}  // namespace

int night_area(std::size_t queued_frames) {
    if (!night_requested.load(std::memory_order_relaxed)) return 0;
    const uint32_t count = psx_mod_read_word(kRoomCount);
    if (!count || count > kMostRooms) return 0;
    NightRooms key;
    key.textures = psx_mod_read_word(kTextures);
    key.generation = night_generation;
    for (uint32_t i = 0; i < count; ++i) {
        const auto sector = psx_mod_read_byte(kRoomOrder + i);
        const auto room = psx_mod_read_word(kRooms + 4u * sector);
        if (!in_ram(room, 44)) return 0;
        key.rooms.set(sector);
        key.layouts[sector] = {room, psx_mod_read_word(room + 0x10), psx_mod_read_word(room + 0x14),
                               psx_mod_read_word(room + 0x18), psx_mod_read_word(room + 0x1C),
                               psx_mod_read_word(room + 0x20), psx_mod_read_word(room + 0x28)};
    }
    {
        const std::scoped_lock lock(night_mutex);
        const auto known = std::find_if(night_areas.begin(), night_areas.end(),
                                        [&](const auto &area) { return area->key == key; });
        if (known != night_areas.end()) {
            night_areas.splice(night_areas.begin(), night_areas, known);
            return night_areas.front()->id;
        }
    }
    const uint32_t tick = psx_mod_read_word(0x8005B920u);
    if (key == failed_rooms && tick - failed_at < 60u) return 0;
    disruptor_far_rendering_trim_triton_balcony();
    LevelReader reader;
    std::vector<GpuDdgiTriangle> triangles;
    uint64_t digest;
    auto remaining = key.rooms;
    std::array<float, kMostRooms> ceilings{};
    if (!reader.read(triangles, digest, &remaining, &ceilings) || triangles.empty()) {
        failed_rooms = key;
        failed_at = tick;
        return 0;
    }
    auto area = std::make_shared<NightArea>();
    area->key = key;
    area->vertices.reserve(triangles.size() * 3);
    for (const auto &triangle : triangles) {
        for (int i = 0; i < 3; ++i) {
            const auto &point = triangle.world[i];
            area->vertices.push_back({{point[2] / 8.0f, -point[1] / 8.0f, -point[0] / 8.0f},
                                      {float(triangle.uv[i][0]), float(triangle.uv[i][1])}, triangle.clut, triangle.texpage});
        }
    }
    add_unloaded_portals(*area, ceilings);
    const std::scoped_lock lock(night_mutex);
    area->id = next_night_id;
    next_night_id = next_night_id == std::numeric_limits<int>::max() ? 1 : next_night_id + 1;
    night_areas.push_front(area);
    while (night_areas.size() > kNightAreaLimit + queued_frames) night_areas.pop_back();
    return area->id;
}

const PsxNightVertex *night_geometry(int area, int *vertices) {
    night_requested.store(true, std::memory_order_relaxed);
    // The draw can upload its geometry after releasing the cache lock.
    static thread_local std::shared_ptr<const NightArea> reading;
    const std::scoped_lock lock(night_mutex);
    const auto found = std::find_if(night_areas.begin(), night_areas.end(),
                                    [area](const auto &candidate) { return candidate->id == area; });
    reading = found != night_areas.end() ? *found : nullptr;
    *vertices = reading ? static_cast<int>(reading->vertices.size()) : 0;
    return reading ? reading->vertices.data() : nullptr;
}

void invalidate_night_area() {
    ++night_generation;
    g_reader.invalidate();
    g_published = 0;
    g_draws = kEveryDraws;
    g_moving_pose = 0;
    g_moving_sectors.reset();
    g_published_moving.reset();
    for (auto &part : g_moving_parts) part.reader.invalidate();
}

void begin_moving_frame(uint32_t pose) {
    if (!gl_renderer_ddgi_shadows() && !gl_renderer_ddgi_lamps()) return;
    g_moving_pose = pose;
    g_moving_count = 0;
    g_moving_complete = read_mover_sectors(g_moving_sectors);
    if (!g_moving_complete) { g_moving_sectors.reset(); return; }
    if (g_moving_sectors != g_published_moving) g_draws = kEveryDraws;
    for (size_t sector = 0; sector < g_moving_sectors.size(); ++sector) {
        if (!g_moving_sectors.test(sector)) continue;
        MovingSector &part = g_moving_parts[g_moving_count++];
        part.sector = static_cast<uint8_t>(sector);
        if (!part.reader.read_moving_sector(part.sector, part.faces, part.mesh)) g_moving_complete = false;
    }
}

void note_moving_mesh(uint32_t pose, uint32_t mesh) {
    if (pose != g_moving_pose || !g_moving_complete) return;
    for (size_t index = 0; index < g_moving_count; ++index) {
        MovingSector &part = g_moving_parts[index];
        if (part.mesh == mesh && !part.reader.read_moving_sector(part.sector, part.faces, part.mesh))
            g_moving_complete = false;
    }
}

void publish_moving_frame(uint32_t pose) {
    if (!pose || pose != g_moving_pose) return;
    g_moving_faces.clear();
    if (g_moving_complete) {
        for (size_t index = 0; index < g_moving_count; ++index) {
            const auto &faces = g_moving_parts[index].faces;
            if (faces.size() > kMostTriangles - g_moving_faces.size()) { g_moving_complete = false; break; }
            g_moving_faces.insert(g_moving_faces.end(), faces.begin(), faces.end());
        }
    }
    const bool complete = g_moving_complete && g_moving_sectors == g_published_moving && g_published != 0;
    gpu_ddgi_note_moving_faces(pose, g_moving_faces.data(), complete ? static_cast<int>(g_moving_faces.size()) : -1,
                               gpu_ddgi_level_source_revision());
    g_moving_pose = 0;
}

void publish_if_changed() {
    if (!gl_renderer_ddgi() && !gl_renderer_ddgi_shadows() && !gl_renderer_ddgi_lamps()) {
        g_published = 0;
        g_draws = kEveryDraws;
        return;
    }
    if (++g_draws < kEveryDraws) return;
    g_draws = 0;
    uint64_t digest = 0;
    const auto began = std::chrono::steady_clock::now();
    const bool read = g_reader.read_level(g_faces, digest, g_moving_sectors);
    if (std::getenv("PSX_DDGI"))
        std::fprintf(stderr, "disruptor: level read in %.2f ms, %zu faces, %d stand-in blocks left out\n",
                     std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count(), g_faces.size(),
                     g_reader.stand_ins());
    if (!read) {
        if (!g_told) std::fprintf(stderr, "disruptor: the level's meshes did not read whole, the lighting keeps the faces it had\n");
        g_told = true;
        return;
    }
    /* Materials count too: the game rewrites animated textures' entries every frame (measured on mission 2), the probes see
     * the phase of every 30th draw, and with the same corners the renderer repacks them into the BVH it has. */
    const uint64_t whole = digest ^ g_reader.faces() * 31u ^ g_reader.materials() * 131u;
    if (whole == g_published) return;
    if (std::getenv("PSX_DDGI"))
        std::fprintf(stderr, "disruptor: level read changed: shape %d faces %d materials %d\n", digest != g_shape,
                     g_reader.faces() != g_face_words, g_reader.materials() != g_materials);
    const auto publish = g_published && g_published_geometry == g_reader.geometry_revision()
                           ? gpu_ddgi_set_level_materials : gpu_ddgi_set_level;
    if (!publish(g_faces.data(), static_cast<int>(g_faces.size()))) return;
    g_published_geometry = g_reader.geometry_revision();
    g_published_moving = g_moving_sectors;
    g_shape = digest, g_face_words = g_reader.faces(), g_materials = g_reader.materials();
    g_published = whole;
}

}  // namespace disruptor::ddgi_level
