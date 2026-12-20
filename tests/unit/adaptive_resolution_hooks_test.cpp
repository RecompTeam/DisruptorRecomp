#include "game/render/adaptive_resolution.h"
#include "game/input/menu_rows.h"

#include <cstdarg>
#include <cstdint>
#include <iostream>

namespace {

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL: " << message << '\n';
}

void (*g_frame_hook)(void) = nullptr;
double g_now = 100.0, g_busy_ms = 0.0, g_weight = 1.0, g_step_seconds = 0.0;
int g_scale = 3, g_sets = 0, g_refuse = 0, g_busy_wanted = 0;
std::uint8_t g_scene = 0;
int g_timing_complete = 1;

constexpr double kPeriod = 1.0 / 59.94;

double clock_now() { return g_now; }

/* A scene whose GPU time grows with the pixels: 33 ms at 3x, 18 ms at 2x, 9 ms at 1x, times the weight; a frame lasts
 * at least the period. */
void frames(int count) {
    for (int i = 0; i < count; ++i) {
        const double busy = g_weight * (6.0 + 3.0 * g_scale * g_scale) / 1000.0;
        g_now += busy > kPeriod ? busy : kPeriod;
        g_busy_ms += busy * 1000.0;
        g_frame_hook();
    }
}

/* Frames whose GPU time is all their length, alternating between two lengths at 3x that shrink with the pixels. */
void alternating(int count, double first, double second) {
    for (int i = 0; i < count; ++i) {
        const double busy = (i % 2 ? second : first) * (6.0 + 3.0 * g_scale * g_scale) / 33.0;
        g_now += busy;
        g_busy_ms += busy * 1000.0;
        g_frame_hook();
    }
}

/* The guest held up for `seconds` while the GPU worked through `busy` of queued frames. */
void stall(double seconds, double busy) {
    g_now += seconds;
    g_busy_ms += busy * 1000.0;
    g_frame_hook();
}

} // namespace

extern "C" {
void mod_register_frame_hook(void (*hook)(void)) { g_frame_hook = hook; }
void gl_renderer_gpu_busy_enable(int enabled) { g_busy_wanted = enabled; }
double gl_renderer_gpu_busy_ms(int *complete) {
    *complete = g_timing_complete;
    return g_busy_ms;
}
std::uint8_t psx_mod_read_byte(std::uint32_t) { return g_scene; }
int disruptor_weapon_list_visible(void) { return 0; }
int gpu_ws_displayed_flat(void) { return 0; }
int gpu_ws_displayed_menu(void) { return 0; }
uint32_t psx_host_ui_gl_flags(void) { return 0; }
int psx_netplay_active(void) { return 0; }
int psx_host_video_get_internal_scale(void) { return g_scale; }
int psx_host_video_set_internal_scale(int scale) {
    ++g_sets;
    if (g_refuse) return 0;
    g_scale = scale;
    g_now += g_step_seconds;
    return 1;
}
void disruptor_diagnostics_note(const char *, ...) {}
}

int main() {
    disruptor_adaptive_resolution_set_clock(clock_now);
    expect(g_frame_hook != nullptr, "the module puts its frame hook in");

    expect(disruptor_adaptive_resolution_set_scale(3) == 1 && g_scale == 3, "the player's scale is applied");
    disruptor_adaptive_resolution_set_enabled(1);
    expect(g_busy_wanted == 1, "turning it on asks the renderer for its GPU time");
    frames(900);
    expect(g_scale < 3, "a GPU over its frame for fifteen seconds lowers the scale");
    expect(disruptor_adaptive_resolution_scale() == 3, "the menu keeps showing and saving the player's scale");
    const int scale_before_missing_samples = g_scale;
    g_timing_complete = 0;
    for (int i = 0; i < 480; ++i) stall(kPeriod, 0.0);
    expect(g_scale == scale_before_missing_samples, "a missing GPU timestamp does not let the resolution rise");
    for (int i = 0; i < 480; ++i) {
        g_timing_complete = i % 10 == 0;
        stall(kPeriod, g_timing_complete ? 0.014 : 0.0);
    }
    expect(g_scale == scale_before_missing_samples, "sparse GPU timing does not count toward a higher resolution");
    g_timing_complete = 0;
    for (int i = 0; i < 480; ++i) stall(kPeriod, 0.004);
    expect(g_scale == scale_before_missing_samples, "a positive but incomplete GPU reading cannot raise the resolution");
    g_timing_complete = 1;
    g_weight = 0.2;
    g_scene = disruptor::menu_rows::kPaused;
    frames(480);
    expect(g_scale == scale_before_missing_samples, "the original pause holds the scale of the retained world");
    g_scene = 0;
    frames(900);
    expect(g_scale == 3, "fresh GPU time with headroom lets the resolution rise again");
    g_weight = 1.0;

    disruptor_adaptive_resolution_set_enabled(0);
    expect(g_scale == 3 && g_busy_wanted == 0, "turning it off draws at the player's scale again and stops the timing");

    disruptor_adaptive_resolution_set_enabled(1);
    frames(900);
    const int lowered = g_scale;
    g_refuse = 1;
    disruptor_adaptive_resolution_set_enabled(0);
    expect(g_scale == lowered && disruptor_adaptive_resolution_scale() == 3,
           "a refused way back leaves the drawn scale where it was and the player's scale as asked");
    g_refuse = 0;
    g_scale = 3;

    disruptor_adaptive_resolution_set_enabled(1);
    g_refuse = 1;
    const int before = g_sets;
    const double began = g_now;
    frames(900);
    expect(g_scale == 3 && g_sets - before >= 2 && g_sets - before <= static_cast<int>((g_now - began) / 10.0) + 1,
           "a refused step is asked again once a 10 s hold is over, not every frame");
    g_refuse = 0;
    disruptor_adaptive_resolution_set_enabled(0);

    g_weight = 3.0;
    disruptor_adaptive_resolution_set_enabled(1);
    frames(300);
    expect(g_scale < 3, "a GPU at 10 FPS, every frame longer than the controller's gap, still lowers the scale");
    disruptor_adaptive_resolution_set_enabled(0);

    g_weight = 1.0;
    g_step_seconds = 0.040;
    disruptor_adaptive_resolution_set_enabled(1);
    frames(900);
    const int heavy = g_scale;
    g_weight = 0.2;
    frames(3000);
    expect(heavy < 3 && g_scale == 3, "steps of 40 ms, longer than a frame, still let a lighter scene climb back to 3x");
    disruptor_adaptive_resolution_set_enabled(0);
    g_step_seconds = 0.0;

    g_weight = 0.2;
    disruptor_adaptive_resolution_set_enabled(1);
    for (int i = 0; i < 40; ++i) {
        frames(30);
        stall(0.35, 0.30);
    }
    expect(g_scale == 3, "lone stalls, each draining 300 ms of queued frames, are pauses and leave a light scene at 3x");
    disruptor_adaptive_resolution_set_enabled(0);

    g_weight = 3.0;
    disruptor_adaptive_resolution_set_enabled(1);
    frames(5);
    disruptor_adaptive_resolution_set_enabled(0);
    disruptor_adaptive_resolution_set_enabled(1);
    g_weight = 0.2;
    frames(1);
    stall(10.0, 9.0);
    stall(10.0, 9.0);
    frames(120);
    expect(g_scale == 3, "after a restart the first stall is a pause: no slow frame from before carries over");
    disruptor_adaptive_resolution_set_enabled(0);

    disruptor_adaptive_resolution_set_enabled(1);
    frames(1);
    alternating(300, 0.060, 0.090);
    expect(g_scale < 3, "frames of 60 and 90 ms, around the gap, all GPU time, still lower the scale");
    disruptor_adaptive_resolution_set_enabled(0);
    g_weight = 1.0;

    expect(disruptor_adaptive_resolution_set_scale(1), "select Native");
    disruptor_adaptive_resolution_set_enabled(1);
    frames(60);
    expect(!g_busy_wanted, "a Native ceiling never needs GPU timestamps");
    g_refuse = 1;
    expect(!disruptor_adaptive_resolution_set_scale(3) && !g_busy_wanted, "a refused ceiling keeps timing off");
    g_refuse = 0;
    expect(disruptor_adaptive_resolution_set_scale(3) && g_busy_wanted, "a higher ceiling starts timing");
    expect(disruptor_adaptive_resolution_set_scale(1) && !g_busy_wanted, "returning to Native stops timing");
    disruptor_adaptive_resolution_set_enabled(0);

    if (g_failures) return 1;
    std::cout << "adaptive resolution hooks: PASS\n";
    return 0;
}
