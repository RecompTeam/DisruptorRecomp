static _Atomic uint32_t s_slow_gl_swaps, s_slow_sdl_presents;
static _Atomic int s_vsync_recovered;
static _Atomic unsigned s_unsettled_clocks;

typedef struct {
    unsigned bit;
    int pending, target;
    unsigned retry_after;
} SwapRestore;
static SwapRestore s_game_restore = {.bit = 1u}, s_present_restore = {.bit = 2u}, s_sdl_restore = {.bit = 4u};
enum { SWAP_RETRY_COUNT = 32 };

static void settle_restore(SwapRestore *state) {
    state->pending = 0;
    state->retry_after = 0;
    atomic_fetch_and(&s_unsettled_clocks, ~state->bit);
}

static void need_restore(SwapRestore *state, int target) {
    state->target = target;
    state->pending = 1;
    state->retry_after = SWAP_RETRY_COUNT;
    atomic_fetch_or(&s_unsettled_clocks, state->bit);
}

static int restore_due(SwapRestore *state) {
    if (!state->pending) return 0;
    if (state->retry_after) --state->retry_after;
    return !state->retry_after;
}

int psx_present_clock_uncertain(int renderer) {
    const unsigned owners = renderer == PSX_VIDEO_OPENGL ? 3u : renderer == PSX_VIDEO_SOFTWARE ? 4u : 0u;
    return (atomic_load(&s_unsettled_clocks) & owners) != 0;
}

uint32_t psx_present_slow_count(void) {
    return atomic_load(&s_slow_gl_swaps) + atomic_load(&s_slow_sdl_presents);
}
uint32_t psx_present_note_slow(int renderer) {
    return atomic_fetch_add(renderer == PSX_VIDEO_OPENGL ? &s_slow_gl_swaps : &s_slow_sdl_presents, 1u) + 1u;
}
int psx_present_vsync_disabled(void) { return atomic_load(&s_vsync_recovered); }
int psx_present_disable_vsync(void) { return !atomic_exchange(&s_vsync_recovered, 1); }
void psx_present_reset_recovery(void) {
    atomic_store(&s_slow_gl_swaps, 0);
    atomic_store(&s_slow_sdl_presents, 0);
    atomic_store(&s_vsync_recovered, 0);
    settle_restore(&s_game_restore);
    settle_restore(&s_present_restore);
    settle_restore(&s_sdl_restore);
}

typedef struct {
    const char *name;
    SwapRestore *restore;
    int interval, known, recovery_seen;
    unsigned retry_after;
    uint64_t layout;
    int visible_width, visible_height, hidden_rows;
} GlSwapClock;
static GlSwapClock s_game_clock = {.name = "game", .restore = &s_game_restore};
static GlSwapClock s_present_clock = {.name = "presenter", .restore = &s_present_restore};

static int read_context_swap_interval(GlSwapClock *clock) {
#if defined(PSX_SDL3)
    clock->known = SDL_GL_GetSwapInterval(&clock->interval) != 0;
#else
    clock->interval = SDL_GL_GetSwapInterval();
    clock->known = 1;
#endif
    return clock->known;
}

static int set_context_swap_interval(GlSwapClock *clock, int requested) {
    const int recovering = psx_present_vsync_disabled();
    if (recovering) requested = 0;
    int result = SDL_GL_SetSwapInterval(requested);
    if (result != 0 && requested < 0) result = SDL_GL_SetSwapInterval(1);
    if (result != 0)
        fprintf(stdout, "psxrecomp: GL %s rejected swap interval %d (%s)\n", clock->name, requested, SDL_GetError());
    read_context_swap_interval(clock);
    clock->recovery_seen = recovering && clock->known && clock->interval == 0;
    clock->retry_after = recovering && !clock->recovery_seen ? SWAP_RETRY_COUNT : 0u;
    if (clock->restore->pending) {
        /* Adaptive fallback can serve this attempt; only the original target settles a pending restoration. */
        if (clock->known && clock->interval == requested) settle_restore(clock->restore);
        else need_restore(clock->restore, requested);
    }
    if (result != 0 || !clock->known) return 0;
    fprintf(stdout, "psxrecomp: GL %s swap interval %d (requested %d)\n", clock->name, clock->interval, requested);
    return 1;
}

static void forget_context_interval(SDL_GLContext context) {
    if (context == s_ctx) settle_restore(&s_game_restore);
    else if (context == s_interp_ctx) settle_restore(&s_present_restore);
}

static int glcap_make_current(SDL_Window *win, SDL_GLContext context) {
    glcap_forget();
    const int result = SDL_GL_MakeCurrent(win, context);
    if (result == 0 && context && psx_present_vsync_disabled()) {
        if (context == s_ctx) set_context_swap_interval(&s_game_clock, 0);
        else if (context == s_interp_ctx) set_context_swap_interval(&s_present_clock, 0);
    }
    return result;
}

static void apply_swap_interval(void) {
    if (s_ctx) set_context_swap_interval(&s_game_clock, s_swap_interval);
}

static int gl_window_swap_timed_checked(GlSwapClock *clock, uint64_t *finished, uint64_t *elapsed,
                                        uint64_t expires, uint64_t *submitted,
                                        void (*prepare)(void *), void *opaque) {
    const int disabled = psx_present_vsync_disabled();
    if (disabled) {
        if (clock->restore->pending) clock->restore->target = 0;
        if (!clock->recovery_seen || clock->restore->pending) {
            if (clock->retry_after) --clock->retry_after;
            if (!clock->retry_after) set_context_swap_interval(clock, 0);
        }
    } else if (restore_due(clock->restore)) {
        set_context_swap_interval(clock, clock->restore->target);
    }
    const int observe = !clock->restore->pending && (!clock->known || clock->interval != 0) && watch_driver_swaps();
    if (expires && SDL_GetPerformanceCounter() >= expires) return 0;
    if (prepare) prepare(opaque);
    /* Driver restores and diagnostic preparation can block; the final measured timestamp decides the swap. */
    const uint64_t start = observe || elapsed || expires || submitted ? SDL_GetPerformanceCounter() : 0;
    if (expires && start >= expires) return 0;
#ifdef PSX_SDL3
    const int swapped = SDL_GL_SwapWindow(s_win) ? 1 : 0;
    psx_video_telemetry_present(swapped);
    if (!swapped) return 0;
#else
    SDL_GL_SwapWindow(s_win);
    psx_video_telemetry_present(-1);
#endif
#ifdef PSX_HAS_GAME_HOST
    if (clock->layout) psx_game_layout_presented(clock->layout, clock->visible_width, clock->visible_height, clock->hidden_rows);
#endif
    ddgi_probe_note_swap();
    if (!finished && !observe && !elapsed) {
        if (submitted) *submitted = start;
        return 1;
    }
    const uint64_t end = SDL_GetPerformanceCounter();
    if (submitted) *submitted = start;
    if (finished) *finished = end;
    if (elapsed) *elapsed = end >= start ? end - start : 0;
    if (!observe || end < start) return 1;
    const uint64_t frequency = SDL_GetPerformanceFrequency();
    if (!frequency || end - start <= frequency / 4u) return 1;
    if (!read_context_swap_interval(clock) || !clock->interval) return 1;
    if (!disabled && psx_present_note_slow(PSX_VIDEO_OPENGL) < 3u) return 1;
    const int prior = clock->interval;
    if (!set_context_swap_interval(clock, 0) || clock->interval != 0) {
        /* A setter alone cannot confirm recovery. If verification was lost, restore the known interval. */
        if (!psx_present_vsync_disabled() && (!clock->known || clock->interval != prior)) {
            need_restore(clock->restore, prior);
            set_context_swap_interval(clock, prior);
        }
        return 1;
    }
    clock->recovery_seen = 1;
    if (psx_present_disable_vsync())
        fprintf(stderr, "psxrecomp: repeated slow NVIDIA GL swaps; using the wall-clock pacer for this session\n");
    return 1;
}

static void gl_window_swap_timed(GlSwapClock *clock, uint64_t *finished, uint64_t *elapsed) {
    (void)gl_window_swap_timed_checked(clock, finished, elapsed, 0, NULL, NULL, NULL);
}

static void gl_window_swap(GlSwapClock *clock, uint64_t *finished) {
    gl_window_swap_timed(clock, finished, NULL);
}

static int software_swap_interval(SDL_Renderer *renderer, int *interval) {
#if defined(PSX_SDL3)
    return SDL_GetRenderVSync(renderer, interval) != 0;
#else
    SDL_RendererInfo info;
    if (SDL_GetRendererInfo(renderer, &info) != 0) return 0;
    *interval = (info.flags & SDL_RENDERER_PRESENTVSYNC) != 0;
    return 1;
#endif
}

void psx_present_sdl_request(SDL_Renderer *renderer, int requested) {
    const int forced = psx_present_vsync_disabled();
    const int target = forced ? 0 : requested;
    if (!s_sdl_restore.pending && !forced) {
        (void)SDL_RenderSetVSync(renderer, target);
        return;
    }
    int actual;
    if (software_swap_interval(renderer, &actual) && actual == target) {
        settle_restore(&s_sdl_restore);
        return;
    }
    const int accepted = SDL_RenderSetVSync(renderer, target) == 0;
    if (accepted && software_swap_interval(renderer, &actual) && actual == target) settle_restore(&s_sdl_restore);
    else need_restore(&s_sdl_restore, target);
}

void psx_present_sdl_observed(SDL_Renderer *renderer, int slow) {
    if (psx_present_vsync_disabled()) {
        if (restore_due(&s_sdl_restore)) psx_present_sdl_request(renderer, 0);
        return;
    }
    if (s_sdl_restore.pending) {
        if (restore_due(&s_sdl_restore)) psx_present_sdl_request(renderer, s_sdl_restore.target);
        return;
    }
    int prior = 0, actual = 0;
    if (!slow || !software_swap_interval(renderer, &prior) || !prior ||
        psx_present_note_slow(PSX_VIDEO_SOFTWARE) < 3u) return;
    const int accepted = SDL_RenderSetVSync(renderer, 0) == 0;
    const int known = software_swap_interval(renderer, &actual);
    if (accepted && known && actual == 0) {
        psx_present_disable_vsync();
    } else if (!known || actual != prior) {
        need_restore(&s_sdl_restore, prior);
        psx_present_sdl_request(renderer, prior);
    }
}
