#ifndef PSX_GAME_HOST_H
#define PSX_GAME_HOST_H

/* What the host asks of the game project it is built into. A project that defines PSX_HAS_GAME_HOST supplies every one. */

#include <stddef.h>
#include <stdint.h>

typedef struct CPUState CPUState;
typedef struct GteCameraPose GteCameraPose;

#ifdef __cplusplus
#include <filesystem>
#include <string>

namespace PSXRecompV4 { struct UserSettings; }
/* Called first in main: the folder of the player's files for the program in `program`, made and ready. Empty, with
 * `problem` saying why, stops the start. */
std::filesystem::path psx_game_user_folder(const std::filesystem::path &program, std::string &problem);
/* Called as the user's settings are read, before anything uses them: the game's defaults for what the file does not name. */
void psx_game_settings_defaults(PSXRecompV4::UserSettings &settings);
/* Called when the user's settings are read, before the drive first reads the disc. True asks for a boot without the BIOS animation. */
bool psx_game_settings_loaded(const PSXRecompV4::UserSettings &settings);
extern "C" {
#endif

uint32_t psx_game_state_codegen_hash(uint32_t hash);
uint32_t psx_game_state_execution_cookie(const char *execution_id, uint32_t cookie);
uint32_t psx_game_snapshot_compatible_execution_cookie(const char *execution_id);
const uint8_t *psx_level_cache_ram(void);

/* Called when the disc's serial is known, `length` characters of it. 0 stops the start. */
int psx_game_configure(const char *game_id, size_t length);
/* Called after a session's packages are activated, `netplay` nonzero for a netplay session: why it cannot start, or NULL. */
const char *psx_game_session_problem(int netplay);
/* Nonzero asks for a boot without the BIOS animation whatever the settings say. */
int psx_game_fast_boot_forced(void);
uint64_t psx_game_crosshair_snapshot(void);
uint64_t psx_game_crosshair_present_snapshot(int display_y);
uint64_t psx_game_crosshair_scale_snapshot(uint64_t snapshot, int picture_width, int picture_height, int drawable_height);
void psx_game_crosshair_use_snapshot(uint64_t snapshot, int active);
/* On the drawing thread, consume the last crosshair and optionally its GL scissor (x, y, width, height).
 * A zero width means that the entire layer must be composited. */
uint64_t psx_game_take_drawn_crosshair(int *scissor);
/* The game builds one set of ImGui lists after the previous user retires. Only the GL owner submits it. */
int psx_game_prepare_pause_layer(int width, int height);
void psx_game_draw_pause_layer(int width, int height);
/* Carry the menu's hit layout with the composited layer until a successful swap. */
uint64_t psx_game_take_drawn_layout(void);
void psx_game_layout_presented(uint64_t layout, int width, int height, int hidden);
/* Optional visual query over precise opaque world triangles, with no gameplay writes. */
extern int psx_game_impact_active;
void psx_game_impact_begin_list(void);
void psx_game_impact_end_list(void);
void psx_game_impact_begin_band(int top);
void psx_game_impact_triangle(uint32_t sequence, uint64_t a, uint64_t b, uint64_t c, int top, int bottom, double yaw);
enum { PSX_ROOFTOPS_SKY = -4 };
enum { PSX_FACTORY_SMOKE_CYCLE = 1024 };
int psx_game_enhanced_skyboxes(void);
int psx_game_camera_projection_mode(void);
int psx_game_draw_heading(int top);
int psx_game_jupiter_deck_view(int top, int32_t camera[4], int *yaw, uint32_t *tick);
int psx_game_draw_camera_pose(int top, GteCameraPose *pose);
int psx_game_teleport_warp_active(void);
int psx_game_night_sky_view(int top, int32_t camera[4], int *balcony);
int psx_game_chemical_sky_view(int top, int32_t camera[4], int64_t *smoke_tick);
int psx_game_rooftops_sky_view(int top, int32_t camera[4]);
int psx_game_sky_atmosphere_view(int top, int *yaw, uint32_t *tick, int *clut_x, int *clut_y);
enum { PSX_SKY_ATLAS_INDEXED, PSX_SKY_ATLAS_RGBA_UPPER, PSX_SKY_ATLAS_JUPITER_TOWERS };
const uint8_t *psx_game_sky_overlay(int width, int rows, int band, const uint8_t *indices, size_t *bytes, int *kind);
typedef struct PsxNightVertex {
    float position[3], uv[2];
    uint16_t clut, page;
} PsxNightVertex;
const PsxNightVertex *psx_game_night_geometry(int area, int *vertices);
/* Called when save states have their folder, before any can be asked for. */
int psx_game_states_configured(void);
/* Called after a save state is restored. */
void psx_game_state_loaded(void);
/* Called before a save state is written. */
void psx_game_state_saving(void);
/* Called after a save state is written, nonzero when it was. */
void psx_game_state_saved(int written);
/* Zero refuses a save state load, as a hardcore achievements session does. Asked at the request and before the restore. */
int psx_game_state_load_allowed(void);
/* Nonzero holds a requested save state back to a later block leader, as while the game's memory holds values for one frame. */
int psx_game_state_save_deferred(void);
/* A key went down or up. `plain` is set for a press without Ctrl, Alt or the system key and for every release. Nonzero when the game took a press. */
int psx_game_key(int scancode, uint32_t keycode, int down, int plain);
/* A vertical mouse-wheel delta, after the host UI had first refusal. Nonzero when taken. */
void psx_game_mouse_wheel_modifiers(int modifiers);
int psx_game_mouse_wheel(float amount);
void psx_game_mouse_wheel_cancel(void);
/* The scancode of the key that fast-forwards while held, or -1 while it must not, as when the game types with it. */
int psx_game_fast_forward_key(void);
/* The keyboard's state as a pad may read it: `count` keys, nonzero for down, copied from `keys` to `kept` with the keys
 * the game is typing with shown as up. Called at every reading, which can be several a frame. */
void psx_game_keys_for_pad(const uint8_t *keys, uint8_t *kept, int count);
/* Called around the sampling of the pad, outside netplay. */
void psx_game_before_input(void);
void psx_game_after_input(void);
/* Nonzero when the game requests a black picture during a transition. */
int psx_game_blank_display(void);
/* Nonzero when recent gameplay frames already arrive once per VBlank. */
int psx_game_native_frame_cadence(void);
int psx_game_menu_active(void);
int psx_game_enhanced_audio(void);
/* The SPU's stereo output at `rate`, on the main thread, before any fade, gain or resampling: to change in place. */
void psx_game_audio_output(int16_t *stereo, int frames, int rate);
/* Hardware voice belongs to the title's shared-volume sound group, queried at KEYON and after loading a state. */
int psx_game_audio_group_voice(unsigned voice, uint32_t sample_address);
/* Nonzero when a 24-bit frame, a movie's, is to be cleaned of its blocks and scaled smoothly. Asked at every present. */
int psx_game_smooth_movies(void);
/* Nonzero when a movie's active scanout should cover the visible window. */
int psx_game_movie_fill(void);
typedef struct PsxHdIntroFrame {
    const uint32_t *pixels;
    int width, height;
} PsxHdIntroFrame;
/* Optional external still, already shaded by the game's current transition. Borrowed until the next game frame. */
int psx_game_hd_intro_frame(PsxHdIntroFrame *frame);
typedef struct PsxHdMovieFrame {
    PsxHdIntroFrame frame;
    int picture_y, picture_height;
} PsxHdMovieFrame;
/* The decoded frame at the guest's current movie position, inside a 4:3 canvas. */
int psx_game_hd_movie_frame(PsxHdMovieFrame *frame);
/* Nonzero when the four-cornered polygon whose command sits at `command_address` is the game's second copy of the one
 * before it, grown outwards. Then each corner's source address and source word are those of the first copy's corner. */
int psx_game_grown_quad_sources(uint32_t command_address, const uint32_t *packet, uint32_t source_address[4],
                                uint32_t source_word[4]);
/* Packet fade metadata as defined by gpu_current_packet_fade, validated against the command signature. */
int psx_game_packet_fade(uint32_t resolved_packet, const uint32_t *words, int count);
/* Supplied by the generated code, from [[recompiler.instruction_hook]]: the game's calls for an instruction that ran from RAM. */
void psx_game_instruction_ran(CPUState *cpu, uint32_t address, uint32_t instruction);

#ifdef __cplusplus
}
#endif

#endif
