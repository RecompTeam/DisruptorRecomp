#include "game/ui/menu/menu.h"

namespace disruptor::menu {
namespace {
const ImVec4 kExperimental(1.0f, 0.73f, 0.25f, 1.0f);

// Applied at once, saved as the renderer took it when the menu closes.
void set_switch(void (*apply)(int), bool value) {
    apply(value ? 1 : 0);
    mark_lighting();
}

void set_amount(void (*apply)(float), int percent) {
    apply(percent / 100.0f);
    mark_lighting();
}

int percent(float amount) { return static_cast<int>(std::lround(amount * 100.0f)); }

void draw_lighting() {
    bool lamps = gl_renderer_ddgi_lamps() != 0;
    const bool lamps_apply = applies("disruptor.shot_lights");
    if (!lamps_apply) ImGui::BeginDisabled();
    if (option_toggle("disruptor.shot_lights", &lamps)) set_switch([](int enabled) {
        gl_renderer_set_ddgi_lamps(enabled);
        gl_renderer_set_ddgi(enabled);
    }, lamps);
    if (!lamps_apply) ImGui::EndDisabled();
    draw_status_badge("EXPERIMENTAL", kExperimental);

    bool shadows = gl_renderer_ddgi_shadows() != 0;
    const bool shadows_apply = applies("disruptor.dynamic_shadows");
    if (!shadows_apply) ImGui::BeginDisabled();
    if (option_toggle("disruptor.dynamic_shadows", &shadows)) set_switch([](int enabled) {
        gl_renderer_set_ddgi_shadows(enabled);
        gl_renderer_set_ddgi_sun(enabled);
    }, shadows);
    if (!shadows_apply) ImGui::EndDisabled();
    draw_status_badge("EXPERIMENTAL", kExperimental);

#if DISRUPTOR_DEV_TOOLS
    float place[4];
    const int mission = gl_renderer_ddgi_sun_get(place);
    if (shadows && mission >= DISRUPTOR_FIRST_MISSION && mission <= DISRUPTOR_LAST_MISSION) {
        ImGui::Indent();
        ImGui::TextDisabled("Mission %d", mission);
        int amounts[2] = {static_cast<int>(std::lround(place[0])), static_cast<int>(std::lround(place[1]))};
        const bool placement_applies = applies("disruptor.sun_turn") && applies("disruptor.sun_raise");
        if (!placement_applies) ImGui::BeginDisabled();
        ImGui::SetNextItemWidth(260.0f);
        const bool direction_moved = option_slider("disruptor.sun_turn", &amounts[0]);
        ImGui::SetNextItemWidth(260.0f);
        const bool height_moved = option_slider("disruptor.sun_raise", &amounts[1]);
        if (!placement_applies) ImGui::EndDisabled();
        if (direction_moved || height_moved) {
            const float sun_now[4] = {static_cast<float>(amounts[0]), static_cast<float>(amounts[1]), place[2], place[3]};
            gl_renderer_ddgi_sun_set_mission(mission, sun_now);
            mark_sun(mission, amounts);
        }
        ImGui::Unindent();
    }
#endif
    if constexpr (settings::kAirLightControlsVisible) {
        bool air = gl_renderer_ddgi_air() != 0;
        const bool air_applies = applies("disruptor.air_light");
        if (!air_applies) ImGui::BeginDisabled();
        if (option_toggle("disruptor.air_light", &air)) set_switch(gl_renderer_set_ddgi_air, air);
        if (!air_applies) ImGui::EndDisabled();
        draw_status_badge("EXPERIMENTAL", kExperimental);
        ImGui::Indent();
        bool open_haze = gl_renderer_ddgi_air_open() != 0;
        const bool open_applies = applies("disruptor.air_open");
        if (!open_applies) ImGui::BeginDisabled();
        if (option_toggle("disruptor.air_open", &open_haze)) set_switch(gl_renderer_set_ddgi_air_open, open_haze);
        if (!open_applies) ImGui::EndDisabled();
        const bool air_amounts_apply = applies("disruptor.air_haze") && applies("disruptor.air_sun") && applies("disruptor.air_lamps") &&
                                       applies("disruptor.air_shots");
        if (!air_amounts_apply) ImGui::BeginDisabled();
        int haze = percent(gl_renderer_ddgi_air_haze());
        ImGui::SetNextItemWidth(260.0f);
        if (option_slider("disruptor.air_haze", &haze)) set_amount(gl_renderer_set_ddgi_air_haze, haze);
        int beams = percent(gl_renderer_ddgi_air_sun());
        ImGui::SetNextItemWidth(260.0f);
        if (option_slider("disruptor.air_sun", &beams)) set_amount(gl_renderer_set_ddgi_air_sun, beams);
        int lamp_glow = percent(gl_renderer_ddgi_air_lamps());
        ImGui::SetNextItemWidth(260.0f);
        if (option_slider("disruptor.air_lamps", &lamp_glow)) set_amount(gl_renderer_set_ddgi_air_lamps, lamp_glow);
        int shot_glow = percent(gl_renderer_ddgi_air_shots());
        ImGui::SetNextItemWidth(260.0f);
        if (option_slider("disruptor.air_shots", &shot_glow)) set_amount(gl_renderer_set_ddgi_air_shots, shot_glow);
        if (!air_amounts_apply) ImGui::EndDisabled();
        ImGui::Unindent();
    }
#if DISRUPTOR_DEV_TOOLS
    if (shadows || lamps) {
        bool alone = gl_renderer_ddgi_lamp_view() != 0;
        if (ImGui::Checkbox("Shadows and light alone", &alone)) gl_renderer_set_ddgi_lamp_view(alone ? 1 : 0);
        ImGui::TextDisabled("Grey is no shadow, darker is shadow, colour is added light");
    }
#endif
}
}  // namespace

void draw_experimental_tab() {
    int fov_degrees = settings::field_of_view_degrees(disruptor_field_of_view_get());
    const bool fov_applies = applies("disruptor.field_of_view");
    if (!fov_applies) ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(260.0f);
    if (option_slider("disruptor.field_of_view", &fov_degrees)) {
        mark("disruptor.field_of_view", fov_degrees);
        disruptor_field_of_view_set(g_preferences.pending.field_of_view);
    }
    if (!fov_applies) ImGui::EndDisabled();
    ImGui::SeparatorText("Dynamic shadows and lighting");
    draw_lighting();
}

}  // namespace disruptor::menu
