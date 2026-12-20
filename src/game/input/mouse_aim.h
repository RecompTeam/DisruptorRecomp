#ifndef DISRUPTOR_MOUSE_AIM_H
#define DISRUPTOR_MOUSE_AIM_H

#include <stdint.h>

/*
 * Live, host-side control settings for Disruptor.  These functions are safe
 * to call from the runtime thread after SDL has been initialised.  Boolean
 * values use 0/1 so the interface remains consumable from both C and C++.
 */

#ifdef __cplusplus
extern "C" {
#endif

int  disruptor_mouse_aim_enabled(void);
/* The pointer while the mouse is free over the focused window: in the drawable's pixels, with its size. */
int  disruptor_mouse_menu_pointer(double *x, double *y, int *width, int *height);
/* Convert SDL window coordinates to pixels in the visible drawable, including positions outside during drags. */
int  disruptor_mouse_menu_position(float at_x, float at_y, double *x, double *y, int *width, int *height);
int  disruptor_mouse_cursor_hidden(void);
void disruptor_mouse_cursor_set_hidden(int hidden);
/* Automatic suppression follows the active device without changing the saved setting. */
void disruptor_mouse_cursor_set_pad(int active);
int  disruptor_mouse_cursor_suppressed(void);
/* The same from any thread, in drawable pixels. 0 while no menu points. */
int  disruptor_mouse_menu_pointer_drawn(float *x, float *y);
void disruptor_mouse_aim_set_enabled(int enabled);

int  disruptor_modern_controls_enabled(void);
void disruptor_modern_controls_set_enabled(int enabled);
int  disruptor_number_keys_enabled(void);
void disruptor_number_keys_set_enabled(int enabled);
int  disruptor_mouse_wheel_switching_enabled(void);
void disruptor_mouse_wheel_switching_set_enabled(int enabled);
void disruptor_mouse_wheel_modifiers(int modifiers);
int  disruptor_mouse_wheel_scroll(float amount);
void disruptor_mouse_wheel_cancel(void);
int  disruptor_psionic_keys_use_enabled(void);
void disruptor_psionic_keys_use_set_enabled(int enabled);
void disruptor_weapon_keys_state_loaded(void);
/* Fifteen first keys, ten weapons then five psionic powers, then the fifteen second, SDL scancodes, 0 for none.
 * Null or short gives the number row and the keypad to the weapons, nothing to the powers. */
void disruptor_pick_keys_set(const int *scancodes, int count);
/* Every keybinds.ini field's second key under each scheme, codes as second_keys.h makes them. Null keeps the defaults. */
void disruptor_second_keys_set(const int *modern, const int *classic, int count);
/* Whether a field's second key is held: `keys` SDL's key state, `mouse` its buttons while the game holds the mouse. */
int  disruptor_second_key_held(int field, const uint8_t *keys, int key_total, uint32_t mouse);
int  disruptor_second_key_bound(int scancode);
/* -1 for a key the player strafes left with, 1 right, 0 else: a first, other or second key, never a mouse button. */
int  disruptor_strafe_side(int scancode);

int  disruptor_high_precision_camera_enabled(void);
void disruptor_high_precision_camera_set_enabled(int enabled);

double disruptor_mouse_horizontal_sensitivity(void);
/* Returns the effective sensitivity after clamping to the supported range.
 * A non-finite value is rejected and leaves the current value unchanged. */
double disruptor_mouse_set_horizontal_sensitivity(double sensitivity);

int  disruptor_mouse_invert_horizontal(void);
void disruptor_mouse_set_invert_horizontal(int inverted);

/* Disruptor has no native pitch state.  Vertical look therefore owns a
 * separate signed host pitch, expressed in the same 256-units-per-turn
 * angular domain as the retail yaw.  The camera/aim extension consumes the
 * requested value and independently decides whether the current presentation
 * and gameplay state can apply it safely.  It acts only while mouse aim is on. */
int  disruptor_mouse_vertical_look_enabled(void);
void disruptor_mouse_set_vertical_look_enabled(int enabled);

double disruptor_mouse_vertical_sensitivity(void);
/* Uses the same finite 0.005..2.000 range as horizontal sensitivity. */
double disruptor_mouse_set_vertical_sensitivity(double sensitivity);
/* Whether the view tilts at the horizontal speed, which is the default. */
int  disruptor_mouse_vertical_follows_horizontal(void);
void disruptor_mouse_set_vertical_follows_horizontal(int follows);

int  disruptor_mouse_invert_vertical(void);
void disruptor_mouse_set_invert_vertical(int inverted);

/* Current requested pitch in signed 256-units-per-turn units. */
/* With Vertical mouse look: on, shots rise to the target the game picks; off, they go where the view looks. */
int  disruptor_mouse_auto_aim(void);
void disruptor_mouse_set_auto_aim(int enabled);
int  disruptor_mouse_crosshair(void);
void disruptor_mouse_set_crosshair(int shown);
/* The crosshair is drawn: asked for, mouse aim and Vertical mouse look on, and the player in control. */
int  disruptor_mouse_crosshair_shown(void);
double disruptor_mouse_vertical_pitch(void);
/* A replay puts back the pitch a recording had, which no save state holds. */
void disruptor_mouse_set_vertical_pitch(double pitch);
/* At the renderer's entry: the mouse's vertical motion since the VBlank, or a replay's late pitch, goes into the look drawn. */
void disruptor_mouse_late_tilt(void);
void disruptor_mouse_recenter_vertical(void);

int disruptor_mouse_captured(void);
/* Returns 1 when the requested state is active.  Capture can only be enabled
 * while mouse aim or modern controls are enabled; release is always
 * allowed. */
int disruptor_mouse_set_captured(int captured);

#ifdef __cplusplus
}  /* extern "C" */
#endif

#endif  /* DISRUPTOR_MOUSE_AIM_H */
