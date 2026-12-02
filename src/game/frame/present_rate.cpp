/*
 * The menu controls for Disruptor's in-between frames: the switch and the rate.
 * Built only together with the frame interpolator.
 */

#include "game/frame/present_rate.h"

#include "game/ui/hint.h"

#include "host_ui.h"
#include "imgui.h"

#include <cstdint>
#include <cstdlib>

namespace {
bool runtime_rate_override_active() {
    const char *value = std::getenv("PSX_FRAME_INTERPOLATION_FPS");
    if (!value) return false;
    const int rate = std::atoi(value);
    // The framework retains a wider range for developer overrides.
    return rate == 0 || (rate >= kDisruptorPresentRateLowest && rate <= 1000);
}
}

int disruptor_present_rate_enable(int enabled) {
    int target = 0, blend = 0;
    psx_host_video_get_interpolation(nullptr, &target, &blend);
    return psx_host_video_set_interpolation(enabled ? 1 : 0, disruptor_present_rate_normalized(target), blend) != 0;
}

int disruptor_present_rate_switch(const char *label, const char *hint, int available, int *enabled) {
    int on = 0, changed = 0;
    psx_host_video_get_interpolation(&on, nullptr, nullptr);
    bool checked = on != 0;
    const bool locked = !available && !checked;
    if (locked) ImGui::BeginDisabled();
    const bool clicked = ImGui::Checkbox(label, &checked);
    disruptor::ui::hint(hint);
    if (clicked && disruptor_present_rate_enable(checked ? 1 : 0)) {
        if (enabled) *enabled = checked ? 1 : 0;
        changed = 1;
    }
    if (locked) ImGui::EndDisabled();
    if (locked) ImGui::TextDisabled("Enable exact geometry before in-between frames");
    return changed;
}

int disruptor_present_rate_apply(int frames_per_second) {
    int enabled = 0, blend = 0;
    psx_host_video_get_interpolation(&enabled, nullptr, &blend);
    /* The rate never switches in-between frames on: that is the switch's business. */
    return enabled && disruptor_present_rate_accepted(frames_per_second) && psx_host_video_set_interpolation(1, frames_per_second, blend) != 0;
}

int disruptor_present_rate_control(const char *label, const char *hint, int *accepted) {
    int enabled = 0, target = 0, changed = 0;
    psx_host_video_get_interpolation(&enabled, &target, nullptr);
    const int top = kDisruptorPresentRateHighest;
    int shown = disruptor_present_rate_shown(target, top);
    if (!enabled) ImGui::BeginDisabled();
    ImGui::SetNextItemWidth(260.0f);
    const bool moved = ImGui::SliderInt(label, &shown, kDisruptorPresentRateLowest, top, "%d FPS",
                                        ImGuiSliderFlags_AlwaysClamp);
    disruptor::ui::hint(hint);
    if (moved && disruptor_present_rate_apply(shown)) {
        if (accepted) *accepted = shown;
        changed = 1;
    }
    if (!enabled) ImGui::EndDisabled();
    if (!enabled)
        ImGui::TextDisabled("In-between frames are off");
    else if (runtime_rate_override_active())
        ImGui::TextDisabled(
            "Pictures shown per second\nApplied now and saved, but "
            "PSX_FRAME_INTERPOLATION_FPS of the launcher replaces it at the next start");
    else
        ImGui::TextDisabled(
            "Pictures shown per second\nMaximum 320 FPS\nApplied now and saved");
    return changed;
}
