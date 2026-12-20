#include "host_ui_flags.h"

#include <cstdint>
#include <iostream>

namespace {

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (condition) return;
    ++g_failures;
    std::cerr << "FAIL: " << message << '\n';
}

constexpr std::uint32_t kCapture =
    PSX_HOST_UI_CAPTURE_KEYBOARD | PSX_HOST_UI_CAPTURE_MOUSE | PSX_HOST_UI_CAPTURE_GAMEPAD;

}  // namespace

int main() {
    constexpr std::uint32_t kCard = PSX_HOST_UI_VISIBLE | PSX_HOST_UI_LAYER;
    expect(!psx_host_ui_stops_interpolation(kCard) && psx_host_ui_in_layer(kCard),
           "a card that only shows goes into the layer and leaves the interpolation running");
    expect(psx_host_ui_stops_interpolation(kCapture | PSX_HOST_UI_VISIBLE) &&
               !psx_host_ui_in_layer(kCapture | PSX_HOST_UI_VISIBLE),
           "the open menu stops the interpolation and is drawn before the swap");
    expect(psx_host_ui_stops_interpolation(PSX_HOST_UI_VISIBLE) && !psx_host_ui_in_layer(PSX_HOST_UI_VISIBLE),
           "visible UI that names no layer stops it, as before the layer");
    expect(psx_host_ui_stops_interpolation(kCard | PSX_HOST_UI_SUSPEND_INTERPOLATION) &&
               !psx_host_ui_in_layer(kCard | PSX_HOST_UI_SUSPEND_INTERPOLATION),
           "a provider's suspension wins over its layer");
    expect(!psx_host_ui_stops_interpolation(0u) && !psx_host_ui_in_layer(0u), "no UI, nothing to do");
    expect(!psx_host_ui_stops_interpolation(PSX_HOST_UI_LAYER) && !psx_host_ui_in_layer(PSX_HOST_UI_LAYER),
           "a layer with nothing visible draws nothing");

    expect(psx_host_ui_allows_render_thread(0u) && psx_host_ui_allows_render_thread(kCard | PSX_HOST_UI_APART),
           "no UI, or a layer drawn apart, leaves the frame to the render thread");
    expect(!psx_host_ui_allows_render_thread(kCard) &&
               !psx_host_ui_allows_render_thread(kCapture | PSX_HOST_UI_VISIBLE | PSX_HOST_UI_APART) &&
               !psx_host_ui_allows_render_thread(kCard | PSX_HOST_UI_APART | PSX_HOST_UI_SUSPEND_INTERPOLATION),
           "a layer not drawn apart, an open menu or a suspension keep the frame on the emulation thread");

    constexpr auto paused = kCard | PSX_HOST_UI_PAUSED_WORLD;
    expect(psx_host_ui_allows_scene_thread(paused) && psx_host_ui_allows_scene_thread(paused | kCapture) &&
               !psx_host_ui_allows_render_thread(paused) && !psx_host_ui_allows_render_thread(paused | kCapture),
           "pause and options may queue the world but require a prepared UI");
    expect(!psx_host_ui_allows_scene_thread(kCard) &&
               !psx_host_ui_allows_scene_thread(paused | PSX_HOST_UI_SUSPEND_INTERPOLATION),
           "other overlays and suspended layers retain the context");

    for (std::uint32_t flags = 0; flags < 256u; ++flags) {
        const bool visible = (flags & PSX_HOST_UI_VISIBLE) != 0;
        const bool stops = psx_host_ui_stops_interpolation(flags) != 0;
        const bool layer = psx_host_ui_in_layer(flags) != 0;
        expect(!(stops && layer), "the layer is only drawn while the interpolation runs");
        expect(!visible || stops || layer, "visible UI is drawn one way or the other");
        expect(stops == (psx_host_ui_stops_interpolation(flags & ~kCapture) != 0) &&
                   layer == (psx_host_ui_in_layer(flags & ~kCapture) != 0),
               "capturing input changes neither");
        if ((flags & PSX_HOST_UI_SUSPEND_INTERPOLATION) != 0) expect(stops, "asked to stop, it stops");
        expect(!psx_host_ui_allows_render_thread(flags) || !visible || layer,
               "UI the render thread may draw is always the layer's");
    }

    if (g_failures != 0) return 1;
    std::cout << "host UI flags tests passed\n";
    return 0;
}
