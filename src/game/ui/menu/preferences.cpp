#include "game/ui/menu/menu.h"

namespace disruptor::menu {

PreferenceState g_preferences;

std::string g_language_disc;

std::string utf8(const fs::path &path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

namespace {

bool env_override_present(const char *name) {
    return name && std::getenv(name) != nullptr;
}

void follow_scheme(bool modern, bool save) {
    disruptor::settings::KeyLayout current;
    for (int index = 0; index < PSX_KB_COUNT; ++index) {
        const SDL_Scancode key = psx_keybinds_get_button(1, index);
        const char *name = key == SDL_SCANCODE_UNKNOWN ? "" : SDL_GetScancodeName(key);
        current[static_cast<size_t>(index)] = name && *name ? name : "None";
    }
    const disruptor::settings::KeyLayout next = disruptor::settings::layout_for_scheme(current, modern);
    if (next == current) return;
    if (next == disruptor::settings::layout_of(disruptor::settings::classic_keys)) {
        /* Classic is the runtime's own default, the arrows on the D-pad and the left stick: a key-by-key write keeps one pair. */
        std::array<SDL_Scancode, PSX_KB_COUNT> alternates{};
        for (int index = 0; index < PSX_KB_COUNT; ++index) alternates[static_cast<size_t>(index)] = psx_keybinds_get_button_alt(1, index);
        psx_keybinds_reset_player(1);
        /* An alternate on one of Classic's own keys would take it from its button: it is dropped instead. */
        const auto classic_key = [](SDL_Scancode key) {
            for (int index = 0; index < PSX_KB_COUNT; ++index)
                if (psx_keybinds_get_button(1, index) == key) return true;
            return false;
        };
        for (int index = 0; index < PSX_KB_COUNT; ++index) {
            const SDL_Scancode alternate = alternates[static_cast<size_t>(index)];
            if (alternate != SDL_SCANCODE_UNKNOWN && !classic_key(alternate)) psx_keybinds_set_button_alt(1, index, alternate);
        }
    } else {
        for (int index = 0; index < PSX_KB_COUNT; ++index) {
            const std::string &name = next[static_cast<size_t>(index)];
            psx_keybinds_set_button(1, index, name == "None" ? SDL_SCANCODE_UNKNOWN : SDL_GetScancodeFromName(name.c_str()));
        }
    }
    if (save) psx_keybinds_save();
}

}  // namespace

void set_modern_controls_live(bool enabled) {
    follow_scheme(enabled, true);
    disruptor_modern_controls_set_enabled(enabled ? 1 : 0);
}

void mark(const char *key, int value) {
    const Option *option = find_option(key);
    option->set(g_preferences.pending, value);
    g_preferences.changed.insert(option);
}

namespace {

bool changed(const char *key) {
    return g_preferences.changed.contains(find_option(key));
}

}  // namespace

void mark_mouse_aim(bool value) { mark("disruptor.mouse_aim", value); }

void mark_modern_controls(bool value) { mark("disruptor.modern_controls", value); }

// A speed written once writes down the vertical choice the game runs with, as the launcher does.
void keep_vertical_choice() {
    const Option *separate = find_option("disruptor.separate_vertical_speed");
    if (g_preferences.changed.count(separate) == 0 && !env_override_present("PSX_DISRUPTOR_MOUSE_SENSITIVITY_Y"))
        mark("disruptor.separate_vertical_speed", disruptor_mouse_vertical_follows_horizontal() == 0);
}

void mark_sensitivity(double value) {
    keep_vertical_choice();
    g_preferences.pending.has_horizontal_sensitivity = true;
    g_preferences.pending.horizontal_sensitivity = value;
    g_preferences.changed.insert(
        find_option("disruptor.horizontal_sensitivity"));
}

void mark_invert_x(bool value) { mark("disruptor.invert_horizontal", value); }

void mark_vertical_look(bool value) { mark("disruptor.vertical_look", value); }

void mark_vertical_sensitivity(double value) {
    keep_vertical_choice();
    g_preferences.pending.has_vertical_sensitivity = true;
    g_preferences.pending.vertical_sensitivity = value;
    g_preferences.changed.insert(
        find_option("disruptor.vertical_sensitivity"));
}

void mark_invert_y(bool value) { mark("disruptor.invert_vertical", value); }
void mark_separate_vertical(bool value) { mark("disruptor.separate_vertical_speed", value); }
void set_deadzone_live(int percent) {
    mark("controller.deadzone", percent);
    psx_input_set_deadzone(g_preferences.pending.deadzone);
}

void mark_vsync(int value) { mark("video.vsync", value + 1); }

void mark_aspect(int numerator, int denominator, bool adaptive) {
    g_preferences.pending.has_aspect_ratio = true;
    g_preferences.pending.aspect_num = numerator;
    g_preferences.pending.aspect_den = denominator;
    /* Keep the adaptive flag and its fixed 32:9 cap in the same atomic
     * settings update as the fallback/initial aspect. */
    g_preferences.pending.has_adaptive_view = true;
    g_preferences.pending.adaptive_view = adaptive;
    g_preferences.changed.insert(find_option("video.aspect_ratio"));
}

void mark_supersampling(int value) { mark("video.supersampling", value - 1); }

void mark_fullscreen(int value) { mark("video.fullscreen", value); }

void mark_master_volume(int value) { mark("audio.master_volume", value); }

void mark_audio_muted(bool value) { mark("audio.muted", value); }

void mark_mute_in_background(bool value) { mark("disruptor.mute_in_background", value); }

void mark_achievements(bool value) { mark("disruptor.achievements", value); }

void mark_bass_cut(int cut) { mark("disruptor.bass_cut", cut); }

void mark_skip_intro(bool value) { mark("disruptor.skip_intro", value); }

void mark_language_disc(const std::string &path) {
    g_language_disc = path;
    g_preferences.pending.has_language_disc = true;
    g_preferences.pending.language_disc = path;
    g_preferences.language_disc_changed = true;
}

void mark_hud_scale(int value) { mark("disruptor.hud_scale", value); }

void mark_frame_unlock(bool value) { mark("disruptor.frame_unlock", value); }

void mark_occlusion(bool value) { mark("disruptor.ambient_occlusion", value); }

void mark_occlusion_shape(int reach, int strength) {
    mark("disruptor.occlusion_reach", reach);
    mark("disruptor.occlusion_strength", strength);
}

void mark_dynamic_resolution(bool value) { mark("disruptor.dynamic_resolution", value); }
void mark_resolution(int index) { mark("disruptor.resolution", index); }
int apply_resolution(std::string_view text) {
    const disruptor::resolution::Size size = disruptor::resolution::parse(text);
    return psx_host_video_set_resolution(size.width, size.height);
}

void mark_antialiasing(int level) { mark("disruptor.multisampling", level); }
void mark_texture_filtering(int index) { mark("disruptor.texture_filtering", index); }
void set_texture_filtering(int index) {
    const auto& mode = PSXRecompV4::kDisruptorTextureFilterModes[std::clamp(index, 0, PSXRecompV4::kDisruptorTextureFilterCount - 1)];
    gr_set_texture_filter(mode.filter);
    gl_renderer_set_texture_lod(mode.levels, mode.anisotropy);
}

void mark_draw_distance(int preset) { mark("disruptor.draw_distance", preset); }




void mark_detailed_logging(bool value) { mark("disruptor.detailed_logging", value); }

void mark_facing_sprites(bool value) { mark("disruptor.facing_sprites", value); }

// What the renderer took, so a value it clamped or a variable set is saved as seen.
void mark_lighting() {
    mark("disruptor.dynamic_shadows", gl_renderer_ddgi_shadows() != 0);
    mark("disruptor.shot_lights", gl_renderer_ddgi_lamps() != 0);
#if DISRUPTOR_DEV_TOOLS
    mark("disruptor.probe_lighting", gl_renderer_ddgi() != 0);
    if constexpr (settings::kAirLightControlsVisible) {
        const auto percent = [](float amount) { return static_cast<int>(std::lround(amount * 100.0f)); };
        mark("disruptor.air_light", gl_renderer_ddgi_air() != 0);
        mark("disruptor.air_open", gl_renderer_ddgi_air_open() != 0);
        mark("disruptor.air_haze", percent(gl_renderer_ddgi_air_haze()));
        mark("disruptor.air_sun", percent(gl_renderer_ddgi_air_sun()));
        mark("disruptor.air_lamps", percent(gl_renderer_ddgi_air_lamps()));
        mark("disruptor.air_shots", percent(gl_renderer_ddgi_air_shots()));
    }
#endif
}

void mark_sun(int mission, const int amounts[2]) {
    g_preferences.pending.sky_light_offsets[mission] = {amounts[0], amounts[1]};
}

namespace {

// Only developer builds apply diagnostic views and lighting authoring overrides.
#if DISRUPTOR_DEV_TOOLS
constexpr bool kDeveloperBuild = true;
#else
constexpr bool kDeveloperBuild = false;
#endif

bool lighting_replay() {
    return kDeveloperBuild && env_override_present("PSX_DISRUPTOR_CAPSULE_REPLAY");
}

void apply_lighting(const PSXRecompV4::UserSettings &settings) {
    const auto value = [&](const char *key) { return stored(settings, *find_option(key)); };
    gl_renderer_set_ddgi_environment(kDeveloperBuild);
    gl_renderer_set_ddgi_strength(value("disruptor.probe_strength") / 100.0f);
    gl_renderer_set_ddgi_shadow_strength(value("disruptor.shadow_strength") / 100.0f);
    gl_renderer_set_ddgi_shadow_fill(value("disruptor.shadow_fill") / 100.0f);
    gl_renderer_set_ddgi_contact(value("disruptor.shadow_underneath") / 100.0f);
    gl_renderer_set_ddgi_lamp_strength(value("disruptor.shot_light_strength") / 100.0f);
    const int shadows = value("disruptor.dynamic_shadows"), shots = value("disruptor.shot_lights");
    const bool replay = lighting_replay();
    set_dynamic_shadows(shadows);
    gl_renderer_set_ddgi_lamps(shots);
    gl_renderer_set_ddgi(replay ? value("disruptor.probe_lighting") : shots);
    if constexpr (kDeveloperBuild && disruptor::settings::kAirLightControlsVisible) {
        gl_renderer_set_ddgi_air_open(value("disruptor.air_open"));
        gl_renderer_set_ddgi_air_haze(value("disruptor.air_haze") / 100.0f);
        gl_renderer_set_ddgi_air_sun(value("disruptor.air_sun") / 100.0f);
        gl_renderer_set_ddgi_air_lamps(value("disruptor.air_lamps") / 100.0f);
        gl_renderer_set_ddgi_air_shots(value("disruptor.air_shots") / 100.0f);
    }
    gl_renderer_set_ddgi_air(kDeveloperBuild && disruptor::settings::kAirLightControlsVisible && value("disruptor.air_light"));
}

void apply_mission_sun(int mission, PSXRecompV4::SkyLightOffset offset) {
    const float sun[4] = {static_cast<float>(offset.turn), static_cast<float>(offset.raise), 0.0f, 0.0f};
    gl_renderer_ddgi_sun_set_mission(mission, sun);
}

void apply_sun(const PSXRecompV4::UserSettings &settings) {
#if DISRUPTOR_DEV_TOOLS
    const float legacy[4] = {static_cast<float>(settings.sun_turn), static_cast<float>(settings.sun_raise), 0.0f, 0.0f};
    gl_renderer_ddgi_sun_set(legacy);
    for (int mission = DISRUPTOR_FIRST_MISSION; mission <= DISRUPTOR_LAST_MISSION; ++mission) {
        const auto found = settings.sky_light_offsets.find(mission);
        if (found != settings.sky_light_offsets.end())
            apply_mission_sun(mission, found->second);
        else
            gl_renderer_ddgi_sun_set_mission(mission, nullptr);
    }
#else
    (void)settings;
#endif
}

}  // namespace

void set_dynamic_shadows(int enabled) {
    render::apply_shadow_lighting(g_preferences.pending, enabled != 0, lighting_replay());
}

// Views 1 to 4 are layers of the occlusion pass, 5 is the mesh drawn over in-between frames, 7 the depth layer of a pure z-buffer.
void apply_diagnostic_view(int view) {
    gl_renderer_set_ssao_view(view >= 1 && view <= 4 ? view : view == 7 ? 2 : 0);
    gl_renderer_set_mesh_view(view == 5 ? 1 : 0);
    gl_renderer_set_uv_view(view == 6 ? 1 : 0);
    gl_renderer_set_zbuffer_oracle(view == 7 ? 1 : 0);
}

void mark_diagnostic_view(int value) {
    g_preferences.pending.has_diagnostic_view = true;
    g_preferences.pending.diagnostic_view = value;
    g_preferences.diagnostic_view_changed = true;
}

// With the vertical divided too a renderer turn of one step misses the game's next step in a median of 8604 pixels of 307200, without in 24274.
static void apply_smooth_turn(bool enabled) {
    disruptor_high_precision_camera_set_enabled(enabled ? 1 : 0);
    if (!env_override_present("PSX_GEOMETRY_FULL_YAW")) gl_renderer_set_full_yaw(enabled ? 1 : 0);
}

void mark_present_rate(int value) { mark("video.frame_interpolation_fps", value); }

void mark_present_enabled(bool value) { mark("video.frame_interpolation", value); }

namespace {

void merge_dirty_preferences(PSXRecompV4::UserSettings &settings) {
    const auto &pending = g_preferences.pending;
    for (const Option *option : g_preferences.changed)
        option->set(settings, option->get(pending));
    for (const auto& [mission, offset] : pending.sky_light_offsets)
        settings.sky_light_offsets[mission] = offset;
    if (g_preferences.language_disc_changed) {
        settings.has_language_disc = true;
        settings.language_disc = pending.language_disc;
    }
    if (g_preferences.diagnostic_view_changed) {
        settings.has_diagnostic_view = true;
        settings.diagnostic_view = pending.diagnostic_view;
    }
    if (g_preferences.menu_size_changed) settings.settings_menu_size = pending.settings_menu_size;
}

}  // namespace

bool flush_preferences() {
    if (!g_preferences.dirty()) return true;
    if (g_preferences.path.empty()) {
        g_preferences.save_failed = true;
        g_preferences.status = "Runtime settings path is unavailable";
        return false;
    }

    PSXRecompV4::UserSettings settings =
        PSXRecompV4::load_user_settings(g_preferences.path);
    if (settings.parse_error) {
        g_preferences.save_failed = true;
        g_preferences.status =
            "settings.toml is invalid; it was left untouched";
        return false;
    }
    merge_dirty_preferences(settings);
    if (!PSXRecompV4::save_user_settings(g_preferences.path, settings)) {
        g_preferences.save_failed = true;
        g_preferences.status =
            "Could not save settings; the previous file is intact";
        return false;
    }

    for (const Option *option : g_preferences.changed)
        disruptor_diagnostics_note("setting %s = %d", option->key, option->get(g_preferences.pending));
    g_preferences.clean();
    g_preferences.save_failed = false;
    g_preferences.status = "Settings saved";
    std::fprintf(stdout, "disruptor: saved in-game settings to %s\n",
                 utf8(g_preferences.path).c_str());
    return true;
}

namespace {

void apply_saved_preferences(const PSXRecompV4::UserSettings &settings) {
    /* Force the legacy INI + environment fallback to load before the saved
     * layer is applied.  Presence (including an explicit zero) makes an
     * environment value authoritative for this launch. */
    (void)disruptor_mouse_horizontal_sensitivity();
    (void)disruptor_mouse_invert_horizontal();

    if (settings.has_mouse_aim &&
        !env_override_present("PSX_DISRUPTOR_MOUSE_AIM"))
        disruptor_mouse_aim_set_enabled(settings.mouse_aim ? 1 : 0);
    if (settings.has_modern_controls &&
        !env_override_present("PSX_DISRUPTOR_MODERN_CONTROLS"))
        set_modern_controls_live(settings.modern_controls);
    disruptor_selection_wheels_set_enabled(settings.has_selection_wheels && settings.selection_wheels);
    disruptor_number_keys_set_enabled(settings.has_number_keys && settings.number_keys);
    disruptor_mouse_cursor_set_hidden(settings.hide_mouse_cursor);
    disruptor_mouse_wheel_switching_set_enabled(settings.mouse_wheel_switching);
    disruptor_auto_switch_weapons_set_enabled(settings.auto_switch_weapons);
    disruptor_psionic_keys_use_set_enabled(stored(settings, *find_option("disruptor.psionic_keys_use")) != 0);
    disruptor_smooth_movies_set_enabled(stored(settings, *find_option("disruptor.movie_filter")) != 0);
    disruptor_movie_fill_set_enabled(settings.movie_fill);
    if (settings.has_horizontal_sensitivity &&
        !env_override_present("PSX_DISRUPTOR_MOUSE_SENSITIVITY"))
        (void)disruptor_mouse_set_horizontal_sensitivity(
            settings.horizontal_sensitivity);
    if (settings.has_invert_horizontal &&
        !env_override_present("PSX_DISRUPTOR_MOUSE_INVERT_X"))
        disruptor_mouse_set_invert_horizontal(
            settings.invert_horizontal ? 1 : 0);
    if (settings.has_vertical_look &&
        !env_override_present("PSX_DISRUPTOR_VERTICAL_LOOK"))
        disruptor_mouse_set_vertical_look_enabled(
            settings.vertical_look ? 1 : 0);
    if (settings.has_vertical_sensitivity &&
        !env_override_present("PSX_DISRUPTOR_MOUSE_SENSITIVITY_Y"))
        (void)disruptor_mouse_set_vertical_sensitivity(
            settings.vertical_sensitivity);
    disruptor_mouse_set_vertical_follows_horizontal(
        stored(settings, *find_option("disruptor.separate_vertical_speed")) == 0 &&
        !env_override_present("PSX_DISRUPTOR_MOUSE_SENSITIVITY_Y"));
    if (settings.has_invert_vertical &&
        !env_override_present("PSX_DISRUPTOR_MOUSE_INVERT_Y"))
        disruptor_mouse_set_invert_vertical(
            settings.invert_vertical ? 1 : 0);
    if (settings.has_auto_aim) disruptor_mouse_set_auto_aim(settings.auto_aim ? 1 : 0);
    if (settings.has_crosshair) disruptor_mouse_set_crosshair(settings.crosshair ? 1 : 0);
    set_crosshair_style(settings.crosshair_shape, settings.crosshair_size, settings.crosshair_colour, settings.crosshair_opacity);
    set_impact_style(settings.impact_size, settings.impact_colour, settings.impact_opacity);
    impact_indicator::set_enabled(settings.impact_indicator);

    /* A scheme set by the environment alone takes its layout for this run and leaves keybinds.ini as it is. */
    follow_scheme(disruptor_modern_controls_enabled() != 0, !env_override_present("PSX_DISRUPTOR_MODERN_CONTROLS"));

    /* main.cpp applies these fields before the environment layer. Repeat the
     * live application here so a host-UI soft session also gets the saved
     * state, while still respecting explicit per-launch overrides. */
    const bool replay = env_override_present("PSX_DISRUPTOR_CAPSULE_REPLAY");
    if ((!replay || settings.has_geometry_correction) &&
        !env_override_present("PSX_GEOMETRY_CORRECTION"))
        gpu_geometry_correction_set(!replay || settings.geometry_correction);
    if ((!replay || settings.has_perspective_textures) &&
        !env_override_present("PSX_TEXTURE_CORRECTION")) {
        gpu_texture_correction_set(
            (!replay || settings.perspective_textures) && gpu_geometry_correction_enabled());
    }
    if (settings.has_supersampling)
        (void)disruptor_adaptive_resolution_set_scale(settings.supersampling);
    if (settings.has_dynamic_resolution) disruptor_adaptive_resolution_set_enabled(settings.dynamic_resolution ? 1 : 0);
    if (settings.has_resolution) (void)apply_resolution(settings.resolution);
    if (const char *thread = std::getenv("PSX_RENDER_THREAD"))
        gl_renderer_render_thread_request(thread[0] && thread[0] != '0');
    else
        gl_renderer_render_thread_request(!replay || !settings.has_render_thread || settings.render_thread);
    if (settings.has_fullscreen)
        g_menu.fullscreen_apply_failed =
            psx_host_video_set_fullscreen_mode(settings.fullscreen) == 0;
    if (settings.has_master_volume)
        (void)psx_host_audio_set_master_volume(settings.master_volume);
    if (settings.has_audio_muted)
        (void)psx_host_audio_set_muted(settings.audio_muted ? 1 : 0);
    if (settings.has_mute_in_background)
        (void)psx_host_audio_set_mute_in_background(settings.mute_in_background ? 1 : 0);
    disruptor_bass_cut_set(stored(settings, *find_option("disruptor.bass_cut")));
    gpu_ws_set_hud_scale(stored(settings, *find_option("disruptor.hud_scale")));
    if (!env_override_present("PSX_DISRUPTOR_FRAME_UNLOCK"))
        disruptor_frame_rate_set_unlocked(stored(settings, *find_option("disruptor.frame_unlock")));
    if (settings.has_skip_intro &&
        !env_override_present("PSX_DISRUPTOR_SKIP_INTRO"))
        disruptor_intro_skip_set_enabled(settings.skip_intro ? 1 : 0);
    if (settings.has_language_disc) g_language_disc = settings.language_disc;
    if (!env_override_present("PSX_GL_SSAO")) {
        if (settings.has_ambient_occlusion) gl_renderer_set_ssao(settings.ambient_occlusion ? 1 : 0);
        /* A layer is a session's own. Only a capsule's replay starts in the one its recording was made in. */
        apply_diagnostic_view(kDeveloperBuild && settings.has_diagnostic_view &&
                                      env_override_present("PSX_DISRUPTOR_CAPSULE_REPLAY")
                                  ? settings.diagnostic_view : 0);
    }
    // A file may name one half of the list: the other is off, as the list starts.
    set_display_samples(settings.multisampling, settings.sample_shading);
    if (!env_override_present("PSX_TEXTURE_FILTER") && !env_override_present("PSX_TEXTURE_LOD") && !env_override_present("PSX_ANISO"))
        set_texture_filtering(stored(settings, *find_option("disruptor.texture_filtering")));
    (void)disruptor_far_rendering_set_preset(stored(settings, *find_option("disruptor.draw_distance")));
    disruptor_far_rendering_force_from_environment();
    disruptor_far_rendering_set_fog_exponent(1);
    // Downscale averaging and edge smoothing are withdrawn for now: off whatever an older file says.
    gl_renderer_set_downscale_averaging(0);
    gl_renderer_set_edge_smoothing(0);
    gl_renderer_set_ssao_shape(
        !env_override_present("PSX_GL_SSAO_RADIUS")
            ? static_cast<float>(settings.occlusion_reach) : -1.0f,
        !env_override_present("PSX_GL_SSAO_STRENGTH")
            ? settings.occlusion_strength / 100.0f : -1.0f);
    if ((!replay || settings.has_gap_filling) && !env_override_present("PSX_GL_CRACK_FILL") && !env_override_present("PSX_GL_GROWN_UNDER"))
        gl_renderer_set_gap_fill(!replay || settings.gap_filling);
    if ((!replay || settings.has_depth_sorted_world) && !env_override_present("PSX_GL_WORLD_DEPTH"))
        gl_renderer_set_world_depth(!replay || settings.depth_sorted_world);
    if (settings.has_facing_sprites) gpu_facing_sprites_set(settings.facing_sprites ? 1 : 0);
    if (settings.has_sprite_depth_read) gl_renderer_set_sprite_depth_read(settings.sprite_depth_read ? 1 : 0);
    disruptor::gamepad::apply_settings(settings);
    // The renderer reads the PSX_DDGI variables at its first update, after this: they still win.
    apply_sun(settings);
    apply_lighting(settings);
    disruptor_field_of_view_set(settings.field_of_view);
    disruptor_camera_projection_set(settings::camera_projection_for(settings, settings::camera_replay_override()));
    // The session's start switched it off after the mouse module read its variable, so the variable is applied here too.
    if (const char *forced = std::getenv("PSX_DISRUPTOR_HIGH_PRECISION_CAMERA"))
        apply_smooth_turn(forced[0] != '\0' && forced[0] != '0');
    else if (replay)
        apply_smooth_turn(stored(settings, *find_option("disruptor.high_precision_camera")) != 0);
    else
        apply_smooth_turn(true);
}

void apply_pending_preferences() {
    const auto &pending = g_preferences.pending;
    if (changed("disruptor.mouse_aim"))
        disruptor_mouse_aim_set_enabled(pending.mouse_aim ? 1 : 0);
    if (changed("disruptor.modern_controls"))
        set_modern_controls_live(pending.modern_controls);
    if (changed("disruptor.selection_wheels"))
        disruptor_selection_wheels_set_enabled(pending.selection_wheels);
    if (changed("disruptor.number_keys"))
        disruptor_number_keys_set_enabled(pending.number_keys);
    if (changed("disruptor.hide_mouse_cursor")) disruptor_mouse_cursor_set_hidden(pending.hide_mouse_cursor);
    if (changed("disruptor.auto_switch_weapons"))
        disruptor_auto_switch_weapons_set_enabled(pending.auto_switch_weapons);
    if (changed("disruptor.mouse_wheel_switching"))
        disruptor_mouse_wheel_switching_set_enabled(pending.mouse_wheel_switching);
    if (changed("disruptor.psionic_keys_use"))
        disruptor_psionic_keys_use_set_enabled(pending.psionic_keys_use);
    if (changed("disruptor.movie_filter"))
        disruptor_smooth_movies_set_enabled(stored(pending, *find_option("disruptor.movie_filter")) != 0);
    if (changed("disruptor.movie_fill"))
        disruptor_movie_fill_set_enabled(pending.movie_fill);
    if (changed("disruptor.horizontal_sensitivity"))
        (void)disruptor_mouse_set_horizontal_sensitivity(
            pending.horizontal_sensitivity);
    if (changed("disruptor.invert_horizontal"))
        disruptor_mouse_set_invert_horizontal(
            pending.invert_horizontal ? 1 : 0);
    if (changed("disruptor.vertical_look"))
        disruptor_mouse_set_vertical_look_enabled(
            pending.vertical_look ? 1 : 0);
    if (changed("disruptor.vertical_sensitivity"))
        (void)disruptor_mouse_set_vertical_sensitivity(
            pending.vertical_sensitivity);
    if (changed("disruptor.invert_vertical"))
        disruptor_mouse_set_invert_vertical(
            pending.invert_vertical ? 1 : 0);
    if (changed("disruptor.auto_aim")) disruptor_mouse_set_auto_aim(pending.auto_aim ? 1 : 0);
    if (changed("disruptor.crosshair")) disruptor_mouse_set_crosshair(pending.crosshair ? 1 : 0);
    if (changed("disruptor.crosshair_shape") || changed("disruptor.crosshair_size") || changed("disruptor.crosshair_colour") ||
        changed("disruptor.crosshair_opacity"))
        set_crosshair_style(pending.crosshair_shape, pending.crosshair_size, pending.crosshair_colour, pending.crosshair_opacity);
    if (changed("disruptor.impact_indicator")) impact_indicator::set_enabled(pending.impact_indicator);
    if (changed("disruptor.impact_size") || changed("disruptor.impact_colour") || changed("disruptor.impact_opacity"))
        set_impact_style(pending.impact_size, pending.impact_colour, pending.impact_opacity);
    if (changed("disruptor.separate_vertical_speed"))
        disruptor_mouse_set_vertical_follows_horizontal(
            pending.separate_vertical_speed ? 0 : 1);
    if (changed("controller.deadzone")) psx_input_set_deadzone(pending.deadzone);
    disruptor::sticks::Tuning sticks = disruptor::sticks::tuning();
    if (changed("disruptor.stick_layout")) sticks.layout = static_cast<disruptor::sticks::Layout>(pending.stick_layout);
    if (changed("disruptor.look_speed")) sticks.look_speed = pending.look_speed;
    if (changed("disruptor.look_deadzone")) sticks.look_deadzone = pending.look_deadzone;
    if (changed("disruptor.invert_look")) sticks.invert_look = pending.invert_look;
    if (changed("disruptor.analog_movement")) sticks.analog_movement = pending.analog_movement;
    if (changed("disruptor.vibration")) sticks.vibration = pending.vibration;
    disruptor::sticks::tune(sticks);
    if (changed("video.vsync"))
        (void)psx_host_video_set_vsync(pending.vsync);
    if (changed("video.aspect_ratio")) {
        if (pending.adaptive_view)
            (void)psx_host_video_set_adaptive_view(1);
        else
            (void)psx_host_video_set_display_aspect(
                pending.aspect_num, pending.aspect_den);
    }
    if (changed("video.supersampling"))
        (void)disruptor_adaptive_resolution_set_scale(pending.supersampling);
    if (changed("disruptor.dynamic_resolution"))
        disruptor_adaptive_resolution_set_enabled(pending.dynamic_resolution ? 1 : 0);
    if (changed("disruptor.resolution"))
        (void)apply_resolution(pending.resolution);
    if (changed("video.fullscreen"))
        g_menu.fullscreen_apply_failed =
            psx_host_video_set_fullscreen_mode(pending.fullscreen) == 0;
    if (changed("audio.master_volume"))
        (void)psx_host_audio_set_master_volume(pending.master_volume);
    if (changed("disruptor.music_volume"))
        retail_options::set(retail_options::Control::music, pending.music_volume);
    if (changed("disruptor.sound_volume"))
        retail_options::set(retail_options::Control::sound, pending.sound_volume);
    if (changed("disruptor.camera_sway"))
        retail_options::set(retail_options::Control::sway, pending.camera_sway);
    if (changed("audio.muted"))
        (void)psx_host_audio_set_muted(pending.audio_muted ? 1 : 0);
    if (changed("disruptor.mute_in_background"))
        (void)psx_host_audio_set_mute_in_background(pending.mute_in_background ? 1 : 0);
    if (changed("disruptor.achievements"))
        disruptor_achievements_configure(pending.achievements ? 1 : 0);
    if (changed("disruptor.achievements_encore") || changed("disruptor.achievements_unofficial") ||
        changed("disruptor.achievements_popups") || changed("disruptor.achievements_popup_time") ||
        changed("disruptor.achievements_corner") || changed("disruptor.achievements_progress") ||
        changed("disruptor.achievements_sound"))
        disruptor::achievements::configure(pending);
    if (changed("disruptor.bass_cut"))
        disruptor_bass_cut_set(stored(pending, *find_option("disruptor.bass_cut")));
    if (changed("disruptor.hud_scale"))
        gpu_ws_set_hud_scale(pending.hud_scale);
    if (changed("disruptor.frame_unlock"))
        disruptor_frame_rate_set_unlocked(pending.frame_unlock ? 1 : 0);
    if (changed("disruptor.skip_intro"))
        disruptor_intro_skip_set_enabled(pending.skip_intro ? 1 : 0);
    if (changed("disruptor.ambient_occlusion"))
        gl_renderer_set_ssao(pending.ambient_occlusion ? 1 : 0);
    if (changed("disruptor.occlusion_reach") ||
        changed("disruptor.occlusion_strength"))
        gl_renderer_set_ssao_shape(static_cast<float>(pending.occlusion_reach), pending.occlusion_strength / 100.0f);
    if (changed("disruptor.multisampling")) {
        set_display_samples(pending.multisampling, pending.sample_shading);
    }
    if (changed("disruptor.texture_filtering"))
        set_texture_filtering(stored(pending, *find_option("disruptor.texture_filtering")));
    if (changed("disruptor.field_of_view"))
        disruptor_field_of_view_set(pending.field_of_view);
    if (changed("disruptor.draw_distance"))
        (void)disruptor_far_rendering_set_preset(stored(pending, *find_option("disruptor.draw_distance")));
    if (changed("disruptor.detailed_logging"))
        disruptor_diagnostics_set_detailed(pending.detailed_logging ? 1 : 0);
    if (changed("disruptor.facing_sprites"))
        gpu_facing_sprites_set(pending.facing_sprites ? 1 : 0);
    if (changed("disruptor.probe_lighting") || changed("disruptor.dynamic_shadows") || changed("disruptor.shot_lights") ||
        changed("disruptor.sun_lighting") || changed("disruptor.air_light") ||
        changed("disruptor.air_open") ||
        changed("disruptor.air_haze") || changed("disruptor.air_sun") || changed("disruptor.air_lamps") ||
        changed("disruptor.air_shots"))
        apply_lighting(pending);
    if (kDeveloperBuild)
        for (const auto& [mission, offset] : pending.sky_light_offsets)
            apply_mission_sun(mission, offset);
    if (g_preferences.diagnostic_view_changed)
        apply_diagnostic_view(pending.diagnostic_view);
#ifndef PSX_DISABLE_FRAME_INTERPOLATION
    if (changed("video.frame_interpolation"))
        (void)disruptor_present_rate_enable(pending.frame_interpolation ? 1 : 0);
    if (changed("video.frame_interpolation_fps"))
        (void)disruptor_present_rate_apply(pending.frame_interpolation_fps);
#endif
}

}  // namespace

void apply_pc_changes() {
    auto pending = settings::with_defaults(g_preferences.pending);
    std::swap(pending, g_preferences.pending);
    apply_pending_preferences();
    std::swap(pending, g_preferences.pending);
}

void load_preferences_for_session() {
    const bool replay = env_override_present("PSX_DISRUPTOR_CAPSULE_REPLAY");
    const char *path = psx_host_user_settings_path();
    if (!path || !path[0]) {
        retail_options::configure({}, replay);
        gl_renderer_set_smooth_fade(1);
        g_preferences.loaded = false;
        g_preferences.status = "Runtime settings path is unavailable";
        return;
    }
    const std::string_view text(path);
    g_preferences.path = fs::path(std::u8string(text.begin(), text.end()));
    PSXRecompV4::UserSettings settings =
        PSXRecompV4::load_user_settings(g_preferences.path);
    retail_options::configure(settings, replay);
    if (!replay || !settings.has_smooth_fade) {
        settings.has_smooth_fade = true;
        settings.smooth_fade = true;
    }
    gl_renderer_set_smooth_fade(settings.smooth_fade);
    if (settings.parse_error) {
        g_preferences.loaded = false;
        g_preferences.status =
            "settings.toml is invalid; saved menu values were not applied";
        std::printf("disruptor: settings at start: the settings file is invalid and was not applied\n");
        return;
    }
    auto menu_settings = settings;
    merge_dirty_preferences(menu_settings);
    // This map is also the list of mission offsets that still need writing.
    menu_settings.sky_light_offsets = std::move(g_preferences.pending.sky_light_offsets);
    g_preferences.pending = std::move(menu_settings);
    std::printf("disruptor: settings at start: %s\n", disruptor::settings::describe(settings, lighting_replay()).c_str());
    apply_saved_preferences(disruptor::settings::with_defaults(settings, disruptor::settings::camera_replay_override()));
    apply_pending_preferences();
#ifndef PSX_DISABLE_FRAME_INTERPOLATION
    /* The framework turns saved in-between frames off at its start, before exact geometry is switched on above. */
    const char *asked = std::getenv("PSX_FRAME_INTERPOLATION");
    if (asked ? std::atoi(asked) != 0 : settings.has_frame_interpolation && settings.frame_interpolation)
        (void)disruptor_present_rate_enable(1);
#endif
    /* A capsule recorded later copies the file: a layer left there by the last session must not go into it. */
    if (settings.has_diagnostic_view && settings.diagnostic_view != 0 && !env_override_present("PSX_DISRUPTOR_CAPSULE_REPLAY")) {
        mark_diagnostic_view(0);
        (void)flush_preferences();
    }
    g_preferences.loaded = true;
    if (!g_preferences.save_failed)
        g_preferences.status = "Settings loaded";
}

}  // namespace disruptor::menu
