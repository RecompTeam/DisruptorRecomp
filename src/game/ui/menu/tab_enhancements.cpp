#include "game/ui/menu/menu.h"

namespace disruptor::menu {

void draw_enhancements_tab() {
    ImGui::SeparatorText("Frame rate");
    bool unlocked = disruptor_frame_rate_unlocked() != 0;
    if (option_toggle("disruptor.frame_unlock", &unlocked)) {
        disruptor_frame_rate_set_unlocked(unlocked ? 1 : 0);
        mark_frame_unlock(unlocked);
    }
    draw_status_badge("LIVE", ImVec4(0.35f, 0.90f, 0.45f, 1.0f));
    DisruptorFrameRateWindow window{};
    if (disruptor_frame_rate_last_window(&window) && window.vblanks != 0u) {
        ImGui::TextDisabled(
            "Game frames: %.1f per second\nFrame work: %.2f VBlank average, "
            "%.2f peak, %u of %u frames over one VBlank",
            59.94 * window.frames / window.vblanks,
            window.average_work_permille / 1000.0,
            window.peak_work_permille / 1000.0,
            window.late_frames, window.frames);
    }

#ifndef PSX_DISABLE_FRAME_INTERPOLATION
    int present_enabled = 0;
    if (disruptor_present_rate_switch(
            find_option("video.frame_interpolation")->label,
            find_option("video.frame_interpolation")->hint,
            applies("video.frame_interpolation") ? 1 : 0,
            &present_enabled))
        mark_present_enabled(present_enabled != 0);
    ImGui::Indent();
    int present_rate = 0;
    if (disruptor_present_rate_control(
            find_option("video.frame_interpolation_fps")->label,
            find_option("video.frame_interpolation_fps")->hint, &present_rate))
        mark_present_rate(present_rate);
    ImGui::Unindent();
#endif

    ImGui::SeparatorText("Picture");
    settings::Settings running;
    running.camera_sway = retail_options::get(retail_options::Control::sway);
    const Option& camera_sway = *find_option("disruptor.camera_sway");
    int sway = camera_sway.get(running);
    ImGui::SetNextItemWidth(260.0f);
    if (option_list("disruptor.camera_sway", &sway)) {
        camera_sway.set(running, sway);
        retail_options::set(retail_options::Control::sway, running.camera_sway);
        mark("disruptor.camera_sway", sway);
    }

    int shape = disruptor_far_rendering_get_fog_exponent() - 1;
    const bool fog_applies = applies("disruptor.fog_shape");
    if (!fog_applies) ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(260.0f);
    if (option_list("disruptor.fog_shape", &shape)) {
        disruptor_far_rendering_set_fog_exponent(shape + 1);
        mark_fog_shape(shape);
    }
    if (!fog_applies) ImGui::EndDisabled();
    draw_status_badge("LIVE", ImVec4(0.35f, 0.90f, 0.45f, 1.0f));

    int distance = disruptor_far_rendering_get_preset();
    const bool netplay = disruptor_far_rendering_netplay_blocked() != 0;
    if (netplay) ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(260.0f);
    if (option_list("disruptor.draw_distance", &distance) &&
        disruptor_far_rendering_set_preset(distance) == DISRUPTOR_FAR_RENDERING_OK)
        mark_draw_distance(distance);
    if (netplay) ImGui::EndDisabled();
    draw_status_badge("LIVE", ImVec4(0.35f, 0.90f, 0.45f, 1.0f));
    if (netplay) ImGui::TextDisabled("Netplay keeps the original draw distance");

    const Option& antialiasing = *find_option("disruptor.multisampling");
    running.multisampling = gl_renderer_multisampling();
    running.sample_shading = gl_renderer_sample_shading() != 0;
    int level = antialiasing.get(running);
    const bool sampling_applies = applies("disruptor.multisampling");
    if (!sampling_applies) ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(260.0f);
    if (option_list("disruptor.multisampling", &level)) {
        antialiasing.set(running, level);
        gl_renderer_set_multisampling(running.multisampling);
        gl_renderer_set_sample_shading(running.sample_shading ? 1 : 0);
        mark_antialiasing(level);
    }
    if (!sampling_applies) ImGui::EndDisabled();
    draw_status_badge("LIVE", ImVec4(0.35f, 0.90f, 0.45f, 1.0f));

    int filtering = PSXRecompV4::disruptor_texture_filter_index(gr_texture_filter(), gl_renderer_texture_lod(),
                                                                gl_renderer_anisotropy());
    const bool filtering_applies = applies("disruptor.texture_filtering");
    if (!filtering_applies) ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(260.0f);
    if (option_list("disruptor.texture_filtering", &filtering)) {
        set_texture_filtering(filtering);
        mark_texture_filtering(filtering);
    }
    if (!filtering_applies) ImGui::EndDisabled();
    draw_status_badge("LIVE", ImVec4(0.35f, 0.90f, 0.45f, 1.0f));

    int skyboxes = settings::stored(g_preferences.pending, *find_option("disruptor.enhanced_skyboxes"));
    ImGui::SetNextItemWidth(260.0f);
    if (option_list("disruptor.enhanced_skyboxes", &skyboxes)) mark("disruptor.enhanced_skyboxes", skyboxes);
    draw_status_badge("RESTART", ImVec4(0.878f, 0.643f, 0.227f, 1.0f));

    bool facing = gpu_facing_sprites_enabled() != 0;
    const bool facing_applies = applies("disruptor.facing_sprites");
    if (!facing_applies) ImGui::BeginDisabled();
    if (option_toggle("disruptor.facing_sprites", &facing)) {
        gpu_facing_sprites_set(facing ? 1 : 0);
        mark_facing_sprites(facing);
    }
    if (!facing_applies) ImGui::EndDisabled();
    draw_status_badge("LIVE", ImVec4(0.35f, 0.90f, 0.45f, 1.0f));

    ImGui::SeparatorText("Shading");
    bool occlusion = gl_renderer_ssao() != 0;
    const bool occlusion_applies = applies("disruptor.ambient_occlusion");
    if (!occlusion_applies) ImGui::BeginDisabled();
    if (option_toggle("disruptor.ambient_occlusion", &occlusion)) {
        gl_renderer_set_ssao(occlusion ? 1 : 0);
        mark_occlusion(occlusion);
    }
    if (!occlusion_applies) ImGui::EndDisabled();
    draw_status_badge("LIVE", ImVec4(0.35f, 0.90f, 0.45f, 1.0f));
    ImGui::Indent();
    int reach = static_cast<int>(std::lround(gl_renderer_ssao_radius()));
    int strength = static_cast<int>(std::lround(gl_renderer_ssao_strength() * 100.0f));
    const bool shape_applies = applies("disruptor.occlusion_reach") &&
                               applies("disruptor.occlusion_strength");
    if (!shape_applies) ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(260.0f);
    const bool reach_moved = option_slider("disruptor.occlusion_reach", &reach);
    ImGui::SetNextItemWidth(260.0f);
    const bool strength_moved =
        option_slider("disruptor.occlusion_strength", &strength);
    if (!shape_applies) ImGui::EndDisabled();
    if (reach_moved || strength_moved) {
        gl_renderer_set_ssao_shape(static_cast<float>(reach), strength / 100.0f);
        mark_occlusion_shape(reach, strength);
    }
    ImGui::Unindent();

    ImGui::SeparatorText("Movies");
    int movie_filter = disruptor_smooth_movies_enabled() != 0 ? 1 : 0;
    ImGui::BeginDisabled(disruptor::movies::enabled());
    ImGui::SetNextItemWidth(260.0f);
    if (option_list("disruptor.movie_filter", &movie_filter)) {
        disruptor_smooth_movies_set_enabled(movie_filter);
        mark("disruptor.movie_filter", movie_filter);
    }
    ImGui::EndDisabled();
    bool movie_fill = disruptor_movie_fill_enabled() != 0;
    if (option_toggle("disruptor.movie_fill", &movie_fill)) {
        disruptor_movie_fill_set_enabled(movie_fill);
        mark("disruptor.movie_fill", movie_fill);
    }
    draw_status_badge("LIVE", ImVec4(0.35f, 0.90f, 0.45f, 1.0f));

    ImGui::SeparatorText("Startup");
    bool skip_intro = disruptor_intro_skip_enabled() != 0;
    if (option_toggle("disruptor.skip_intro", &skip_intro)) {
        disruptor_intro_skip_set_enabled(skip_intro ? 1 : 0);
        mark_skip_intro(skip_intro);
    }
    draw_status_badge("LIVE", ImVec4(0.35f, 0.90f, 0.45f, 1.0f));
}

}  // namespace disruptor::menu
