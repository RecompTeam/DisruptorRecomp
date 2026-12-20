#ifndef PSX_HOST_UI_FLAGS_H
#define PSX_HOST_UI_FLAGS_H

/* The host UI provider's flags (host_ui.h), and what they make of the frame interpolation. */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum PsxHostUiFlags {
    /* Suppress the polled host input before it reaches SIO or a game mod. */
    PSX_HOST_UI_CAPTURE_KEYBOARD = 1u << 0,
    PSX_HOST_UI_CAPTURE_MOUSE    = 1u << 1,
    PSX_HOST_UI_CAPTURE_GAMEPAD  = 1u << 2,

    /* Stop high-refresh interpolation while the UI is open, so render_gl runs on the emulation thread's GL context. */
    PSX_HOST_UI_SUSPEND_INTERPOLATION = 1u << 3,

    /* The provider has visible GL output: defeats unchanged-frame and display-disabled present elision. */
    PSX_HOST_UI_VISIBLE = 1u << 4,

    /* The visible output only shows: render_gl draws it into a layer laid over each interpolated picture, so the
     * interpolation keeps running. Without interpolation it is drawn before SwapWindow as any other. */
    PSX_HOST_UI_LAYER = 1u << 5,

    /* The layer's output may be drawn on the render thread: render_gl then draws only what the provider last took on
     * the emulation thread when it answered the flags, and psx_host_ui_render_apart() tells it which thread it is on. */
    PSX_HOST_UI_APART = 1u << 6,

    /* The game can prepare this paused world's UI before queuing its present. */
    PSX_HOST_UI_PAUSED_WORLD = 1u << 7,
};

/* Whether the UI stops the interpolation: asked to, or visible outside the layer, since render_gl needs the main context. */
static inline int psx_host_ui_stops_interpolation(uint32_t flags) {
    return (flags & PSX_HOST_UI_SUSPEND_INTERPOLATION) != 0 ||
           (flags & (PSX_HOST_UI_VISIBLE | PSX_HOST_UI_LAYER)) == PSX_HOST_UI_VISIBLE;
}

/* Whether the UI is drawn into the layer over interpolated pictures. */
static inline int psx_host_ui_in_layer(uint32_t flags) {
    return !psx_host_ui_stops_interpolation(flags) && (flags & PSX_HOST_UI_VISIBLE) != 0;
}

/* Whether a frame with this UI may be drawn on the render thread: nothing visible, or a layer drawn apart. */
static inline int psx_host_ui_allows_render_thread(uint32_t flags) {
    return (flags & PSX_HOST_UI_VISIBLE) == 0 ||
           (psx_host_ui_in_layer(flags) && (flags & (PSX_HOST_UI_APART | PSX_HOST_UI_PAUSED_WORLD)) == PSX_HOST_UI_APART);
}

static inline int psx_host_ui_allows_scene_thread(uint32_t flags) {
    return psx_host_ui_allows_render_thread(flags) ||
           (psx_host_ui_in_layer(flags) && (flags & PSX_HOST_UI_PAUSED_WORLD) != 0);
}

#ifdef __cplusplus
}
#endif

#endif
