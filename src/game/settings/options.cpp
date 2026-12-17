#include "game/settings/options.h"

#include "game/frame/present_rate.h"
#include "game/settings/resolution.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <string_view>
#include <type_traits>

namespace disruptor::settings {
namespace {
using Saved = bool (*)(const Settings&);
using Get = int (*)(const Settings&);
using Set = void (*)(Settings&, int);

template <auto Has> bool saved(const Settings& settings) { return settings.*Has; }
template <auto Value> int read(const Settings& settings) { return static_cast<int>(settings.*Value); }
template <auto Has, auto Value> void write(Settings& settings, int value) {
    settings.*Has = true;
    settings.*Value = static_cast<std::remove_reference_t<decltype(settings.*Value)>>(value);
}

constexpr int aspect_widths[] = {4, 16, 21, 32};
constexpr int aspect_heights[] = {3, 9, 9, 9};
constexpr int widest_aspect = 3, window_aspect = 4;

bool aspect_saved(const Settings& settings) { return settings.has_aspect_ratio || settings.has_adaptive_view; }

int aspect(const Settings& settings) {
    if (settings.has_adaptive_view && settings.adaptive_view) return window_aspect;
    for (int index = 0; index <= widest_aspect; ++index)
        if (settings.aspect_num * aspect_heights[index] == settings.aspect_den * aspect_widths[index]) return index;
    return -1;
}

void set_aspect(Settings& settings, int index) {
    const int fixed = index == window_aspect ? widest_aspect : index;
    settings.has_aspect_ratio = settings.has_adaptive_view = true;
    settings.adaptive_view = index == window_aspect;
    settings.aspect_num = aspect_widths[fixed];
    settings.aspect_den = aspect_heights[fixed];
}

int scale(const Settings& settings) { return settings.supersampling - 1; }
void set_scale(Settings& settings, int index) { settings.has_supersampling = true; settings.supersampling = index + 1; }
// One list over two saved keys: the samples a pixel, then the same counts with every sample shaded.
constexpr int sample_levels = 3;
bool antialiasing_saved(const Settings& settings) { return settings.has_multisampling || settings.has_sample_shading; }
int antialiasing(const Settings& settings) {
    const auto found = std::ranges::find(PSXRecompV4::kDisruptorSampleCounts, settings.multisampling);
    const int samples = found == std::end(PSXRecompV4::kDisruptorSampleCounts) ? 0
        : static_cast<int>(found - std::begin(PSXRecompV4::kDisruptorSampleCounts));
    return samples > 0 && settings.sample_shading ? samples + sample_levels : samples;
}
void set_antialiasing(Settings& settings, int index) {
    index = std::clamp(index, 0, 2 * sample_levels);
    settings.has_multisampling = settings.has_sample_shading = true;
    settings.sample_shading = index > sample_levels;
    settings.multisampling = PSXRecompV4::kDisruptorSampleCounts[settings.sample_shading ? index - sample_levels : index];
}
constexpr int fov_minimum_degrees = 81, fov_maximum_degrees = 103;
constexpr double half_angle_radians_per_degree = std::numbers::pi / 360.0;

int fov_degrees(const Settings& settings) { return field_of_view_degrees(settings.field_of_view); }

void set_fov_degrees(Settings& settings, int degrees) {
    const int angle = std::clamp(degrees, fov_minimum_degrees, fov_maximum_degrees);
    const int percent = static_cast<int>(std::lround(
        PSXRecompV4::kDisruptorFovOriginal * std::tan(angle * half_angle_radians_per_degree)));
    settings.has_field_of_view = true;
    settings.field_of_view = std::clamp(percent, PSXRecompV4::kDisruptorFovMinimum, PSXRecompV4::kDisruptorFovMaximum);
}

int draw_distance(const Settings& settings) {
    const auto found = std::ranges::find(PSXRecompV4::kDisruptorDrawDistances, settings.draw_distance);
    return found == std::end(PSXRecompV4::kDisruptorDrawDistances) ? -1
        : static_cast<int>(found - std::begin(PSXRecompV4::kDisruptorDrawDistances));
}
void set_draw_distance(Settings& settings, int index) {
    settings.has_draw_distance = true;
    settings.draw_distance = PSXRecompV4::kDisruptorDrawDistances[std::clamp(
        index, 0, static_cast<int>(std::size(PSXRecompV4::kDisruptorDrawDistances)) - 1)];
}
int vsync(const Settings& settings) { return std::clamp(settings.vsync + 1, 0, 2); }
void set_vsync(Settings& settings, int index) { settings.has_vsync = true; settings.vsync = index - 1; }
int resolution(const Settings& settings) { return disruptor::resolution::index_of(settings.resolution); }
void set_resolution(Settings& settings, int index) {
    settings.has_resolution = true;
    settings.resolution = std::string(disruptor::resolution::at(index));
}
// settings.toml keeps the dead zone in the stick's raw units, 0 to 32767: shown as a share of the stick's travel.
constexpr int runtime_deadzone = 12000;
int percent_of(int raw) { return static_cast<int>(std::lround(raw * 100.0 / 32767.0)); }
int deadzone_percent(const Settings& settings) {
    return percent_of(settings.has_p_deadzone[0] ? settings.p_deadzone[0] : settings.has_deadzone ? settings.deadzone : runtime_deadzone);
}
void set_deadzone_percent(Settings& settings, int percent) {
    settings.has_deadzone = true;
    // The runtime's own 12000 is no whole share: its share, the reset value, writes it back exactly.
    settings.deadzone = percent == percent_of(runtime_deadzone) ? runtime_deadzone
                                                                : static_cast<int>(std::lround(percent * 32767.0 / 100.0));
    for (int player = 0; player < Settings::kMaxControllerPlayers; ++player) {  /* the framework reads each player's own first */
        settings.p_deadzone[player] = settings.deadzone;
        settings.has_p_deadzone[player] = true;
    }
}
int scheme(const Settings& settings) { return settings.modern_controls ? 1 : 0; }
void set_scheme(Settings& settings, int index) {
    settings.has_modern_controls = true;
    settings.modern_controls = index == 1;
}

template <auto Value> int thousandths(const Settings& settings) {
    return static_cast<int>(std::lround(settings.*Value * 1000.0));
}
template <auto Has, auto Value> void set_thousandths(Settings& settings, int value) {
    settings.*Has = true;
    settings.*Value = value / 1000.0;
}

constexpr const char* renderers[] = {"Software", "OpenGL", "Vulkan"};
#ifdef PSX_HAVE_VULKAN
constexpr int renderers_offered = 3;
#else
constexpr int renderers_offered = 2;
#endif
constexpr const char* display_modes[] = {"Windowed", "Borderless fullscreen", "Exclusive fullscreen"};
constexpr const char* aspects[] = {"4:3", "16:9", "21:9", "32:9", "Match window (up to 32:9)"};
constexpr const char* scales[] = {"1x (native)", "2x", "3x", "4x", "5x", "6x", "7x", "8x"};
constexpr const char* vsyncs[] = {"Adaptive", "Immediate (Off)", "Synchronised (On)"};
constexpr const char* schemes[] = {"Classic", "Modern"};
constexpr const char* antialiasing_levels[] = {"Off", "2x MSAA", "4x MSAA", "8x MSAA", "2x SSAA", "4x SSAA", "8x SSAA"};
constexpr const char* texture_filters[] = {"Nearest (original)", "Bilinear", "Trilinear", "Anisotropic 2x",
                                           "Anisotropic 4x", "Anisotropic 8x", "Anisotropic 16x", "xBR"};
constexpr const char* cursor_modes[] = {"Automatic", "Always hidden"};
constexpr const char* skyboxes[] = {"Original", "Enhanced"};
constexpr const char* camera_projections[] = {"Legacy", "Perspective", "Panini"};
constexpr const char* draw_distances[] = {"Original", "1.25x", "1.5x", "2x"};
constexpr int distances_offered = 2;  /* Original and 1.25x for now */
constexpr const char* bass_cuts[] = {"Original", "Reduced", "TV speaker"};
constexpr const char* movie_filters[] = {"Original", "Smooth"};
constexpr const char* popup_times[] = {"3 seconds", "5 seconds", "8 seconds", "12 seconds", "15 seconds", "30 seconds"};
constexpr const char* popup_corners[] = {"Top right", "Top left", "Bottom right", "Bottom left"};

constexpr const char* geometry_key = "disruptor.geometry_correction";
constexpr const char* frames_key = "video.frame_interpolation";
constexpr const char* rate_key = "video.frame_interpolation_fps";
constexpr const char* occlusion_key = "disruptor.ambient_occlusion";
constexpr const char* aim_key = "disruptor.mouse_aim";
constexpr const char* vertical_key = "disruptor.vertical_look";
constexpr const char* separate_key = "disruptor.separate_vertical_speed";
constexpr const char* smooth_fade_key = "disruptor.smooth_fade";
constexpr const char* number_keys_key = "disruptor.number_keys";
constexpr const char* probes_key = "disruptor.probe_lighting";
constexpr const char* shadows_key = "disruptor.dynamic_shadows";
constexpr const char* shots_key = "disruptor.shot_lights";
constexpr const char* sun_key = "disruptor.sun_lighting";
constexpr const char* air_key = "disruptor.air_light";
constexpr const char* needs_probes[] = {probes_key};
constexpr const char* needs_shadows[] = {shadows_key};
constexpr const char* needs_shots[] = {shots_key};
constexpr const char* needs_sun[] = {sun_key};
constexpr const char* needs_air[] = {air_key};
constexpr const char* needs_geometry_shots[] = {geometry_key, shots_key};
constexpr const char* needs_geometry_shadows[] = {geometry_key, shadows_key};
constexpr const char* needs_geometry[] = {geometry_key};
constexpr const char* needs_frames[] = {frames_key};
constexpr const char* needs_occlusion[] = {occlusion_key};
constexpr const char* needs_aim_and_geometry[] = {aim_key, geometry_key};
constexpr const char* needs_aim[] = {aim_key};
constexpr const char* needs_vertical[] = {vertical_key};
constexpr const char* crosshair_key = "disruptor.crosshair";
constexpr const char* needs_crosshair[] = {vertical_key, crosshair_key};
constexpr const char* impact_key = "disruptor.impact_indicator";
constexpr const char* needs_impact[] = {vertical_key, crosshair_key, impact_key};
constexpr const char* crosshair_shapes[] = {"Dot", "Plus", "Ring"};
constexpr const char* crosshair_colours[] = {"White", "Green", "Red", "Yellow", "Cyan"};
constexpr const char* needs_separate[] = {separate_key};
constexpr const char* sway_modes[] = {"Original", "Light", "Off"};
constexpr const char* needs_number_keys[] = {number_keys_key};
constexpr const char* popups_key = "disruptor.achievements_popups";
constexpr const char* needs_popups[] = {popups_key};
// Classic is the list's first, the one a needing row reads as off.
constexpr const char* stick_layouts[] = {"Classic", "Dual analog", "Southpaw"};
constexpr const char* layout_key = "disruptor.stick_layout";
constexpr const char* needs_layout[] = {layout_key};
constexpr const char* needs_layout_and_vertical[] = {layout_key, vertical_key};
constexpr int default_sensitivity = 80;

// The saved values are ordered Off, Light, Normal.
int sway_choice(const Settings& settings) { return PSXRecompV4::kDisruptorSwayNormal - settings.camera_sway; }
void set_sway_choice(Settings& settings, int choice) {
    write<&Settings::has_camera_sway, &Settings::camera_sway>(settings, PSXRecompV4::kDisruptorSwayNormal - choice);
}

// A file from before the switch keeps the vertical speed it set where that differs from the horizontal one.
bool vertical_differs(const Settings& settings) {
    const long horizontal =
        settings.has_horizontal_sensitivity ? std::lround(settings.horizontal_sensitivity * 1000.0) : default_sensitivity;
    return settings.has_vertical_sensitivity && std::lround(settings.vertical_sensitivity * 1000.0) != horizontal;
}
bool separate_saved(const Settings& settings) { return settings.has_separate_vertical_speed || vertical_differs(settings); }
int separate(const Settings& settings) {
    return settings.has_separate_vertical_speed ? settings.separate_vertical_speed : vertical_differs(settings);
}
// Writing a speed first writes down the switch such a file implies, so that a later speed cannot turn it over.
template <auto Has, auto Value> void set_speed(Settings& settings, int value) {
    if (!settings.has_separate_vertical_speed) {
        settings.separate_vertical_speed = vertical_differs(settings);
        settings.has_separate_vertical_speed = true;
    }
    set_thousandths<Has, Value>(settings, value);
}

template <auto Has, auto Value>
constexpr Option toggle(const char* key, const char* label, int initial, const char* hint,
                        std::span<const char* const> needs = {}) {
    return {key, Kind::toggle, label, saved<Has>, read<Value>, write<Has, Value>, initial, 0, 1, {}, needs,
            Unit::none, hint};
}

constexpr Option toggle(const char* key, const char* label, int initial, const char* hint, Saved saved, Get get, Set set,
                        std::span<const char* const> needs = {}) {
    return {key, Kind::toggle, label, saved, get, set, initial, 0, 1, {}, needs, Unit::none, hint};
}

constexpr Option choice(const char* key, const char* label, int initial, const char* hint,
                        std::span<const char* const> choices, Saved saved, Get get, Set set,
                        std::span<const char* const> needs = {}, int offered = 0, const char* notice = nullptr) {
    return {key, Kind::choice, label, saved, get, set, initial, 0,
            (offered > 0 ? offered : static_cast<int>(choices.size())) - 1, choices, needs, Unit::none, hint, notice};
}

constexpr Option slider(const char* key, const char* label, int initial, const char* hint,
                        int lowest, int highest, Unit unit, Saved saved, Get get, Set set,
                        std::span<const char* const> needs = {}) {
    return {key, Kind::slider, label, saved, get, set, initial, lowest, highest, {}, needs, unit, hint};
}

constexpr Option option_list[] = {
    choice("video.renderer", "Renderer", 1, "Applies on next launch",
           renderers, saved<&Settings::has_renderer>, read<&Settings::renderer>,
           write<&Settings::has_renderer, &Settings::renderer>, {}, renderers_offered,
           renderers_offered == 3 ? nullptr : "Vulkan is unavailable in this version"),
    choice("video.fullscreen", "Display Mode", 0,
           "Windowed: a resizable game window\n"
           "Borderless fullscreen: fills the desktop without borders\n"
           "Exclusive fullscreen: uses a dedicated display mode\n"
           "Shortcut: Alt+Enter toggles fullscreen", display_modes,
           saved<&Settings::has_fullscreen>, read<&Settings::fullscreen>,
           write<&Settings::has_fullscreen, &Settings::fullscreen>),
    choice("video.aspect_ratio", "Aspect Ratio", 0,
           "4:3: the original picture\nWidescreen: more of the world at the sides", aspects,
           aspect_saved, aspect, set_aspect),
    choice("video.supersampling", "Resolution Scale", 3,
           "Sharpness: higher scales sharpen the picture\nCost: double the scale, four times the pixels\nRecommended: Start at 4x. Try 8x if frame rate stays steady", scales,
           saved<&Settings::has_supersampling>, scale, set_scale),
    toggle<&Settings::has_dynamic_resolution, &Settings::dynamic_resolution>(
        "disruptor.dynamic_resolution", "Dynamic Resolution", 0,
        "Under load: lowers rendering resolution\nRecovery: returns to the selected scale\n"
        "Recommended: Only for integrated or low-end GPUs"),
    choice("disruptor.resolution", "Resolution", 0,
           "Windowed: selects the window size\nExclusive fullscreen: selects a supported display mode\n"
           "Borderless fullscreen: uses the desktop resolution",
           disruptor::resolution::kChoices, saved<&Settings::has_resolution>, resolution, set_resolution),
    toggle<&Settings::has_render_thread, &Settings::render_thread>(
        "disruptor.render_thread", "Render Thread", 1,
        "Can make the game smoother on slower processors and integrated graphics\n"
        "Sends the drawing to the graphics card from a thread of its own"),
    choice("video.vsync", "VSync", 2,
           "Synchronised: waits for the display, prevents tearing\n"
           "Immediate: does not wait\n"
           "Adaptive: syncs while the game keeps up",
           vsyncs, saved<&Settings::has_vsync>, vsync, set_vsync),
    slider("disruptor.hud_scale", "HUD Scale", 50,
           "Health and ammo: shrink toward the screen edges\nWeapon: keeps its size\n"
           "Small HUD text: bolder, with a dark outline\nAvailability: widescreen only\nRecommended: 50%", 50, 100, Unit::percent,
           saved<&Settings::has_hud_scale>, read<&Settings::hud_scale>,
           write<&Settings::has_hud_scale, &Settings::hud_scale>),

    toggle<&Settings::has_geometry_correction, &Settings::geometry_correction>(
        "disruptor.geometry_correction", "Exact-provenance Geometry", 1,
        "Steadies the PlayStation's wobbling edges"),
    toggle<&Settings::has_perspective_textures, &Settings::perspective_textures>(
        "disruptor.perspective_textures", "Perspective-correct World Textures", 1,
        "Draws wall and floor textures in true perspective\n"
        "The PlayStation's own way bends them near the viewer", needs_geometry),
    toggle<&Settings::has_gap_filling, &Settings::gap_filling>(
        "disruptor.gap_filling", "Gap Filling", 1,
        "Closes hairline gaps between polygons", needs_geometry),
    toggle<&Settings::has_depth_sorted_world, &Settings::depth_sorted_world>(
        "disruptor.depth_sorted_world", "Depth-sorted World", 1,
        "Keeps nearer world surfaces in front of farther ones", needs_geometry),
    choice("disruptor.enhanced_skyboxes", "Sky Quality", 1,
           "Original disc skies or enhanced skies",
           skyboxes, saved<&Settings::has_enhanced_skyboxes>, read<&Settings::enhanced_skyboxes>,
           write<&Settings::has_enhanced_skyboxes, &Settings::enhanced_skyboxes>),
    toggle<&Settings::has_facing_sprites, &Settings::facing_sprites>(
        "disruptor.facing_sprites", "Face Sprites Toward Camera", 0,
        "Facing: enemies, pickups and shots turn toward you\n"
        "Close up: less rotation, none at your feet\n"
        "Screen edges: sprites widen like walls", needs_geometry),
    choice("disruptor.camera_sway", "Camera Sway", PSXRecompV4::kDisruptorSwayLight,
           "How much the view moves while walking",
           sway_modes, saved<&Settings::has_camera_sway>, sway_choice, set_sway_choice),
    toggle<&Settings::has_smooth_fade, &Settings::smooth_fade>(
        "disruptor.smooth_fade", "Smooth Distance Fade", 1,
        "Fades walls and floors evenly into the distance\n"
        "The world's far edge dissolves instead of appearing in squares", needs_geometry),
    choice("disruptor.movie_filter", "Movie Filter", 1,
           "Smooth takes away the movies' square blocks and grain",
           movie_filters, saved<&Settings::has_movie_filter>, read<&Settings::movie_filter>,
           write<&Settings::has_movie_filter, &Settings::movie_filter>),
    toggle<&Settings::has_movie_fill, &Settings::movie_fill>(
        "disruptor.movie_fill", "Fill Screen", 1,
        "Scale movies to fill the window while keeping their proportions\nEdges may be cropped"),
    toggle<&Settings::has_hd_movies, &Settings::hd_movies>(
        "disruptor.hd_movies", "HD Movies", 0,
        "Use the optional high-resolution movie pack"),
    toggle<&Settings::has_ambient_occlusion, &Settings::ambient_occlusion>(
        "disruptor.ambient_occlusion", "Ambient Occlusion", 1,
        "Shades corners and the floor under things", needs_geometry),
    slider("disruptor.occlusion_reach", "AO Radius", 100,
           "How far the shade spreads from corners and objects", 50, 160, Unit::none,
           saved<&Settings::has_occlusion_reach>, read<&Settings::occlusion_reach>,
           write<&Settings::has_occlusion_reach, &Settings::occlusion_reach>, needs_occlusion),
    slider("disruptor.occlusion_strength", "AO Strength", 100,
           "", 0, 100, Unit::percent,
           saved<&Settings::has_occlusion_strength>, read<&Settings::occlusion_strength>,
           write<&Settings::has_occlusion_strength, &Settings::occlusion_strength>, needs_occlusion),
    toggle<&Settings::has_frame_unlock, &Settings::frame_unlock>(
        "disruptor.frame_unlock", "60 FPS Gameplay", 1,
        "Up to 60 frames a second instead of the original rate"),
    toggle<&Settings::has_frame_interpolation, &Settings::frame_interpolation>(
        "video.frame_interpolation", "Frame Interpolation", 1,
        "Smoother motion between game frames", needs_geometry),
    slider("video.frame_interpolation_fps", "Target Frame Rate", 60,
           "Pictures shown per second while in-between frames are on",
           kDisruptorPresentRateLowest, kDisruptorPresentRateHighest, Unit::frames,
           saved<&Settings::has_frame_interpolation_fps>, read<&Settings::frame_interpolation_fps>,
           write<&Settings::has_frame_interpolation_fps, &Settings::frame_interpolation_fps>, needs_frames),
    toggle<&Settings::has_skip_intro, &Settings::skip_intro>(
        "disruptor.skip_intro", "Skip Intro", 0,
        "Escape skips a logo or a movie either way"),

    toggle<&Settings::has_mouse_aim, &Settings::mouse_aim>(
        "disruptor.mouse_aim", "Mouse Look", 1,
        "The mouse turns the view\nA middle-click releases the mouse\nA click takes it back"),
    choice("disruptor.modern_controls", "Control Scheme", 1,
           "Classic: The original keys\n"
           "  The mouse only turns\n"
           "Modern: WASD moves\n"
           "  Left click fires, right click uses psionics\n"
           "  Side buttons choose a weapon or a psionic\n"
           "Keys you set stay either way",
           schemes, saved<&Settings::has_modern_controls>, scheme, set_scheme),
    toggle<&Settings::has_auto_switch_weapons, &Settings::auto_switch_weapons>(
        "disruptor.auto_switch_weapons", "Auto-Switch to New Weapons", 1,
        "Equip a weapon the first time you pick it up"),
    toggle<&Settings::has_number_keys, &Settings::number_keys>(
        "disruptor.number_keys", "Quick Select Keys", 0,
        "A key puts a weapon or a psionic you own in hand\n"
        "Weapons: 1 to 9 and 0 at first, on the keypad too\n"
        "Powers: no keys at first"),
    choice("disruptor.hide_mouse_cursor", "Mouse Cursor", 0,
           "Hide the pointer throughout the game, including menus", cursor_modes,
           saved<&Settings::has_hide_mouse_cursor>, read<&Settings::hide_mouse_cursor>,
           write<&Settings::has_hide_mouse_cursor, &Settings::hide_mouse_cursor>),
    toggle<&Settings::has_mouse_wheel_switching, &Settings::mouse_wheel_switching>(
        "disruptor.mouse_wheel_switching", "Mouse Wheel Switching", 1,
        "Scroll for weapons, hold Shift for psionics"),
    toggle<&Settings::has_psionic_keys_use, &Settings::psionic_keys_use>(
        "disruptor.psionic_keys_use", "Activate on Selection", 0,
        "A power's key also uses the power once it is in hand\nThe power comes to hand twice as fast\nHolding the key keeps using it, like Psionic attack", needs_number_keys),
    toggle<&Settings::has_selection_wheels, &Settings::selection_wheels>(
        "disruptor.selection_wheels", "Selection Wheels", 0,
        "Hold Choose weapon or Choose psionic, point with the mouse or the left stick, let go to equip\n"
        "Escape or a right click cancels\n"
        "The game keeps running while a wheel is open"),
    slider("disruptor.horizontal_sensitivity", "Sensitivity", 80,
           "", 5, 2000, Unit::thousandths,
           saved<&Settings::has_horizontal_sensitivity>, thousandths<&Settings::horizontal_sensitivity>,
           set_speed<&Settings::has_horizontal_sensitivity, &Settings::horizontal_sensitivity>, needs_aim),
    toggle<&Settings::has_invert_horizontal, &Settings::invert_horizontal>(
        "disruptor.invert_horizontal", "Invert X", 0,
        "", needs_aim),
    toggle<&Settings::has_high_precision_camera, &Settings::high_precision_camera>(
        "disruptor.high_precision_camera", "Smooth Turning", 1,
        "Turns the view smoothly between the game's 256 steps\nAlso needs Exact-provenance geometry, under Enhancements", needs_aim_and_geometry),
    toggle<&Settings::has_vertical_look, &Settings::vertical_look>(
        "disruptor.vertical_look", "Vertical Look", 1,
        "Looks up and down, about 31 degrees each way", needs_aim),
    toggle("disruptor.separate_vertical_speed", "Separate Y Sensitivity", 0,
           "Off: tilts as fast as it turns", separate_saved,
           separate, write<&Settings::has_separate_vertical_speed, &Settings::separate_vertical_speed>, needs_vertical),
    slider("disruptor.vertical_sensitivity", "Vertical Sensitivity", 80,
           "", 5, 2000, Unit::thousandths,
           saved<&Settings::has_vertical_sensitivity>, thousandths<&Settings::vertical_sensitivity>,
           set_speed<&Settings::has_vertical_sensitivity, &Settings::vertical_sensitivity>, needs_separate),
    toggle<&Settings::has_invert_vertical, &Settings::invert_vertical>(
        "disruptor.invert_vertical", "Invert Y", 0,
        "Looks down when the mouse moves forward", needs_vertical),
    toggle<&Settings::has_auto_aim, &Settings::auto_aim>(
        "disruptor.auto_aim", "Aim Assist", 0,
        "On: shots rise or fall to the enemy the game picks, as in the original\n"
        "Off: shots go where you look\n"
        "Homing shots follow their target either way", needs_vertical),
    toggle<&Settings::has_crosshair, &Settings::crosshair>(
        "disruptor.crosshair", "Crosshair", 1,
        "A mark in the middle of the screen while you play", needs_vertical),
    choice("disruptor.crosshair_shape", "Crosshair Shape", 0, "", crosshair_shapes,
           saved<&Settings::has_crosshair_shape>, read<&Settings::crosshair_shape>,
           write<&Settings::has_crosshair_shape, &Settings::crosshair_shape>, needs_crosshair),
    slider("disruptor.crosshair_size", "Crosshair Size", PSXRecompV4::kDisruptorCrosshairSizeDefault, "", 50, 300, Unit::percent,
           saved<&Settings::has_crosshair_size>, read<&Settings::crosshair_size>,
           write<&Settings::has_crosshair_size, &Settings::crosshair_size>, needs_crosshair),
    choice("disruptor.crosshair_colour", "Crosshair Colour", 0, "", crosshair_colours,
           saved<&Settings::has_crosshair_colour>, read<&Settings::crosshair_colour>,
           write<&Settings::has_crosshair_colour, &Settings::crosshair_colour>, needs_crosshair),
    slider("disruptor.crosshair_opacity", "Crosshair Opacity", 90, "", 20, 100, Unit::percent,
           saved<&Settings::has_crosshair_opacity>, read<&Settings::crosshair_opacity>,
           write<&Settings::has_crosshair_opacity, &Settings::crosshair_opacity>, needs_crosshair),
    toggle<&Settings::has_impact_indicator, &Settings::impact_indicator>(
        "disruptor.impact_indicator", "Impact Indicator", 0,
        "Shows where shots are expected to hit\nWith Auto-aim off", needs_crosshair),
    slider("disruptor.impact_size", "Impact Size", PSXRecompV4::kDisruptorImpactSizeDefault, "", 50, 300, Unit::percent,
           saved<&Settings::has_impact_size>, read<&Settings::impact_size>,
           write<&Settings::has_impact_size, &Settings::impact_size>, needs_impact),
    choice("disruptor.impact_colour", "Impact Colour", 0, "", crosshair_colours,
           saved<&Settings::has_impact_colour>, read<&Settings::impact_colour>,
           write<&Settings::has_impact_colour, &Settings::impact_colour>, needs_impact),
    slider("disruptor.impact_opacity", "Impact Opacity", PSXRecompV4::kDisruptorImpactOpacityDefault, "", 10, 100, Unit::percent,
           saved<&Settings::has_impact_opacity>, read<&Settings::impact_opacity>,
           write<&Settings::has_impact_opacity, &Settings::impact_opacity>, needs_impact),
    slider("controller.deadzone", "Stick Deadzone", 37,
           "How far the moving stick goes before it counts\nRaise it if you walk or turn without touching the stick", 0, 90,
           Unit::percent, saved<&Settings::has_deadzone>, deadzone_percent, set_deadzone_percent),
    choice("disruptor.stick_layout", "Stick Layout", 1,
           "Dual analog: The left stick moves and strafes\n"
           "  The right stick turns\n"
           "Classic: The left stick moves and turns, as the D-pad does\n"
           "Southpaw: Dual analog with the sticks swapped\n"
           "In menus the left stick works as the D-pad",
           stick_layouts, saved<&Settings::has_stick_layout>, read<&Settings::stick_layout>,
           write<&Settings::has_stick_layout, &Settings::stick_layout>),
    slider("disruptor.look_speed", "Look Sensitivity", 100,
           "100%: A full push turns as fast as the D-pad", PSXRecompV4::kDisruptorLookSpeedLowest,
           PSXRecompV4::kDisruptorLookSpeedHighest,
           Unit::percent, saved<&Settings::has_look_speed>, read<&Settings::look_speed>,
           write<&Settings::has_look_speed, &Settings::look_speed>, needs_layout),
    slider("disruptor.look_deadzone", "Look Deadzone", 20,
           "How far the turning stick moves before it counts", 0, PSXRecompV4::kDisruptorLookDeadzoneHighest,
           Unit::percent, saved<&Settings::has_look_deadzone>, read<&Settings::look_deadzone>,
           write<&Settings::has_look_deadzone, &Settings::look_deadzone>, needs_layout),
    toggle<&Settings::has_invert_look, &Settings::invert_look>(
        "disruptor.invert_look", "Invert Stick Y", 0,
        "Looks down when the turning stick is pushed forward\nNeeds Vertical mouse look, under Mouse look",
        needs_layout_and_vertical),
    toggle<&Settings::has_analog_movement, &Settings::analog_movement>(
        "disruptor.analog_movement", "Analog Movement", 1,
        "Tilt the movement stick gently to walk slowly"),
    toggle<&Settings::has_vibration, &Settings::vibration>(
        "disruptor.vibration", "Vibration", 0,
        "Feel shots and hits on a controller that supports vibration"),

    slider("audio.master_volume", "Master Volume", 100,
           "", 0, 100, Unit::percent,
           saved<&Settings::has_master_volume>, read<&Settings::master_volume>,
           write<&Settings::has_master_volume, &Settings::master_volume>),
    slider("disruptor.music_volume", "Music Volume", PSXRecompV4::kDisruptorVolumeDefault,
           "", 0, PSXRecompV4::kDisruptorVolumeMaximum, Unit::none,
           saved<&Settings::has_music_volume>, read<&Settings::music_volume>,
           write<&Settings::has_music_volume, &Settings::music_volume>),
    slider("disruptor.sound_volume", "Effects Volume", PSXRecompV4::kDisruptorVolumeDefault,
           "Weapons, impacts and other sound effects", 0, PSXRecompV4::kDisruptorVolumeMaximum, Unit::none,
           saved<&Settings::has_sound_volume>, read<&Settings::sound_volume>,
           write<&Settings::has_sound_volume, &Settings::sound_volume>),
    choice("disruptor.bass_cut", "Bass Profile", 1,
           "How much deep bass the game's sound keeps, music and movies too\n"
           "Reduced: the deepest rumble is softer\n"
           "TV speaker: as a television's own speakers played it",
           bass_cuts, saved<&Settings::has_bass_cut>, read<&Settings::bass_cut>,
           write<&Settings::has_bass_cut, &Settings::bass_cut>),
    toggle<&Settings::has_mute_in_background, &Settings::mute_in_background>(
        "disruptor.mute_in_background", "Mute When Unfocused", 0,
        "Mutes the game while its window is out of focus"),
    toggle<&Settings::has_audio_muted, &Settings::audio_muted>("audio.muted", "Mute Audio", 0,
        "Includes music, sound effects and movie audio"),
    toggle<&Settings::has_achievements, &Settings::achievements>(
        "disruptor.achievements", "Count Achievements", 1,
        "Signs in with your RetroAchievements account and counts unlocks\nOff: the account stays signed in"),
    toggle<&Settings::has_achievements_encore, &Settings::achievements_encore>(
        "disruptor.achievements_encore", "Encore", 0,
        "Unlocked achievements can trigger again, with their notification\nTakes effect when the game starts"),
    toggle<&Settings::has_achievements_unofficial, &Settings::achievements_unofficial>(
        "disruptor.achievements_unofficial", "Unofficial Achievements", 1,
        "Also counts the set's unofficial achievements\n"
        "RetroAchievements does not record them\n"
        "Takes effect when the game starts"),
    toggle<&Settings::has_achievements_popups, &Settings::achievements_popups>(
        "disruptor.achievements_popups", "Show Notifications", 1,
        ""),
    choice("disruptor.achievements_popup_time", "Notification Time", 3,
           "", popup_times,
           saved<&Settings::has_achievements_popup_time>, read<&Settings::achievements_popup_time>,
           write<&Settings::has_achievements_popup_time, &Settings::achievements_popup_time>, needs_popups),
    choice("disruptor.achievements_corner", "Notification Corner", 0,
           "Also sets where the progress indicator appears", popup_corners,
           saved<&Settings::has_achievements_corner>, read<&Settings::achievements_corner>,
           write<&Settings::has_achievements_corner, &Settings::achievements_corner>),
    toggle<&Settings::has_achievements_progress, &Settings::achievements_progress>(
        "disruptor.achievements_progress", "Progress Indicator", 0,
        "Shows for a moment how far an achievement has counted\nSuch as the kills and pickups of a 100% achievement"),
    toggle<&Settings::has_achievements_sound, &Settings::achievements_sound>(
        "disruptor.achievements_sound", "Unlock Sound", 1,
        "Plays at the game's volume"),
    toggle<&Settings::has_detailed_logging, &Settings::detailed_logging>(
        "disruptor.detailed_logging", "Detailed Logging", 0,
        "Writes more into the game's log for a bug report"),

    choice("disruptor.multisampling", "Anti-Aliasing", 0,
           "MSAA: smooths polygon edges and the HUD\n"
           "SSAA: also smooths textures and cut-out outlines",
           antialiasing_levels,
           antialiasing_saved, antialiasing, set_antialiasing, needs_geometry, 0,
           "Recommended: Off or 2x MSAA\nCost: 4x and 8x are much heavier, especially SSAA"),
    choice("disruptor.texture_filtering", "Texture Filtering", 0,
           "Nearest: sharp pixels\n"
           "Bilinear: softer edges\n"
           "Trilinear: less shimmer\n"
           "Anisotropic: sharper at angles\n"
           "xBR: smoother outlines\n\n"
           "Other filters can make textures look blocky\nRecommended: Nearest or xBR",
           texture_filters, saved<&Settings::has_texture_filtering>, read<&Settings::texture_filtering>,
           write<&Settings::has_texture_filtering, &Settings::texture_filtering>, needs_geometry),
    choice("disruptor.draw_distance", "View Distance", 0,
           "How far walls, enemies and pickups are drawn\nRecommended: 1.25x",
           draw_distances, saved<&Settings::has_draw_distance>, draw_distance, set_draw_distance, {}, distances_offered),
    slider("disruptor.field_of_view", "Field of View", 90,
           "Horizontal angle at 4:3\n90\xc2\xb0 is the original view\nRecommended: 103 degrees for the widest view",
           fov_minimum_degrees, fov_maximum_degrees, Unit::degrees,
           saved<&Settings::has_field_of_view>, fov_degrees, set_fov_degrees, needs_geometry),
    choice("disruptor.camera_projection", "Camera Projection", PSXRecompV4::kDisruptorCameraProjectionDefault,
           "Perspective: rotates the view in three dimensions\n"
           "Panini: also reduces stretching at wide screen angles\n"
           "Legacy: keeps the former vertical look",
           camera_projections, saved<&Settings::has_camera_projection>, read<&Settings::camera_projection>,
           write<&Settings::has_camera_projection, &Settings::camera_projection>, needs_geometry),
    toggle<&Settings::has_probe_lighting, &Settings::probe_lighting>(
        "disruptor.probe_lighting", "Bounced Light", 1,
        "Light from shots and blasts bounces off nearby surfaces", needs_geometry_shots),
    slider("disruptor.probe_strength", "Probe Light Strength", 100,
           "", 0, 200, Unit::percent,
           saved<&Settings::has_probe_strength>, read<&Settings::probe_strength>,
           write<&Settings::has_probe_strength, &Settings::probe_strength>, needs_probes),
    toggle<&Settings::has_dynamic_shadows, &Settings::dynamic_shadows>(
        "disruptor.dynamic_shadows", "Dynamic Shadows", 1,
        "Enemies, bodies and pickups cast shadows\nSunlight and moonlight reach open areas\nLamps, panels and glowing rivers light nearby surfaces",
        needs_geometry),
    slider("disruptor.shadow_strength", "Shadow Strength", 180, "How dark the shadows from the level's lights are", 0, 400,
           Unit::percent, saved<&Settings::has_shadow_strength>, read<&Settings::shadow_strength>,
           write<&Settings::has_shadow_strength, &Settings::shadow_strength>, needs_shadows),
    slider("disruptor.shadow_fill", "Light In Shadows", 50,
           "How much of the level's even light stays in a lamp's shadow\nLower makes the shadows darker", 0, 100,
           Unit::percent, saved<&Settings::has_shadow_fill>, read<&Settings::shadow_fill>,
           write<&Settings::has_shadow_fill, &Settings::shadow_fill>, needs_shadows),
    slider("disruptor.shadow_underneath", "Shadow Underneath", 100, "How dark the soft shadow under each one is", 0, 200,
           Unit::percent, saved<&Settings::has_shadow_underneath>, read<&Settings::shadow_underneath>,
           write<&Settings::has_shadow_underneath, &Settings::shadow_underneath>, needs_shadows),
    toggle<&Settings::has_shot_lights, &Settings::shot_lights>(
        "disruptor.shot_lights", "Dynamic Lighting", 1,
        "Shots, impacts and blasts light nearby surfaces and bounce light off them",
        needs_geometry),
    slider("disruptor.shot_light_strength", "Light Strength", 100, "", 0, 400,
           Unit::percent, saved<&Settings::has_shot_light_strength>, read<&Settings::shot_light_strength>,
           write<&Settings::has_shot_light_strength, &Settings::shot_light_strength>, needs_shots),
    toggle<&Settings::has_sun_lighting, &Settings::sun_lighting>(
        "disruptor.sun_lighting", "Sky Lighting", 1, "Directional sunlight or moonlight on open levels",
        needs_geometry_shadows),
    slider("disruptor.sun_turn", "Turn The Light", 0, "Horizontal offset from the level's sky light", 0, 360, Unit::degrees,
           saved<&Settings::has_sun_turn>, read<&Settings::sun_turn>,
           write<&Settings::has_sun_turn, &Settings::sun_turn>, needs_sun),
    slider("disruptor.sun_raise", "Raise The Light", 0, "Vertical offset from the level's sky light", -45, 45, Unit::degrees,
           saved<&Settings::has_sun_raise>, read<&Settings::sun_raise>,
           write<&Settings::has_sun_raise, &Settings::sun_raise>, needs_sun),
    toggle<&Settings::has_air_light, &Settings::air_light>(
        "disruptor.air_light", "Light In The Air", 0,
        "Soft shafts of light through windows and a faint glow around lamps", needs_geometry_shadows),
    toggle<&Settings::has_air_open, &Settings::air_open>(
        "disruptor.air_open", "Haze In The Open", 0,
        "Sunlit air out in the open shows as haze\nOff: the sun shows only in air under cover, through openings", needs_air),
    slider("disruptor.air_haze", "Haze", 200, "How thick the air is", 0, 400, Unit::percent, saved<&Settings::has_air_haze>,
           read<&Settings::air_haze>, write<&Settings::has_air_haze, &Settings::air_haze>, needs_air),
    slider("disruptor.air_sun", "Sunbeams", 200, "How bright the sun is in the air", 0, 400, Unit::percent,
           saved<&Settings::has_air_sun>, read<&Settings::air_sun>, write<&Settings::has_air_sun, &Settings::air_sun>, needs_air),
    slider("disruptor.air_lamps", "Lamp Glow", 50, "How bright the level's lamps are in the air", 0, 400, Unit::percent,
           saved<&Settings::has_air_lamps>, read<&Settings::air_lamps>, write<&Settings::has_air_lamps, &Settings::air_lamps>,
           needs_air),
    slider("disruptor.air_shots", "Shot Glow", 100, "How bright shots and blasts are in the air", 0, 400, Unit::percent,
           saved<&Settings::has_air_shots>, read<&Settings::air_shots>, write<&Settings::has_air_shots, &Settings::air_shots>,
           needs_air),
};
} // namespace

int field_of_view_degrees(int percent) {
    const int scale = std::clamp(percent, PSXRecompV4::kDisruptorFovMinimum, PSXRecompV4::kDisruptorFovMaximum);
    constexpr int reference_focal = PSXRecompV4::kDisruptorReferenceFocalLength;
    const int focal = PSXRecompV4::disruptor_fov_focal_length(reference_focal, scale);
    return static_cast<int>(std::lround(std::atan(static_cast<double>(reference_focal) / focal) / half_angle_radians_per_degree));
}

std::span<const Option> options() { return option_list; }

const Option* find_option(const char* key) {
    for (const auto& option : option_list)
        if (std::string_view(option.key) == key) return &option;
    return nullptr;
}

bool applies(const Option& option, const std::function<bool(const Option&)>& on) {
    if (option.kind == Kind::toggle && option.highest == 0) return false;
    return std::all_of(option.needs.begin(), option.needs.end(), [&](const char* key) {
        const Option* needed = find_option(key);
        return needed && on(*needed) && applies(*needed, on);
    });
}

bool fixed_player_value(std::string_view key) {
    return key == "disruptor.camera_projection" ||
           key == "disruptor.probe_strength" || key == "disruptor.shadow_strength" || key == "disruptor.shadow_fill" ||
           key == "disruptor.shadow_underneath" || key == "disruptor.shot_light_strength";
}

bool always_enabled(std::string_view key) {
    return key == "disruptor.render_thread" || key == "disruptor.geometry_correction" ||
           key == "disruptor.perspective_textures" || key == "disruptor.gap_filling" ||
           key == "disruptor.depth_sorted_world" || key == smooth_fade_key;
}

int stored(const Settings& settings, const Option& option) {
    if (fixed_player_value(option.key) || !option.saved(settings)) return option.initial;
    const int value = option.get(settings);
    return (option.kind == Kind::choice || option.kind == Kind::toggle) && value > option.highest ? option.initial : value;
}

bool sky_lighting_enabled(const Settings& settings, bool shadows, bool replay) {
    if (replay) return settings.has_sun_lighting && settings.sun_lighting;
    return shadows && (!settings.has_sun_lighting || settings.sun_lighting);
}

int camera_projection_for(const Settings& settings, bool replay) {
    if (replay && settings.has_camera_projection && settings.camera_projection >= 0 && settings.camera_projection <= 2)
        return settings.camera_projection;
    return PSXRecompV4::kDisruptorCameraProjectionDefault;
}

bool camera_replay_override() {
#if defined(DISRUPTOR_DEV_TOOLS) && DISRUPTOR_DEV_TOOLS
    const char* replay = std::getenv("PSX_DISRUPTOR_CAPSULE_REPLAY");
    return replay && replay[0];
#else
    return false;
#endif
}

Settings with_defaults(Settings settings, bool replay) {
    // Older capsules without this setting were recorded with vertical look off.
    if (replay && !settings.has_vertical_look) {
        settings.has_vertical_look = true;
        settings.vertical_look = false;
    }
    for (const auto& option : option_list) {
        const std::string_view key = option.key;
        if (!key.starts_with("disruptor") || option.saved(settings)) continue;
        const bool legacy_light = replay && (key == shadows_key || key == shots_key || key == sun_key || key == probes_key);
        option.set(settings, legacy_light ? 0 : option.initial);
    }
    settings.camera_projection = camera_projection_for(settings, replay);
    if (settings.has_frame_interpolation_fps)
        settings.frame_interpolation_fps = disruptor_present_rate_normalized(settings.frame_interpolation_fps);
    return settings;
}

std::string describe(const Settings& settings, bool replay) {
    const auto effective = with_defaults(settings, replay);
    std::string text;
    for (const auto& option : option_list) {
        if (!text.empty()) text += ' ';
        const std::string_view key(option.key);
        const int value = key == sun_key ? sky_lighting_enabled(effective, effective.dynamic_shadows, replay)
                          : key == probes_key && !replay ? effective.shot_lights
                          : key == "disruptor.camera_projection" ? camera_projection_for(settings, replay)
                          : key == vertical_key && replay && !settings.has_vertical_look ? 0
                          : stored(effective, option);
        text += std::string(option.key) + '=' + std::to_string(value);
    }
    return text;
}

} // namespace disruptor::settings
