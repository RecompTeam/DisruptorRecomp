#include "game_host.h"

#include "game/frame/stock_frames.h"
#include "mod_plugins.h"

namespace {

constexpr uint32_t kSoundTable = 0x800716D4u;  // gp+1416: sixteen bytes per sound
constexpr uint32_t kPickupSound = 34u;
constexpr uint32_t kSoundId = 14u;
constexpr uint32_t kPickupDescriptor = kPickupSound * 16u;

} // namespace

extern "C" int psx_game_audio_group_voice(unsigned voice, uint32_t sample_address) {
    using namespace disruptor::stock_frames;
    if (voice >= kSoundSlotCount || !sample_address) return 0;
    const uint32_t slot = kSoundSlots + voice * kSoundSlotBytes;
    // The slot can be freed before its SPU voice finishes releasing.
    if (psx_mod_read_byte(slot + kSoundId) != kPickupSound) return 0;
    if (psx_mod_read_word(0x80012AC4u) != 0xA0323DE6u) return 0; // the game's sound ID store
    const uint32_t table = psx_mod_read_word(kSoundTable);
    if ((table & 3u) || table < 0x80000000u || table > 0x80200000u - kPickupDescriptor - 16u) return 0;
    return psx_mod_read_word(table + kPickupDescriptor) == sample_address;
}
