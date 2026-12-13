#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spu.c"

#define CHECK(condition) do { \
    if (!(condition)) { fprintf(stderr, "line %d: %s\n", __LINE__, #condition); exit(1); } \
} while (0)

uint64_t s_frame_count;
static uint64_t test_cycles;
uint64_t psx_get_cycle_count(void) { return test_cycles; }
void audio_trace_pcm(int tap, const int16_t *pcm, int frames) { (void)tap; (void)pcm; (void)frames; }
void audio_trace_event(uint16_t kind, uint32_t a, uint32_t b) { (void)kind; (void)a; (void)b; }
void psx_irq_raise(uint32_t bit, uint32_t detail) { (void)bit; (void)detail; }
uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t bytes) { (void)data; (void)bytes; return crc; }
static int enhanced_audio;
int psx_game_enhanced_audio(void) { return enhanced_audio; }
static bool shadow_enabled;
bool spu_shadow_enabled(void) { return shadow_enabled; }
void spu_shadow_reset(void) {}
void spu_shadow_process(int16_t *pcm, int frames) { (void)pcm; (void)frames; }

enum { RAM_BYTES = 2 * 1024 * 1024, PICKUP_ADDRESS = 0x2000, EFFECT_ADDRESS = 0x3000 };
static uint8_t guest_ram[RAM_BYTES];

uint8_t psx_mod_read_byte(uint32_t address) {
    CHECK(address >= 0x80000000u && address < 0x80200000u);
    return guest_ram[address - 0x80000000u];
}

uint32_t psx_mod_read_word(uint32_t address) {
    uint32_t value;
    CHECK(address >= 0x80000000u && address <= 0x80200000u - sizeof(value));
    memcpy(&value, guest_ram + address - 0x80000000u, sizeof(value));
    return value;
}

static void guest_word(uint32_t address, uint32_t value) {
    memcpy(guest_ram + address - 0x80000000u, &value, sizeof(value));
}

static void slot(unsigned voice, unsigned sound) {
    guest_ram[0x73DD8u + 24u * voice + 12u] = 1;
    guest_ram[0x73DD8u + 24u * voice + 14u] = (uint8_t)sound;
}

static void looping_sample(unsigned address, uint8_t packed) {
    memset(spu_ram + address, 0, 32);
    spu_ram[address + 1] = 4;
    spu_ram[address + 17] = 3;
    memset(spu_ram + address + 2, packed, 14);
    memset(spu_ram + address + 18, packed, 14);
}

static void prepare(void) {
    test_cycles = 0;
    spu_init();
    shadow_enabled = false;
    memset(guest_ram, 0, sizeof guest_ram);
    guest_word(0x80012AC4u, 0xA0323DE6u);
    guest_word(0x800716D4u, 0x80080000u);
    guest_word(0x80080000u + 34u * 16u, PICKUP_ADDRESS);
    looping_sample(PICKUP_ADDRESS, 0x77);
    looping_sample(EFFECT_ADDRESS, 0x33);
    spu_write(0x1F801DAAu, 0x8000u);
    spu_write(0x1F801D80u, 0x3FFFu);
    spu_write(0x1F801D82u, 0x3FFFu);
}

static void voice(unsigned index, unsigned sound, unsigned address, uint16_t left, uint16_t right) {
    slot(index, sound);
    spu_regs[index * 8u] = left;
    spu_regs[index * 8u + 1u] = right;
    spu_regs[index * 8u + 2u] = 0x1000u;
    spu_regs[index * 8u + 3u] = (uint16_t)(address >> 3);
    spu_regs[index * 8u + 4u] = 0x000Fu;
    spu_regs[index * 8u + 7u] = (uint16_t)(address >> 3);
}

static void classification_and_single_pickup(void) {
    prepare();
    voice(0, 34, PICKUP_ADDRESS, 0x2000, 0x2000);
    CHECK(psx_game_audio_group_voice(0, PICKUP_ADDRESS));
    CHECK(!psx_game_audio_group_voice(0, EFFECT_ADDRESS));
    CHECK(!psx_game_audio_group_voice(22, PICKUP_ADDRESS));
    guest_ram[0x73DD8u + 12u] = 0;
    CHECK(psx_game_audio_group_voice(0, PICKUP_ADDRESS));
    guest_ram[0x73DD8u + 12u] = 1;
    guest_word(0x800716D4u, 0x80080001u);
    CHECK(!psx_game_audio_group_voice(0, PICKUP_ADDRESS));
    guest_word(0x800716D4u, 0x801FFFFCu);
    CHECK(!psx_game_audio_group_voice(0, PICKUP_ADDRESS));
    guest_word(0x800716D4u, 0x80080000u);
    guest_word(0x80012AC4u, 0);
    CHECK(!psx_game_audio_group_voice(0, PICKUP_ADDRESS));
    guest_word(0x80012AC4u, 0xA0323DE6u);
    key_on(1);
    int16_t pickup[2048], ordinary[2048];
    spu_render_block(pickup, 1024);
    prepare();
    voice(0, 33, PICKUP_ADDRESS, 0x0F00, 0x0F00);
    CHECK(!psx_game_audio_group_voice(0, PICKUP_ADDRESS));
    key_on(1);
    spu_render_block(ordinary, 1024);
    CHECK(memcmp(pickup, ordinary, sizeof pickup) == 0);
    CHECK(pickup[2000] != 0);
}

static void play_eight(unsigned sound, int16_t *output) {
    prepare();
    for (unsigned index = 0; index < 8; ++index) voice(index, sound, PICKUP_ADDRESS, 0x1FFF, 0);
    voice(8, 26, EFFECT_ADDRESS, 0, 0x1FFF);
    for (unsigned index = 0; index < 9; ++index) key_on(1u << index);
    spu_render_block(output, 1024);
}

static void overlap_preserves_other_voices_and_state(void) {
    int16_t ordinary[2048], grouped[2048];
    play_eight(33, ordinary);
    const uint32_t snapshot_bytes = spu_snapshot_bytes();
    uint8_t *baseline = malloc(snapshot_bytes);
    uint8_t *normalized = malloc(snapshot_bytes);
    CHECK(baseline && normalized);
    spu_snapshot_write(baseline);
    play_eight(34, grouped);
    CHECK(s_group_voices == 0xFFu);
    CHECK(s_group_gain == spu_group_target(0xFFu));
    CHECK(spu_snapshot_bytes() == snapshot_bytes);
    spu_snapshot_write(normalized);
    CHECK(memcmp(baseline, normalized, snapshot_bytes - SPU_GROUP_WIRE_BYTES) == 0);
    CHECK(ordinary[2000] >= 32760);
    CHECK(grouped[2000] > 0 && grouped[2000] < 14000);
    for (unsigned frame = 0; frame < 1024; ++frame) {
        CHECK(grouped[2 * frame] < 32760);
        CHECK(grouped[2 * frame + 1] == ordinary[2 * frame + 1]);
    }
    int16_t continued[128], restored[128];
    spu_render_block(continued, 64);
    CHECK(spu_snapshot_read(normalized, snapshot_bytes));
    spu_render_block(restored, 64);
    CHECK(s_group_voices == 0xFFu);
    CHECK(memcmp(continued, restored, sizeof continued) == 0);
    CHECK(spu_snapshot_read(normalized, snapshot_bytes - SPU_GROUP_WIRE_BYTES - SPU_REPEAT_WIRE_BYTES - 4u));
    spu_render_block(restored, 64);
    CHECK(memcmp(continued, restored, sizeof continued) == 0);
    CHECK(spu_snapshot_read(normalized, snapshot_bytes - SPU_GROUP_WIRE_BYTES - SPU_REPEAT_WIRE_BYTES));
    spu_render_block(restored, 64);
    CHECK(s_group_voices == 0xFFu);
    CHECK(memcmp(continued, restored, sizeof continued) == 0);
    free(baseline);
    free(normalized);
}

static void gain_changes_smoothly_and_releases_reused_voices(void) {
    prepare();
    voice(0, 34, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
    voice(1, 34, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
    key_on(1);
    int16_t output[4096];
    spu_render_block(output, 1024);
    const int solo_gain = spu_group_target(1);
    CHECK(s_group_gain == solo_gain);
    key_on(2);
    CHECK(s_group_gain == solo_gain);
    spu_render_block(output, 1);
    CHECK(s_group_gain < solo_gain && s_group_gain > solo_gain - 512);
    spu_render_block(output, 2048);
    CHECK(s_group_gain == spu_group_target(3));
    voice(1, 26, EFFECT_ADDRESS, 0, 0x1FFF);
    key_on(2);
    CHECK(s_group_voices == 1);
    const int gain_before = s_group_gain;
    spu_render_block(output, 1);
    CHECK(s_group_gain > gain_before && s_group_gain < gain_before + 64);
    for (unsigned block = 0; block < 6; ++block) spu_render_block(output, 2048);
    CHECK(s_group_gain == solo_gain);

}

static void snapshot_keeps_the_current_ramp_and_keyon_membership(void) {
    prepare();
    voice(0, 34, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
    voice(1, 34, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
    key_on(1);
    int16_t output[2048], continued[256], restored[256];
    spu_render_block(output, 1024);
    key_on(2);
    spu_render_block(output, 11);
    CHECK(s_group_gain > spu_group_target(3) && s_group_gain < spu_group_target(1));
    const uint32_t bytes = spu_snapshot_bytes();
    uint8_t *snapshot = malloc(bytes);
    CHECK(snapshot);
    // The still-playing voice retains its old sample when the next start address and slot ID are prepared.
    voice(0, 26, EFFECT_ADDRESS, 0x1FFF, 0x1FFF);
    CHECK(s_group_voices == 3);
    spu_snapshot_write(snapshot);
    spu_render_block(continued, 128);
    CHECK(spu_snapshot_read(snapshot, bytes));
    spu_render_block(restored, 128);
    CHECK(s_group_voices == 3);
    CHECK(memcmp(continued, restored, sizeof continued) == 0);
    voice(1, 26, EFFECT_ADDRESS, 0, 0x1FFF);
    key_on(2);
    spu_render_block(output, 11);
    CHECK(s_group_voices == 1 && s_group_gain < spu_group_target(1));
    spu_snapshot_write(snapshot);
    spu_render_block(continued, 128);
    CHECK(spu_snapshot_read(snapshot, bytes));
    spu_render_block(restored, 128);
    CHECK(s_group_voices == 1);
    CHECK(memcmp(continued, restored, sizeof continued) == 0);
    CHECK(spu_snapshot_validate(snapshot, bytes));
    uint8_t trailer[SPU_GROUP_WIRE_BYTES];
    memcpy(trailer, snapshot + bytes - sizeof trailer, sizeof trailer);
    snapshot[bytes - 1] = 0xFFu;
    CHECK(!spu_snapshot_validate(snapshot, bytes));
    memcpy(snapshot + bytes - sizeof trailer, trailer, sizeof trailer);
    snapshot[bytes - 5] = 0x80u;
    CHECK(!spu_snapshot_validate(snapshot, bytes));
    memcpy(snapshot + bytes - sizeof trailer, trailer, sizeof trailer);
    snapshot[bytes - SPU_GROUP_WIRE_BYTES] = 99;
    CHECK(!spu_snapshot_validate(snapshot, bytes));
    CHECK(!spu_snapshot_read(snapshot, bytes));
    free(snapshot);
}

static void voice_end_is_independent_of_render_block_size(void) {
    prepare();
    spu_ram[PICKUP_ADDRESS + 17] = 1;
    voice(0, 34, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
    voice(1, 34, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
    key_on(1);
    int16_t initial[40];
    spu_render_block(initial, 20);
    key_on(2);
    const uint32_t bytes = spu_snapshot_bytes();
    uint8_t *snapshot = malloc(bytes);
    CHECK(snapshot);
    spu_snapshot_write(snapshot);
    int16_t whole[192], split[192];
    spu_render_block(whole, 96);
    CHECK(!s_group_voices && s_group_gain == SPU_GROUP_UNITY);
    CHECK(spu_snapshot_read(snapshot, bytes));
    for (unsigned offset = 0; offset < 96; offset += 16) spu_render_block(split + 2u * offset, 16);
    CHECK(memcmp(whole, split, sizeof whole) == 0);
    CHECK(!s_group_voices && s_group_gain == SPU_GROUP_UNITY);
    free(snapshot);
}

static void legacy_group_is_rebuilt_before_guest_changes(void) {
    prepare();
    voice(0, 34, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
    voice(1, 34, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
    key_on(3);
    const uint32_t bytes = spu_snapshot_bytes();
    uint8_t *snapshot = malloc(bytes);
    CHECK(snapshot);
    spu_snapshot_write(snapshot);
    CHECK(spu_snapshot_read(snapshot, bytes - SPU_GROUP_WIRE_BYTES - SPU_REPEAT_WIRE_BYTES));
    CHECK(s_group_rebuild);
    spu_snapshot_finish_restore();
    CHECK(!s_group_rebuild && s_group_voices == 3);
    voice(0, 26, EFFECT_ADDRESS, 0x1FFF, 0x1FFF);
    int16_t output[128];
    spu_render_block(output, 64);
    CHECK(s_group_voices == 3);
    free(snapshot);
}

static void legacy_lengths_keep_private_voices_and_clock_phase(void) {
    for (unsigned private_voice = 0; private_voice <= 1; ++private_voice) {
        prepare();
        const uint16_t registers[8] = {0x1000, 0x1800, 0x1000, 0, 15, 0, 0, 0};
        const uint16_t different[8] = {0x0800, 0x0400, 0x0800, 0, 0x7F0F, 0, 0, 0};
        CHECK(spu_register_sample_bank(1, spu_ram + PICKUP_ADDRESS, 32));
        if (private_voice) {
            CHECK(spu_private_voice_play(0, 1, registers, 2));
            int16_t warmup[86];
            spu_render_block(warmup, 43);
        }
        test_cycles = 137;
        const uint32_t bytes = spu_snapshot_bytes();
        uint8_t *snapshot = malloc(bytes);
        uint8_t *restored = malloc(bytes);
        CHECK(snapshot && restored);
        spu_snapshot_write(snapshot);
        int16_t expected_pcm[256], actual_pcm[256];
        spu_render_block(expected_pcm, 128);
        CHECK((expected_pcm[200] != 0) == (private_voice != 0));
        const uint32_t lengths[] = {bytes, bytes - SPU_GROUP_WIRE_BYTES,
            bytes - SPU_GROUP_WIRE_BYTES - SPU_REPEAT_WIRE_BYTES,
            bytes - SPU_GROUP_WIRE_BYTES - SPU_REPEAT_WIRE_BYTES - 4u};
        for (unsigned format = 0; format < 4; ++format) {
            CHECK(spu_private_voice_play(0, 1, different, 1));
            CHECK(spu_private_voice_play(1, 1, different, 3));
            int16_t changed_pcm[62];
            spu_render_block(changed_pcm, 31);
            CHECK(spu_private_voice_active() == 3u);
            voices[22].repeat_control = SPU_REPEAT_MANUAL;
            voices[23].repeat_control = SPU_REPEAT_FIRST;
            CHECK(spu_snapshot_validate(snapshot, lengths[format]));
            CHECK(spu_snapshot_read(snapshot, lengths[format]));
            spu_snapshot_finish_restore();
            CHECK(voices[22].repeat_control == SPU_REPEAT_NORMAL && voices[23].repeat_control == SPU_REPEAT_NORMAL);
            CHECK(private_enabled == private_voice);
            CHECK(spu_private_voice_active() == private_voice);
            CHECK(test_cycles - s_clock == (format == 3 ? 0u : 137u));
            CHECK(spu_snapshot_bytes() == bytes);
            if (private_voice) {
                spu_snapshot_write(restored);
                CHECK(memcmp(snapshot + SPU_SNAPSHOT_BASE_BYTES, restored + SPU_SNAPSHOT_BASE_BYTES,
                             SPU_PRIVATE_WIRE_BYTES) == 0);
            } else {
                CHECK(private_regs[0][0] == 0 && private_regs[1][0] == 0);
                CHECK(private_modes[0] == 0 && private_modes[1] == 0);
            }
            spu_render_block(actual_pcm, 128);
            CHECK(memcmp(expected_pcm, actual_pcm, sizeof expected_pcm) == 0);
        }
        free(snapshot);
        free(restored);
    }
}

static void grouped_volume_reaches_reverb_and_shadow_without_changing_capture(void) {
    int32_t ungrouped_send[2];
    uint8_t capture[0x800];
    int16_t pcm[2048];
    for (unsigned grouped = 0; grouped <= 1; ++grouped) {
        prepare();
        shadow_enabled = true;
        voice(1, grouped ? 34u : 33u, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
        voice(3, grouped ? 34u : 33u, PICKUP_ADDRESS, 0x1FFF, 0x1FFF);
        spu_write(0x1F801D98u, 0xAu);
        key_on(0xAu);
        spu_render_block(pcm, 1023);
        if (!grouped) {
            ungrouped_send[0] = rev_in_hold_l;
            ungrouped_send[1] = rev_in_hold_r;
            memcpy(capture, spu_ram + 0x800, sizeof capture);
            CHECK(s_shadow_tap[1022].voice[1].vol_l == 0x1FFF);
        } else {
            CHECK(rev_in_hold_l > 0 && rev_in_hold_l < ungrouped_send[0]);
            CHECK(rev_in_hold_r > 0 && rev_in_hold_r < ungrouped_send[1]);
            CHECK(s_shadow_tap[1022].voice[1].vol_l == (0x1FFF * (spu_group_target(0xAu) * 15 / 32)) >> 15);
            CHECK(memcmp(capture, spu_ram + 0x800, sizeof capture) == 0);
        }
    }
}

static void manual_repeat_survives_silent_decode_at_mission_change(void) {
    enum { music_voice = 22, old_loop = EFFECT_ADDRESS + 0x40, voice_bit = 1u << music_voice,
           repeat_register = 0x1F801C0Eu + 16u * music_voice };
    int16_t pcm[256];
    prepare();
    voice(music_voice, 26, EFFECT_ADDRESS, 0x2000, 0x2000);
    spu_ram[EFFECT_ADDRESS + 1] = 1;
    memset(spu_ram + old_loop, 0, 48);
    spu_ram[old_loop + 17] = 4;
    spu_ram[old_loop + 33] = 3;
    spu_regs[music_voice * 8u + 7u] = old_loop >> 3;
    key_on(voice_bit);
    spu_render_block(pcm, 32);
    CHECK(!voices[music_voice].active && voices[music_voice].cur_addr == old_loop + 16u);
    spu_write(repeat_register, PICKUP_ADDRESS >> 3);
    CHECK(voices[music_voice].repeat_control == SPU_REPEAT_MANUAL);

    const uint32_t bytes = spu_snapshot_bytes();
    uint8_t *state = malloc(bytes);
    CHECK(state);
    spu_snapshot_write(state);
    spu_render_block(pcm, 28);
    CHECK(voices[music_voice].repeat_addr == PICKUP_ADDRESS);
    CHECK(spu_regs[music_voice * 8u + 7u] == PICKUP_ADDRESS >> 3);
    voices[music_voice].repeat_control = SPU_REPEAT_NORMAL;
    CHECK(spu_snapshot_read(state, bytes));
    CHECK(voices[music_voice].repeat_control == SPU_REPEAT_MANUAL);
    spu_render_block(pcm, 28);
    CHECK(voices[music_voice].repeat_addr == PICKUP_ADDRESS);

    /* Music's circular buffer has repeat/end markers, but no required loop-start header. */
    spu_ram[PICKUP_ADDRESS + 1] = 2;
    spu_write(0x1F801C06u + 16u * music_voice, PICKUP_ADDRESS >> 3);
    key_on(voice_bit);
    CHECK(voices[music_voice].repeat_control == SPU_REPEAT_FIRST);
    spu_render_block(pcm, 128);
    CHECK(voices[music_voice].active && voices[music_voice].repeat_addr == PICKUP_ADDRESS);
    CHECK(voices[music_voice].cur_addr >= PICKUP_ADDRESS && voices[music_voice].cur_addr <= PICKUP_ADDRESS + 32u);
    int music_nonzero = 0;
    for (unsigned index = 2u * 60u; index < 256; ++index) music_nonzero |= pcm[index] != 0;
    CHECK(music_nonzero);

    const uint32_t mask_at = bytes - SPU_GROUP_WIRE_BYTES - SPU_REPEAT_WIRE_BYTES;
    state[mask_at + 3] = 0x80;
    CHECK(!spu_snapshot_validate(state, bytes) && !spu_snapshot_read(state, bytes));
    state[mask_at + 3] = 0;
    state[mask_at + 7] = 1;
    CHECK(!spu_snapshot_validate(state, bytes) && !spu_snapshot_read(state, bytes));
    state[mask_at + 7] = 0;
    memcpy(state + mask_at + 4u, state + mask_at, 4u);
    CHECK(!spu_snapshot_validate(state, bytes) && !spu_snapshot_read(state, bytes));
    memset(state + mask_at + 4u, 0, 4u);
    memmove(state + mask_at, state + mask_at + SPU_REPEAT_WIRE_BYTES, SPU_GROUP_WIRE_BYTES);
    CHECK(spu_snapshot_validate(state, bytes - SPU_REPEAT_WIRE_BYTES));
    voices[music_voice].repeat_control = SPU_REPEAT_MANUAL;
    voices[23].repeat_control = SPU_REPEAT_FIRST;
    CHECK(spu_snapshot_read(state, bytes - SPU_REPEAT_WIRE_BYTES) &&
          voices[music_voice].repeat_control == SPU_REPEAT_NORMAL && voices[23].repeat_control == SPU_REPEAT_NORMAL);
    free(state);
}

static void first_block_can_still_set_repeat(void) {
    enum { music_voice = 22, voice_bit = 1u << music_voice,
           repeat_register = 0x1F801C0Eu + 16u * music_voice };
    int16_t pcm[64];
    prepare();
    voice(music_voice, 26, EFFECT_ADDRESS, 0x2000, 0x2000);
    spu_ram[EFFECT_ADDRESS + 17] = 4;
    key_on(voice_bit);
    /* START can change immediately after KEYON without changing the pending fetch. */
    spu_write(0x1F801C06u + 16u * music_voice, PICKUP_ADDRESS >> 3);
    spu_write(repeat_register, PICKUP_ADDRESS >> 3);
    CHECK(voices[music_voice].repeat_control == SPU_REPEAT_FIRST);
    const uint32_t bytes = spu_snapshot_bytes();
    uint8_t *state = malloc(bytes);
    CHECK(state);
    spu_snapshot_write(state);
    voices[music_voice].repeat_control = SPU_REPEAT_NORMAL;
    CHECK(spu_snapshot_read(state, bytes) && voices[music_voice].repeat_control == SPU_REPEAT_FIRST);
    free(state);
    spu_render_block(pcm, 1);
    CHECK(voices[music_voice].repeat_addr == EFFECT_ADDRESS && voices[music_voice].repeat_control == SPU_REPEAT_NORMAL);
    spu_write(repeat_register, PICKUP_ADDRESS >> 3);
    CHECK(voices[music_voice].repeat_control == SPU_REPEAT_MANUAL);
    spu_render_block(pcm, 28);
    CHECK(voices[music_voice].repeat_addr == PICKUP_ADDRESS);
}

static void slow_attack_and_a_new_start_do_not_reopen_the_first_block(void) {
    enum { music_voice = 22, voice_bit = 1u << music_voice,
           repeat_register = 0x1F801C0Eu + 16u * music_voice };
    int16_t pcm[64];
    prepare();
    voice(music_voice, 26, EFFECT_ADDRESS, 0x2000, 0x2000);
    spu_regs[music_voice * 8u + 4u] = 0x7F0Fu;
    spu_ram[EFFECT_ADDRESS + 17] = 4;
    key_on(voice_bit);
    spu_render_block(pcm, 28);
    CHECK(voices[music_voice].adsr_phase == ADSR_ATTACK && !voices[music_voice].env_level &&
          voices[music_voice].sample_idx >= SPU_BLOCK_SAMPLES && voices[music_voice].repeat_control == SPU_REPEAT_NORMAL);
    spu_write(0x1F801C06u + 16u * music_voice, voices[music_voice].cur_addr >> 3);
    spu_write(repeat_register, PICKUP_ADDRESS >> 3);
    CHECK(voices[music_voice].repeat_control == SPU_REPEAT_MANUAL);
    spu_render_block(pcm, 1);
    CHECK(voices[music_voice].repeat_addr == PICKUP_ADDRESS);
}

static void play_reverb(int16_t *output) {
    prepare();
    looping_sample(EFFECT_ADDRESS, 0x71);
    voice(1, 26, EFFECT_ADDRESS, 0x2000, 0x1000);
    spu_write(0x1F801DAAu, 0x8080u);
    spu_write(0x1F801D98u, 2u);
    spu_write(SPU_R_MBASE, 0x8000u);
    spu_write(SPU_R_MLSAME, 0x80u);
    spu_write(SPU_R_VLIN, 0x4000u);
    spu_write(SPU_R_VIIR, 0x4000u);
    key_on(2);
    spu_render_block(output, 1024);
}

static void enhanced_capture_and_reverb_are_native(void) {
    int16_t original[2048], enhanced[2048];
    static uint8_t ram[SPU_RAM_SIZE];
    play_reverb(original);
    memcpy(ram, spu_ram, sizeof ram);
    int captured = 0, wet = 0;
    for (int index = 0x800; index < 0xC00; ++index) captured |= ram[index];
    for (int index = 0x40000; index < SPU_RAM_SIZE; ++index) wet |= ram[index];
    CHECK(captured && wet);
    enhanced_audio = 1;
    play_reverb(enhanced);
    CHECK(memcmp(enhanced, original, sizeof original) != 0);
    CHECK(memcmp(ram, spu_ram, sizeof ram) == 0);
    shadow_enabled = true;
    spu_render_block(enhanced, 1);
    CHECK(s_enhance_mix == 0);
    enhanced_audio = 0;
}

static void enhanced_sound_preserves_guest_audio(void) {
    int16_t original[2048], enhanced[2048];
    play_eight(33, original);
    const uint32_t size = spu_snapshot_bytes();
    uint8_t *baseline = malloc(size), *current = malloc(size);
    CHECK(baseline && current);
    spu_snapshot_write(baseline);
    enhanced_audio = 1;
    play_eight(33, enhanced);
    spu_snapshot_write(current);
    CHECK(memcmp(baseline, current, size) == 0);
    CHECK(original[2000] >= 32760 && enhanced[2000] > 28000 && enhanced[2000] <= 31000);
    CHECK(enhanced[2001] > 0 && abs(enhanced[2001] - original[2001]) < 64);
    enhanced_audio = 0;
    spu_render_block(enhanced, 1024);
    CHECK(s_enhance_mix == 0 && enhanced[2000] == original[2000]);
    free(baseline);
    free(current);

    prepare();
    spu_write(0x1F801DAAu, 0x8001u);
    spu_write(0x1F801DB0u, 0x7FFFu);
    int16_t loud_cd[2] = {32767, 0};
    spu_cd_audio_push(loud_cd, 1);
    s_enhance_mix = 1;
    spu_render_block(enhanced, 1);
    CHECK(s_enhance_mix == 0 && enhanced[0] > 32000);

    spu_write(0x1F801DAAu, 0);
    s_enhance_mix = SPU_AUDIO_RAMP;
    spu_render_block(enhanced, 1024);
    CHECK(s_enhance_mix == 0);
    spu_write(0x1F801DAAu, 0x8001u);
    spu_cd_audio_push(loud_cd, 1);
    spu_render_block(original, 1);
    CHECK(original[0] > 32000);

    SpuVoice boundary = {0};
    boundary.env_level = 32767;
    boundary.previous_samples[0] = 100;
    boundary.previous_samples[1] = 200;
    boundary.previous_samples[2] = 300;
    boundary.samples[0] = 400;
    boundary.phase = 2048;
    CHECK(spu_dry_detail(&boundary, 250) == 0.0f);
}

int main(void) {
    enhanced_capture_and_reverb_are_native();
    enhanced_sound_preserves_guest_audio();
    classification_and_single_pickup();
    overlap_preserves_other_voices_and_state();
    gain_changes_smoothly_and_releases_reused_voices();
    snapshot_keeps_the_current_ramp_and_keyon_membership();
    voice_end_is_independent_of_render_block_size();
    legacy_group_is_rebuilt_before_guest_changes();
    legacy_lengths_keep_private_voices_and_clock_phase();
    grouped_volume_reaches_reverb_and_shadow_without_changing_capture();
    manual_repeat_survives_silent_decode_at_mission_change();
    first_block_can_still_set_repeat();
    slow_attack_and_a_new_start_do_not_reopen_the_first_block();
    puts("Drain pickup mixing: PASS");
    return 0;
}
