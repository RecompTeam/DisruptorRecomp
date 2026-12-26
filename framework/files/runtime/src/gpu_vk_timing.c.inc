/* A native sample contains its graphics submissions, including work submitted before an optional present. */
enum { VK_TIMER_PAIRS = 128 };
typedef struct {
    uint64_t generation;
    uint32_t count;
    int pending, incomplete, native;
} VkTimingFrame;
static struct {
    VkQueryPool pool;
    VkTimingFrame frames[VK_FRAMES];
    unsigned bits;
    double nanoseconds, total_ms, partial_ms;
    uint64_t complete, missed, seen, seen_missed, skipped, last_end, last_cpu;
    int enabled, failed, work, present, extra, partial_bad, have_end;
} s_timing;
static void timing_collect(void) {
    for (;;) {
        int slot = -1;
        for (int i = 0; i < VK_FRAMES; ++i)
            if (s_timing.frames[i].pending &&
                (slot < 0 || s_timing.frames[i].generation < s_timing.frames[slot].generation))
                slot = i;
        if (slot < 0 || p_vkGetFenceStatus(s_dev, s_fence[slot]) != VK_SUCCESS)
            return;
        VkTimingFrame *f = &s_timing.frames[slot];
        uint32_t n = 2 * f->count;
        uint64_t stamps[2 * VK_TIMER_PAIRS];
        uint64_t mask = s_timing.bits >= 64 ? UINT64_MAX : (UINT64_C(1) << s_timing.bits) - 1;
        if (f->incomplete ||
            (n && p_vkGetQueryPoolResults(s_dev, s_timing.pool, slot * 2 * VK_TIMER_PAIRS, n, n * sizeof(uint64_t),
                                          stamps, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS))
            s_timing.partial_bad = 1;
        else if (n) {
            struct Span {
                uint64_t first, last;
            } spans[VK_TIMER_PAIRS];
            uint64_t origin = stamps[0], end = 0, duration = 0;
            const uint64_t now = SDL_GetPerformanceCounter(), hz = SDL_GetPerformanceFrequency();
            const uint64_t half = mask >> 1;
            const double wall_ns = s_timing.last_cpu && hz ? (double)(now - s_timing.last_cpu) * 1.e9 / hz : 0.;
            if (s_timing.have_end && wall_ns < (double)half * s_timing.nanoseconds) {
                uint64_t overlap = (s_timing.last_end - origin) & mask;
                if (overlap <= half)
                    end = overlap;
            }
            s_timing.last_cpu = now;
            for (uint32_t q = 0; q < f->count; ++q) {
                struct Span span = {(stamps[2 * q] - origin) & mask, (stamps[2 * q + 1] - origin) & mask};
                unsigned j = q;
                while (j && spans[j - 1].first > span.first) {
                    spans[j] = spans[j - 1];
                    --j;
                }
                spans[j] = span;
            }
            for (uint32_t q = 0; q < f->count; ++q) {
                uint64_t start = SDL_max(end, spans[q].first);
                if (spans[q].last > start)
                    duration += spans[q].last - start;
                end = SDL_max(end, spans[q].last);
            }
            s_timing.last_end = (origin + end) & mask;
            s_timing.have_end = 1;
            s_timing.partial_ms += (double)duration * s_timing.nanoseconds * 1.e-6;
        }
        if (f->native) {
            if (s_timing.partial_bad)
                ++s_timing.missed;
            else {
                s_timing.total_ms += s_timing.partial_ms;
                ++s_timing.complete;
            }
            s_timing.partial_ms = 0;
            s_timing.partial_bad = 0;
        }
        f->pending = 0;
    }
}
static int timing_begin(VkCommandBuffer cb) {
    if (!s_timing.enabled || !s_timing.bits || s_timing.failed)
        return -1;
    const uint64_t generation = (uint64_t)s_frame_idx + 1;
    int slot = (int)(s_frame_idx % VK_FRAMES);
    VkTimingFrame *f = &s_timing.frames[slot];
    if (f->pending) {
        timing_collect();
        if (f->pending) {
            s_timing.skipped = generation;
            return -1;
        }
    }
    if (f->generation != generation)
        *f = (VkTimingFrame){.generation = generation};
    if (f->count == VK_TIMER_PAIRS) {
        f->incomplete = 1;
        return -1;
    }
    if (!s_timing.pool) {
        VkQueryPoolCreateInfo info = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType = VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount = 2 * VK_TIMER_PAIRS * VK_FRAMES;
        if (p_vkCreateQueryPool(s_dev, &info, NULL, &s_timing.pool) != VK_SUCCESS) {
            s_timing.failed = 1;
            return -1;
        }
    }
    const uint32_t at = 2 * ((uint32_t)slot * VK_TIMER_PAIRS + f->count++);
    p_vkCmdResetQueryPool(cb, s_timing.pool, at, 2);
    p_vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s_timing.pool, at);
    return (int)at + 1;
}
static void timing_end(VkCommandBuffer cb, int at) {
    if (at > 0)
        p_vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_timing.pool, (uint32_t)at);
}
/* Count submitted GPU work independently of the swapchain's presentation result. */
static void timing_submit(uint32_t slot) {
    if (!s_timing.enabled || !s_timing.bits || !s_timing.pool)
        return;
    const uint64_t generation = (uint64_t)s_frame_idx + 1;
    VkTimingFrame *f = &s_timing.frames[slot];
    if (f->generation != generation)
        *f = (VkTimingFrame){.generation = generation};
    f->incomplete |= s_timing.skipped == generation || (!s_timing.extra && s_timing.present < 0);
    f->pending = 1;
    f->native = !s_timing.extra;
}
void vk_renderer_gpu_busy_enable(int enabled) {
    vkrt_barrier();
    if (s_timing.enabled == (enabled != 0))
        return;
    if (s_timing.pool)
        timing_collect();
    s_timing.enabled = enabled != 0;
    s_timing.seen = s_timing.complete;
    s_timing.seen_missed = s_timing.missed;
    s_timing.partial_bad = 1;
    s_timing.have_end = 0;
    s_timing.skipped = (uint64_t)s_frame_idx + 1;
    for (int i = 0; i < VK_FRAMES; ++i)
        if (s_timing.frames[i].count)
            s_timing.frames[i].incomplete = 1;
}
double vk_renderer_gpu_busy_ms(int *count) {
    vkrt_barrier();
    if (s_dev && s_timing.pool)
        timing_collect();
    uint64_t n = s_timing.complete - s_timing.seen;
    if (count)
        *count = s_timing.seen_missed == s_timing.missed && n <= INT_MAX ? (int)n : 0;
    s_timing.seen = s_timing.complete;
    s_timing.seen_missed = s_timing.missed;
    return s_timing.total_ms;
}
