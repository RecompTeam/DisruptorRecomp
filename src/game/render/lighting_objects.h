#pragma once

#include "game/frame/stock_frames.h"
#include "game/guest.h"
#include "game/render/blast_animation.h"
#include "game/render/object_steps.h"
#include "game/render/portal_reach.h"
#include "game/render/teleport_warp.h"
#include "gpu_ddgi.h"

#include <array>
#include <cstdint>

namespace disruptor::lighting_objects {

inline constexpr uint32_t kActorTypes = 0x80076E3Cu, kPickupTypes = 0x80071614u;

inline bool resident(uint32_t record, uint32_t size) {
    return objects::record_at(record) && shot_lights::in_ram(record, size);
}

template <class Memory>
bool describe_actor(const Memory &guest, uint32_t record, GpuDdgiObject &object) {
    const uint32_t state = guest.byte(record + 58u), animation = guest.byte(record + 59u);
    const uint32_t body = guest.word(kActorTypes + 4u * guest.byte(record + 54u));
    if (state == 255u || !resident(body, 806u) || animation >= guest.byte(body + 805u)) return false;
    const uint32_t base = guest.word(body);
    if (!resident(base, 20u * (animation + 1u))) return false;
    // The base pose supplies a stable extent even when the game selects a different view of the same animation.
    const uint32_t picture = base + 20u * animation;
    const uint32_t divisor = guest.word(body + 12u);
    if (divisor == 0u || divisor > 4096u) return false;
    object.half_width = 4.0f * guest.word(body + 28u) * guest.byte(picture + 8u) / divisor;
    object.half_height = 4.0f * guest.word(body + 24u) * guest.byte(picture + 9u) / divisor;
    object.identity = (static_cast<uint64_t>(record) << 16u) | guest.half(record + 20u);
    object.animation = picture;
    if (state == 4u && animation == shot_lights::kShotgunFireFrame)
        object.muzzle_power = shot_lights::shotgun_muzzle_power(guest, record, body, base, guest.word(base + 4u));
    object.contact = state == 7u || state == 8u ? GPU_DDGI_CONTACT_BODY : GPU_DDGI_CONTACT_ROUND;
    const uint32_t heading = 2u * guest.byte(record + 73u);
    object.axis[0] = static_cast<int16_t>(guest.half(0x80057998u + heading)) / 256.0f;
    object.axis[1] = static_cast<int16_t>(guest.half(0x80057798u + heading)) / 256.0f;
    return true;
}

template <class Memory>
bool describe_shot(const Memory &guest, uint32_t record, uint32_t tick, uint32_t mission, GpuDdgiObject &object) {
    const auto shot = shot_lights::appearance(guest, record);
    if (!shot.key || shot.gain <= 0.0f || shot.stage >= 4u) return false;
    const uint32_t frame = guest.byte(record + blast_animation::kFrameIndex);
    const uint32_t base = guest.word(shot.description);
    if (frame >= guest.byte(shot.description + 39u) || !resident(base, 16u * (frame + 1u))) return false;
    const auto picture = blast_animation::picture_at(guest, base + 16u * frame);
    const uint32_t units = guest.word(shot.description + (shot.stage ? 24u : 20u));
    const uint32_t across = guest.byte(shot.description + 48u + shot.stage);
    const uint32_t down = guest.byte(shot.description + 52u + shot.stage);
    if (!across || !down || !units || units > 65535u || picture.flags() != 1u ||
        (picture.page() & 0x20u) == 0u || picture.u() + picture.width() > 256u || picture.v() + picture.height() > 256u)
        return false;
    object.half_width = 4.0f * units * picture.width() / across;
    object.half_height = 4.0f * units * picture.height() / down;
    object.u = static_cast<uint8_t>(picture.u());
    object.v = static_cast<uint8_t>(picture.v());
    object.width = static_cast<uint8_t>(picture.width());
    object.height = static_cast<uint8_t>(picture.height());
    object.texpage = static_cast<uint16_t>(picture.page());
    object.clut = static_cast<uint16_t>(picture.clut());
    object.gain = shot.gain;
    object.identity = shot_lights::identities.observe(record, shot, tick, mission, guest.half(record + objects::kShotLife));
    return object.identity != 0;
}

template <class Memory>
bool describe_pickup(const Memory &guest, uint32_t record, GpuDdgiObject &object) {
    const uint32_t kind = guest.byte(record + 10u), table = guest.word(kPickupTypes);
    if (kind == 255u || !resident(table, 4u * (kind + 1u))) return false;
    const uint32_t picture = guest.word(table + 4u * kind);
    if (!resident(picture, 12u)) return false;
    object.identity = (static_cast<uint64_t>(record) << 16u) | kind;
    object.texpage = guest.half(picture);
    object.clut = guest.half(picture + 2u);
    object.u = guest.byte(picture + 4u);
    object.v = guest.byte(picture + 5u);
    object.width = guest.byte(picture + 6u);
    object.height = guest.byte(picture + 7u);
    object.half_width = 4.0f * guest.byte(picture + 8u);
    object.half_height = 4.0f * guest.byte(picture + 9u);
    if (kind < 10u && 2.0f * object.half_width >= 3.0f * object.half_height)
        object.contact = GPU_DDGI_CONTACT_WEAPON;
    object.axis[0] = 1.0f;
    return object.width && object.height && object.u + object.width <= 256 && object.v + object.height <= 256;
}

inline void capture(uint32_t pose, uint32_t mission, bool shadows, bool lights) {
    const Guest guest;
    if (!pose || teleport_warp::active(guest)) return;
    const auto tick = guest.word(stock_frames::kTicks);
    const int32_t eye[3] = {static_cast<int32_t>(guest.word(0x800775CCu)),
                            static_cast<int32_t>(guest.word(0x800775D0u)), static_cast<int32_t>(guest.word(0x800775C8u))};
    std::array<GpuDdgiObject, GPU_DDGI_OBJECTS> objects;
    int count = 0;
    const auto append = [&](uint32_t record, bool shot, bool pickup) {
        if (count >= GPU_DDGI_OBJECTS || !resident(record, shot ? 36u : pickup ? 16u : 104u)) return;
        const uint32_t offset = pickup ? 4u : 22u;
        const auto coord = [&](uint32_t index) {
            return shot ? static_cast<float>(static_cast<int32_t>(guest.word(record + 4u + 4u * index)))
                        : 8.0f * guest.half(record + offset + 2u * index);
        };
        GpuDdgiObject object{};
        object.centre[0] = -coord(1u);
        object.centre[1] = -coord(2u);
        object.centre[2] = coord(0u);
        const float dx = object.centre[0] + eye[0], dy = object.centre[1] + 8.0f * eye[1], dz = object.centre[2] - eye[2];
        if (dx * dx + dy * dy + dz * dz > 20000.0f * 20000.0f) return;
        if (shot ? !describe_shot(guest, record, tick, mission, object) :
            pickup ? !describe_pickup(guest, record, object) : !describe_actor(guest, record, object)) return;
        if (!shadows && !shot && !object.muzzle_power) return;
        if (object.half_width > 0 && object.half_width < 4096 && object.half_height > 0 && object.half_height < 4096)
            objects[count++] = object;
    };
    objects::each_object(guest, [&](uint32_t record, objects::Kind kind) {
        const bool shot = kind == objects::Kind::shot;
        if (shot ? lights : shadows || (lights && resident(record, 104u) && guest.byte(record + 58u) == 4u))
            append(record, shot, false);
    });
    if (shadows) {
        uint32_t visited = 0;
        for (uint32_t sector = 0; sector < objects::kSectorCount; ++sector) {
            uint32_t at = guest.word(portal_reach::kObjectTables[0] + 4u * sector);
            while (resident(at, 16u) && visited++ < objects::kMostObjects) {
                append(at, false, true);
                at = guest.word(at);
            }
        }
    }
    gpu_ddgi_note_objects(pose, objects.data(), count);
}

} // namespace disruptor::lighting_objects
