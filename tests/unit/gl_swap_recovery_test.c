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

#include "../../src/game/render/gl_composition.h"
#define PSX_GL_COMPOSITION 1
typedef unsigned GLuint;
static int s_wide_context_lost;
typedef struct {
    GlComposition *surface;
    int width, height, active, queued, endpoint, failed, acquired, copied;
    GLuint fbo;
} TestOutput;
static TestOutput s_output;
static void open_output(GlComposition *surface) {
    s_output = (TestOutput){.surface = surface, .width = 1280, .height = 740, .fbo = 1};
}
static unsigned presents, backups, hides;
static uint64_t owner_ticks, backup_ticks, commit_ticks, retire_ticks, hide_ticks;
static int attached, reject_commit, reject_size, resized;
static int reject_present, reject_hide, busy;
static uint64_t present_ticks;
int gl_composition_lock(GlComposition *surface) { return surface != NULL; }
static int submit_test_swap(GlComposition *surface, int timed) {
    if (!surface || surface != s_output.surface) return 0;
    ++presents;
    ticks += present_ticks;
    if (timed && busy) return GL_OUTPUT_BUSY;
    return !reject_present;
}
int gl_composition_present(GlComposition *surface, int endpoint, GlOutputClock now, uint64_t expires, uint64_t *submitted) {
    ticks += owner_ticks;
    if (!attached && (!endpoint || expires)) return GL_OUTPUT_WAIT_FOR_ENDPOINT;
    if (resized) return GL_OUTPUT_RESIZED;
    const int accepted = gl_output_submit(surface, now, expires, submitted, submit_test_swap);
    if (attached || accepted != 1) return accepted;
    ticks += commit_ticks;
    if (reject_commit) return 0;
    attached = 1;
    return 1;
}
static int output_size_current(void) { return !reject_size; }
static unsigned blocking_backups;
static int output_copy_back(int allow_redraw) {
    ++backups;
    if (allow_redraw) ++blocking_backups;
    ticks += backup_ticks;
    return 1;
}
int gl_composition_visible(void) { return attached; }
static unsigned open_calls;
static void output_open(void) { ++open_calls; }
static void output_close(void) { ticks += retire_ticks; s_output = (TestOutput){0}; }
int gl_composition_hide(void) {
    ++hides;
    ticks += hide_ticks;
    if (reject_hide) return 0;
    attached = 0;
    return 1;
}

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
    open_output((GlComposition *)&game);
    CHECK(output_begin(1, 1280, 740) == 1);
    s_output.acquired = 0;
    s_output.queued = attached = 1;
    s_present_clock.known = 1;
    s_present_clock.interval = 0;
    s_present_clock.layout = 19;
    submitted = 0;
    owner_ticks = 6;
    expires = ticks + 5;
    CHECK(!gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, expires, &submitted, NULL, NULL));
    CHECK(!presents && !backups && !submitted && !s_output.failed && shown_layout == 18 && swap_calls == prior_swaps + 3);
    expires = ticks + 6;
    CHECK(!gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, expires, &submitted, NULL, NULL));
    CHECK(!presents && !backups && !submitted && !s_output.failed);
    expires = ticks + 7;
    CHECK(gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, expires, &submitted, NULL, NULL));
    CHECK(presents == 1 && !backups && submitted == expires - 1 && shown_layout == 19 && swap_calls == prior_swaps + 3);
    owner_ticks = 0;
    const uint64_t target = ticks + 10;
    ticks += 6; /* Copy prepared while the frame still has ten ticks before its target. */
    CHECK(psx_host_wait_until(target, 1000, 10) == 4);
    CHECK(gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, target + 5, &submitted, NULL, NULL));
    CHECK(presents == 2 && submitted == target);
    const unsigned before_fallback = hides;
    owner_ticks = 6;
    reject_present = 1;
    backup_ticks = 4;
    hide_ticks = 100;
    expires = ticks + 9;
    CHECK(!gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, expires, NULL, NULL, NULL));
    CHECK(presents == 3 && !backups && hides == before_fallback && swap_calls == prior_swaps + 3);
    CHECK(ticks < expires && ticks + hide_ticks > expires && attached);
    CHECK(s_output.failed && !output_begin(1, 1280, 740) && !s_output.active && !s_output.queued);
    expires = ticks + 11;
    retire_ticks = 20;
    CHECK(!gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, expires, NULL, NULL, NULL));
    CHECK(hides == before_fallback && attached && swap_calls == prior_swaps + 3);
    CHECK(gl_window_swap_timed_checked(&s_present_clock, &finished, &measured_swap, 0, &submitted, NULL, NULL));
    CHECK(presents == 3 && !backups && hides == before_fallback + 1 && swap_calls == prior_swaps + 4);
    CHECK(submitted == expires - 11 && finished + hide_ticks + retire_ticks == ticks && measured_swap == swap_duration);
    hide_ticks = 0;
    CHECK(!s_output.active && !s_output.failed && !attached);
    CHECK(!s_output.surface && !s_output.queued && !s_output.fbo && !output_begin(1, 1280, 740));
    open_output((GlComposition *)&game);
    CHECK(output_begin(1, 1280, 740) == 1);
    s_output.acquired = 0;
    s_output.queued = 1;
    s_output.failed = reject_present = 0;
    commit_ticks = 100;
    expires = ticks + 12;
    CHECK(gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, expires, &submitted, NULL, NULL));
    CHECK(submitted < expires && !attached && !s_output.failed && presents == 3 && swap_calls == prior_swaps + 5);
    CHECK(backups == 1 && !blocking_backups);
    s_output.endpoint = reject_commit = 1;
    CHECK(gl_window_swap(&s_present_clock, NULL));
    CHECK(!attached && !s_output.surface && presents == 4 && swap_calls == prior_swaps + 6);
    CHECK(backups == 2 && blocking_backups == 1);
    open_output((GlComposition *)&game);
    CHECK(output_begin(1, 1280, 740) == 1);
    s_output.acquired = 0;
    s_output.endpoint = s_output.queued = 1;
    reject_commit = 0;
    const uint64_t before_commit = ticks;
    CHECK(gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, 0, &submitted, NULL, NULL));
    CHECK(attached && submitted == before_commit + owner_ticks && ticks == submitted + commit_ticks);
    resized = 1;
    CHECK(!gl_window_swap(&s_present_clock, NULL));
    CHECK(presents == 5 && backups == 2 && swap_calls == prior_swaps + 6 && !s_output.failed);
    resized = 0;
    busy = 1;
    submitted = 0;
    CHECK(!gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, ticks + 12, &submitted, NULL, NULL));
    CHECK(presents == 6 && !submitted && attached && !s_output.failed && backups == 2 && swap_calls == prior_swaps + 6);
    busy = 0;
    CHECK(gl_window_swap(&s_present_clock, NULL) && presents == 7 && !s_output.failed && attached);
    present_ticks = 12;
    reject_present = 1;
    CHECK(!gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, ticks + 12, &submitted, NULL, NULL));
    CHECK(presents == 8 && !submitted && s_output.failed && backups == 2 && swap_calls == prior_swaps + 6);
    present_ticks = 0;
    CHECK(!output_begin(1, 1280, 740));
    reject_hide = 1;
    const unsigned before_handoff = swap_receipts;
    CHECK(!gl_window_swap(&s_present_clock, NULL));
    CHECK(swap_receipts == before_handoff && s_output.surface && s_output.failed && attached);
    reject_hide = 0;
    CHECK(gl_window_swap(&s_present_clock, NULL) && !attached && !s_output.surface);
    CHECK(swap_receipts == before_handoff + 1 && swap_calls == prior_swaps + 8);
    open_output((GlComposition *)&game);
    CHECK(output_begin(1, 1280, 740) == 1);
    s_output.acquired = 0;
    s_output.endpoint = s_output.queued = 1;
    reject_present = 0;
    CHECK(gl_window_swap(&s_present_clock, NULL) && attached && presents == 9);
    reject_size = reject_present = 1;
    CHECK(!gl_window_swap(&s_present_clock, NULL));
    CHECK(presents == 10 && backups == 2 && swap_calls == prior_swaps + 8);
    fail_swap = true;
    CHECK(!gl_window_swap(&s_game_clock, NULL) && attached);
    fail_swap = false;
    hide_ticks = 17;
    CHECK(gl_window_swap(&s_game_clock, &finished) && !attached && ticks == finished + hide_ticks);
    output_close();
    attached = 1;
    reject_hide = 1;
    const unsigned at_close = swap_receipts, close_swaps = swap_calls, close_hides = hides;
    CHECK(!gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, ticks + 100, NULL, NULL, NULL));
    CHECK(attached && !s_output.surface && swap_calls == close_swaps && hides == close_hides);
    CHECK(!gl_window_swap(&s_present_clock, NULL) && attached && swap_receipts == at_close);
    reject_hide = 0;
    CHECK(gl_window_swap(&s_game_clock, &finished) && !attached && ticks == finished + hide_ticks);
    CHECK(swap_receipts == at_close + 1 && swap_calls == close_swaps + 2 && hides == close_hides + 2);
    int previous_output = 0;
    output_request(0, &previous_output);
    CHECK(!open_calls);
    output_request(1, &previous_output);
    output_request(1, &previous_output);
    CHECK(open_calls == 1);
    open_output((GlComposition *)&game);
    output_request(0, &previous_output);
    output_request(1, &previous_output);
    CHECK(open_calls == 1);
    reject_size = reject_present = 0;
    s_present_clock.known = 1;
    s_present_clock.interval = 0;
    CHECK(output_begin(1, 1280, 740) == 1);
    s_output.acquired = 0;
    s_output.queued = 0;
    const unsigned before_zero = swap_calls, backup_count = backups;
    ticks = 0;
    backup_ticks = 9;
    CHECK(!gl_window_swap_timed_checked(&s_present_clock, NULL, NULL, 5, NULL, NULL, NULL));
    CHECK(ticks == 9 && backups == backup_count + 1 && swap_calls == before_zero);
    puts("GL and software recovery: PASS");
    return 0;
}
