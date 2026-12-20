#include "video_telemetry.h"
#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>

#define PSX_SDL3 1
#define PSX_HAS_GAME_HOST 1
static uint64_t shown_layout;
static bool fail_swap;
static int shown_width, shown_height, shown_hidden;
static void psx_game_layout_presented(uint64_t layout, int width, int height, int hidden) {
    shown_layout = layout;
    shown_width = width;
    shown_height = height;
    shown_hidden = hidden;
}
typedef struct { int interval, sets, reject_off, reject_on, reject_adaptive, fail_zero_query; } FakeContext;
typedef FakeContext *SDL_GLContext;
typedef void SDL_Window;
static FakeContext game, presenter;
static SDL_GLContext s_ctx = &game, s_interp_ctx = &presenter, current;
static SDL_Window *s_win;
static int driver, refuse_bind, invalidations, s_swap_interval = 1;
static uint64_t ticks, swap_duration, interval_delay;
static unsigned swap_calls, swap_receipts;

static int watch_driver_swaps(void) { return driver; }
static uint64_t SDL_GetPerformanceCounter(void) { return ticks; }
static uint64_t SDL_GetPerformanceFrequency(void) { return 1000; }
static bool SDL_GL_SwapWindow(SDL_Window *window) { (void)window; ++swap_calls; ticks += swap_duration; return !fail_swap; }
void psx_video_telemetry_present(int result) { (void)result; }
static void ddgi_probe_note_swap(void) { ++swap_receipts; }
static const char *SDL_GetError(void) { return "test refusal"; }
static void glcap_forget(void) { ++invalidations; }

static bool native_make_current(SDL_Window *window, SDL_GLContext context) {
    (void)window;
    if (refuse_bind) return false;
    current = context;
    return true;
}
static bool native_set_interval(int requested) {
    if (!current) return false;
    ++current->sets;
    ticks += interval_delay;
    if ((!requested && current->reject_off) || (requested > 0 && current->reject_on) ||
        (requested < 0 && current->reject_adaptive)) return false;
    current->interval = requested;
    return true;
}
static bool SDL_GL_GetSwapInterval(int *value) {
    if (!current) return false;
    if (!current->interval && current->fail_zero_query) return false;
    *value = current->interval;
    return true;
}
typedef struct SDL_Renderer { int interval, refuse, refuse_on, fail_zero_query; } SDL_Renderer;
static bool SDL_GetRenderVSync(SDL_Renderer *renderer, int *interval) {
    if (!renderer->interval && renderer->fail_zero_query) return false;
    *interval = renderer->interval;
    return true;
}
static int SDL_RenderSetVSync(SDL_Renderer *renderer, int value) {
    if (renderer->refuse || (value && renderer->refuse_on)) return -1;
    renderer->interval = value;
    return 0;
}

/* psx_sdl.h normalizes SDL3's two bool setters for the C renderer. Its getter stays native. */
static int SDL_GL_MakeCurrent(SDL_Window *window, SDL_GLContext context) { return native_make_current(window, context) ? 0 : -1; }
static int SDL_GL_SetSwapInterval(int interval) { return native_set_interval(interval) ? 0 : -1; }

#include "../../framework/files/runtime/src/gpu_gl_swap_recovery.c.inc"

/* Production absolute-deadline pacer; only its sleep primitive advances the virtual clock. */
#define PSX_NATIVE_HOST_PACING 1
#define PSX_HOST_DEADLINE_TESTING 1
#include "frame_pacing.c"
static uint64_t waited_ticks;
uint64_t psx_host_wait_until(uint64_t deadline, uint64_t frequency, uint64_t max_ticks) {
    (void)frequency;
    uint64_t wait = deadline > ticks ? deadline - ticks : 0;
    if (wait > max_ticks) wait = max_ticks;
    ticks += wait;
    waited_ticks += wait;
    return wait;
}

#define CHECK(result) do { if (!(result)) { fprintf(stderr, "failed line %d\n", __LINE__); return 1; } } while (0)

static void delay_before_swap(void *opaque) {
    ticks += *(const uint64_t *)opaque;
}

int main(void) {
    psx_present_reset_recovery();
    CHECK(glcap_make_current(s_win, s_ctx) == 0);
    apply_swap_interval();
    CHECK(game.interval == 1 && presenter.sets == 0);
    uint64_t measured_swap = 0, measured_end = 0;
    swap_duration = 25;
    gl_window_swap_timed(&s_game_clock, &measured_end, &measured_swap);
    CHECK(measured_swap == 25 && measured_end == ticks && psx_present_slow_count() == 0);
    swap_duration = 1500;
    gl_window_swap(&s_game_clock, NULL);
    CHECK(psx_present_slow_count() == 0);
    driver = 1;
    swap_duration = 250;
    gl_window_swap(&s_game_clock, NULL);
    CHECK(psx_present_slow_count() == 0);
    SDL_Renderer software = {.interval = 1};
    psx_present_sdl_observed(&software, 1);
    psx_present_sdl_observed(&software, 1);
    swap_duration = 251;
    gl_window_swap(&s_game_clock, NULL);
    CHECK(psx_present_slow_count() == 3 && !psx_present_vsync_disabled() && game.interval == 1);
    CHECK(glcap_make_current(s_win, s_interp_ctx) == 0);
    presenter.reject_adaptive = 1;
    CHECK(set_context_swap_interval(&s_present_clock, -1) && presenter.interval == 1);
    uint64_t finished = 0;
    gl_window_swap(&s_present_clock, &finished);
    CHECK(psx_present_slow_count() == 4 && !psx_present_vsync_disabled() && finished == ticks);
    presenter.reject_off = 1;
    gl_window_swap(&s_present_clock, NULL);
    CHECK(!psx_present_vsync_disabled() && presenter.interval == 1);
    presenter.reject_off = 0; presenter.fail_zero_query = 1;
    gl_window_swap(&s_present_clock, NULL);
    CHECK(!psx_present_vsync_disabled() && presenter.interval == 1);
    presenter.reject_on = 1;
    gl_window_swap(&s_present_clock, NULL);
    CHECK(!psx_present_vsync_disabled() && psx_present_clock_uncertain(PSX_VIDEO_OPENGL) && presenter.interval == 0);
    CHECK(!psx_present_clock_uncertain(PSX_VIDEO_SOFTWARE));
    {
        const uint64_t began = ticks;
        FramePacer pacer = {ticks + 16};
        swap_duration = 16;
        gl_window_swap(&s_present_clock, NULL);
        frame_pacer_wait(&pacer, 16.0);
        CHECK(ticks == began + 16 && waited_ticks == 0);
        swap_duration = 0;
        gl_window_swap(&s_present_clock, NULL);
        frame_pacer_wait(&pacer, 16.0);
        CHECK(ticks == began + 32 && waited_ticks == 16);
    }
    swap_duration = 16;
    for (unsigned i = 0; i < SWAP_RETRY_COUNT; ++i) gl_window_swap(&s_present_clock, NULL);
    CHECK(psx_present_clock_uncertain(PSX_VIDEO_OPENGL));
    presenter.reject_on = 0;
    for (unsigned i = 0; i < SWAP_RETRY_COUNT; ++i) gl_window_swap(&s_present_clock, NULL);
    CHECK(!psx_present_clock_uncertain(PSX_VIDEO_OPENGL) && !psx_present_vsync_disabled() && presenter.interval == 1);
    presenter.fail_zero_query = 0; swap_duration = 251;
    gl_window_swap(&s_present_clock, NULL);
    CHECK(psx_present_vsync_disabled() && presenter.interval == 0 && game.interval == 1);
    int present_sets = presenter.sets;
    refuse_bind = 1;
    CHECK(glcap_make_current(s_win, s_ctx) != 0 && current == &presenter && presenter.sets == present_sets);
    refuse_bind = 0; game.reject_off = 1;
    CHECK(glcap_make_current(s_win, s_ctx) == 0 && current == &game && game.interval == 1);
    int attempts = game.sets;
    swap_duration = 16;
    gl_window_swap(&s_game_clock, NULL);
    CHECK(game.sets == attempts && presenter.sets == present_sets);
    game.reject_off = 0;
    for (unsigned i = 0; i < 32; ++i) gl_window_swap(&s_game_clock, NULL);
    CHECK(game.interval == 0 && game.sets == attempts + 1 && s_game_clock.recovery_seen);
    presenter.interval = 1; // a rebind may restore the drawable's interval
    CHECK(glcap_make_current(s_win, s_interp_ctx) == 0 && presenter.interval == 0);
    CHECK(set_context_swap_interval(&s_present_clock, 1) && presenter.interval == 0);
    CHECK(glcap_make_current(s_win, NULL) == 0 && !current && invalidations >= 5);
    psx_present_reset_recovery();
    CHECK(glcap_make_current(s_win, s_ctx) == 0 && set_context_swap_interval(&s_game_clock, 1) && game.interval == 1);
    CHECK(!psx_present_slow_count() && !psx_present_vsync_disabled());
    software.interval = 0;
    psx_present_sdl_observed(&software, 1);
    CHECK(psx_present_slow_count() == 0);
    software.interval = 1;
    psx_present_sdl_observed(&software, 1);
    psx_present_sdl_observed(&software, 1);
    software.refuse = 1;
    psx_present_sdl_observed(&software, 1);
    CHECK(!psx_present_vsync_disabled() && software.interval == 1);
    software.refuse = 0; software.fail_zero_query = 1;
    psx_present_sdl_observed(&software, 1);
    CHECK(!psx_present_vsync_disabled() && software.interval == 1);
    software.refuse_on = 1;
    psx_present_sdl_observed(&software, 1);
    CHECK(!psx_present_vsync_disabled() && psx_present_clock_uncertain(PSX_VIDEO_SOFTWARE) && software.interval == 0);
    CHECK(!psx_present_clock_uncertain(PSX_VIDEO_OPENGL));
    for (unsigned i = 0; i < SWAP_RETRY_COUNT; ++i) psx_present_sdl_observed(&software, 0);
    CHECK(psx_present_clock_uncertain(PSX_VIDEO_SOFTWARE));
    software.refuse_on = 0;
    for (unsigned i = 0; i < SWAP_RETRY_COUNT; ++i) psx_present_sdl_observed(&software, 0);
    CHECK(!psx_present_vsync_disabled() && !psx_present_clock_uncertain(PSX_VIDEO_SOFTWARE) && software.interval == 1);
    software.fail_zero_query = 0;
    psx_present_sdl_observed(&software, 1);
    CHECK(psx_present_vsync_disabled() && software.interval == 0);
    psx_present_reset_recovery();
    CHECK(glcap_make_current(s_win, s_ctx) == 0 && set_context_swap_interval(&s_game_clock, -1) && game.interval == -1);
    swap_duration = 251;
    gl_window_swap(&s_game_clock, NULL);
    gl_window_swap(&s_game_clock, NULL);
    game.fail_zero_query = game.reject_adaptive = game.reject_on = 1;
    gl_window_swap(&s_game_clock, NULL);
    CHECK(!psx_present_vsync_disabled() && psx_present_clock_uncertain(PSX_VIDEO_OPENGL) && s_game_restore.target == -1);
    game.reject_on = 0;
    swap_duration = 16;
    for (unsigned i = 0; i < SWAP_RETRY_COUNT; ++i) gl_window_swap(&s_game_clock, NULL);
    CHECK(game.interval == 1 && s_game_restore.target == -1 && psx_present_clock_uncertain(PSX_VIDEO_OPENGL));
    game.reject_adaptive = game.fail_zero_query = 0;
    for (unsigned i = 0; i < SWAP_RETRY_COUNT; ++i) gl_window_swap(&s_game_clock, NULL);
    CHECK(game.interval == -1 && !psx_present_vsync_disabled() && !psx_present_clock_uncertain(PSX_VIDEO_OPENGL));
    psx_present_reset_recovery();
    need_restore(&s_game_restore, 1);
    s_game_restore.retry_after = 1;
    interval_delay = 10;
    uint64_t expires = ticks + 5, canceled_end = 0, canceled_swap = 0, submitted = 0, prepare_delay = 0;
    const unsigned prior_swaps = swap_calls;
    s_game_clock.layout = 17;
    CHECK(!gl_window_swap_timed_checked(&s_game_clock, &canceled_end, &canceled_swap, expires,
                                        &submitted, delay_before_swap, &prepare_delay));
    CHECK(swap_calls == prior_swaps && !canceled_end && !canceled_swap && !submitted && ticks > expires && game.interval == 1);
    need_restore(&s_game_restore, 1);
    s_game_restore.retry_after = 1;
    interval_delay = 2;
    prepare_delay = 4;
    expires = ticks + 5;
    CHECK(!gl_window_swap_timed_checked(&s_game_clock, &canceled_end, &canceled_swap, expires,
                                        &submitted, delay_before_swap, &prepare_delay));
    CHECK(swap_calls == prior_swaps && !canceled_end && !canceled_swap && !submitted && ticks > expires);
    need_restore(&s_game_restore, 1);
    s_game_restore.retry_after = 1;
    interval_delay = 2;
    prepare_delay = 1;
    CHECK(!shown_layout);
    expires = ticks + 20;
    CHECK(gl_window_swap_timed_checked(&s_game_clock, &canceled_end, &canceled_swap, expires,
                                       &submitted, delay_before_swap, &prepare_delay));
    CHECK(swap_receipts == swap_calls && swap_calls == prior_swaps + 1 && canceled_end == ticks && canceled_swap == swap_duration &&
          submitted + swap_duration == canceled_end);
    CHECK(shown_layout == 17);
    s_present_clock.layout = 18;
    s_present_clock.visible_width = 1280;
    s_present_clock.visible_height = 740;
    s_present_clock.hidden_rows = 60;
    fail_swap = true;
    CHECK(!gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, 0, NULL, NULL, NULL));
    CHECK(shown_layout == 17 && swap_receipts == prior_swaps + 1 && !shown_width && !shown_height && !shown_hidden);
    fail_swap = false;
    CHECK(gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, 0, NULL, NULL, NULL));
    CHECK(shown_layout == 18 && swap_calls == prior_swaps + 3 && swap_receipts == prior_swaps + 2);
    CHECK(shown_width == 1280 && shown_height == 740 && shown_hidden == 60);
    interval_delay = 0;
    puts("GL and software recovery: PASS");
    return 0;
}
