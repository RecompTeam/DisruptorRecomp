/* What reached the screen, picture by picture: a log a capsule keeps while it records, and a script its replay presents
 * again, each picture between the same two game frames at the same place. A game frame is named by the VBlank in which
 * the game presented it, which a recording and its replay share. Free of renderer state for its test. */
#ifndef GPU_PRESENTATION_H
#define GPU_PRESENTATION_H

#include <limits.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PSX_SHOWN_LOG_SIZE 4096u

typedef struct {
    uint32_t sequence; /* its number among the pictures since the log began */
    uint32_t frame;    /* the later of the two game frames it is placed between */
    float alpha;       /* its place between them, 1 the later one */
    uint16_t width, height;
    uint8_t kind;      /* 0 a game frame's own swap, 1 the in-between presenter's */
    uint64_t micros;   /* the host's time since the log began, right before its swap */
    uint32_t previous_plus_one; /* zero for legacy scripts that only recorded the later frame */
} PsxShownPicture;

typedef struct {
    PsxShownPicture ring[PSX_SHOWN_LOG_SIZE];
    uint32_t head, tail, sequence, lost;
    int on;
} PsxShownLog;

typedef struct {
    uint64_t capture, native_capture, interval, source_interval, remainder;
    unsigned slots, extra;
    uint64_t draw_ticks;
} PsxLivePresentation;

typedef struct {
    uint64_t scene, pending;
} PsxTemporalPublication;

static inline int psx_temporal_scene_current(const PsxTemporalPublication *publication, uint64_t capture) {
    return capture != 0 && publication->scene == capture;
}

static inline int psx_temporal_scene_pending(const PsxTemporalPublication *publication, uint64_t capture) {
    return capture != 0 && publication->pending == capture;
}

/* An optional job owns its memory until it finishes, but may no longer own the displayed interval. */
static inline int psx_temporal_scene_finish(PsxTemporalPublication *publication, uint64_t capture,
                                           uint64_t job, int valid) {
    if (!psx_temporal_scene_pending(publication, job)) return 0;
    publication->pending = 0;
    if (!valid || capture != job) return 0;
    publication->scene = job;
    return 1;
}

static inline int psx_temporal_native_due(int history_frames, uint64_t source, uint64_t period,
                                          uint64_t now, uint64_t slot) {
    return history_frames >= 2 &&
        ((now >= source && now - source >= period) || (slot >= source && slot - source >= period));
}

typedef struct {
    int width, height;
} PsxAoGrid;

static inline PsxAoGrid psx_ao_grid(int width, int height, int reduce_allowed) {
    const int reduced = reduce_allowed && width > 0 && height >= 1080 && (int64_t)width * height > 1920 * 1080;
    const PsxAoGrid grid = {
        reduced ? width / 2 + width % 2 : width,
        reduced ? height / 2 + height % 2 : height
    };
    return grid;
}

typedef struct {
    int width_pixels, visible_rows, storage_rows;
    float v0, v1;
} PsxTemporalTargetLayout;

/* Half the logical rows preserves binary UV scaling; the remaining clear rows guard out-of-band depth samples. */
static inline int psx_temporal_target_layout(int width,int height,int scale,int logical_height,int compact,
                                             PsxTemporalTargetLayout *layout) {
    if(!layout || width<=0 || height<=0 || scale<=0 || logical_height<height ||
       width>INT_MAX/scale || logical_height>INT_MAX/scale)return 0;
    const int visible=height*scale,full=logical_height*scale;
    const int half_rows=full/2;
    const int rows=compact && visible<full?(visible<half_rows?half_rows:visible+1):full;
    const float half=0.5f*(float)scale;
    const PsxTemporalTargetLayout result={width*scale,visible,rows,half/(float)rows,((float)visible-half)/(float)rows};
    *layout=result;
    return 1;
}

/* NTSC's 59.94 Hz and a rounded 60 FPS setting name the same presentation cadence. */
static inline int psx_live_native_rate_matches(double source_hz, double target_hz) {
    return source_hz > 0.0 && target_hz > 0.0 &&
        target_hz >= source_hz - 0.5 && target_hz <= source_hz + 0.5;
}

static inline float psx_live_presentation_sample(PsxLivePresentation *plan, uint64_t capture,
                                                  uint64_t source_period, uint64_t display_period, int room) {
    if (!display_period) return 1.0f;
    if (plan->capture != capture || plan->interval != display_period) {
        if (plan->interval != display_period || (plan->capture && capture - plan->capture != 1u)) {
            plan->remainder = display_period / 2u;
            plan->source_interval = source_period;
        } else {
            plan->source_interval = (plan->source_interval * 3u + source_period + 2u) / 4u;
        }
        const uint64_t budget = plan->source_interval + plan->remainder;
        plan->slots = (unsigned)(budget / display_period);
        plan->remainder = budget % display_period;
        plan->extra = 0;
        plan->draw_ticks = 0;
        plan->capture = capture;
        plan->interval = display_period;
    }
    if (!room || source_period <= display_period || plan->native_capture == capture ||
        (plan->native_capture && capture - plan->native_capture > 1u) ||
        plan->extra + 1u >= plan->slots) return 1.0f;
    return (float)++plan->extra / (float)plan->slots;
}

static inline void psx_live_presentation_shown(PsxLivePresentation *plan, uint64_t capture, float alpha) {
    if (alpha >= 1.0f) plan->native_capture = capture;
}

static inline void psx_live_presentation_drop_optional(PsxLivePresentation *plan, uint64_t capture) {
    if (plan->capture == capture && plan->slots) plan->extra = plan->slots - 1u;
}

static inline int psx_live_presentation_previous_due(const PsxLivePresentation *plan, uint64_t capture,
                                                      uint64_t source_period, uint64_t display_period) {
    return capture > 1u && plan->native_capture < capture - 1u &&
           (source_period > display_period || (plan->capture == capture - 1u && plan->extra));
}

static inline uint64_t psx_live_presentation_slack(uint64_t period, uint64_t frequency) {
    const uint64_t millisecond = frequency / 1000u;
    return period / 8u < millisecond ? period / 8u : millisecond;
}

static inline uint64_t psx_live_presentation_cost(uint64_t measured, uint64_t frequency) {
    const uint64_t minimum = frequency / 1000u;
    return measured > minimum ? measured : minimum;
}

/* An optional miss consumes its current interval, not an unbounded penalty on later intervals. */
static inline uint64_t psx_live_presentation_observe_cost(uint64_t measured, uint64_t observed, uint64_t period) {
    if (period) {
        if (measured > period) measured = period;
        if (observed > period) observed = period;
    }
    const uint64_t smooth = (measured * 7u + observed) / 8u;
    return observed > smooth ? observed : smooth;
}

static inline uint64_t psx_live_presentation_lead(uint64_t period, uint64_t cost, uint64_t slack) {
    const uint64_t wanted = cost + slack;
    const uint64_t available = period - slack;
    return wanted < available ? wanted : available;
}

static inline int psx_live_presentation_slot_after_swap(uint64_t slot, uint64_t last_swap,
                                                       uint64_t period, uint64_t slack) {
    return !last_swap || (slot >= last_swap && slot - last_swap >= period - slack);
}

/* Submit just ahead of a synchronized vblank, but stay safe if the driver returns without blocking. */
static inline uint64_t psx_live_presentation_swap_target(uint64_t deadline, uint64_t last_swap,
                                                        uint64_t period, uint64_t slack, int synchronized) {
    if (!synchronized || !last_swap || deadline < slack) return deadline;
    const uint64_t early = deadline - slack;
    const uint64_t earliest = last_swap + period - slack;
    return early > earliest ? early : earliest;
}

/* A high-rate immediate swap can finish a near miss, but must leave the next source interval to the game. */
static inline uint64_t psx_live_presentation_window(uint64_t period, uint64_t captured, uint64_t duration,
                                                    uint64_t slot, int immediate) {
    if (!immediate || !period || !captured || period > duration / 3u || slot < captured) return UINT64_MAX;
    const uint64_t age = slot - captured;
    return age < duration ? duration - age : 0;
}

/* Refit a missed quarter on the next slot only with two further periods still available. */
static inline int psx_live_pair_can_replan(const PsxLivePresentation *plan, uint64_t window,
                                            uint64_t period, uint64_t slack) {
    return plan->slots == 4 && plan->extra <= 1 && plan->native_capture != plan->capture &&
           period && window != UINT64_MAX && window > slack && period <= (window - slack - 1u) / 2u;
}

/* A live pair is usable until its successor is published. Credit only observed, recurring
 * preparation time, never more than one display period or a stalled source interval. */
static inline uint64_t psx_live_pair_anchor(uint64_t captured, uint64_t published, uint64_t ready_age,
                                            uint64_t duration, uint64_t period) {
    if (!captured || published <= captured || !period || period > duration / 3u) return captured;
    const uint64_t age = published - captured;
    if (age >= duration) return captured;
    const uint64_t credit = age < ready_age ? age : ready_age;
    return captured + (credit < period ? credit : period);
}

/* The first optional draw passed both fences. Its immediate successor uses the same
 * read-only pictures on the same GL context. Later draws must observe progress again. */
static inline int psx_live_follow_draw(const PsxLivePresentation *plan, uint64_t capture, uint64_t last_optional) {
    return capture && last_optional == capture && plan->capture == capture && plan->extra == 2 &&
           plan->native_capture != capture;
}

/* After a missed slot, limit the native frame's rounding delay without moving the output clock. */
static inline uint64_t psx_live_presentation_endpoint_target(uint64_t slot, uint64_t last_swap, uint64_t period,
                                                            uint64_t captured, uint64_t duration) {
    if (!last_swap || slot <= last_swap || slot - last_swap <= period || slot < captured ||
        slot - captured <= duration) return slot;
    const uint64_t late = slot - captured - duration;
    /* Only the slot straddling the next source tick qualifies. Never catch up a backlog. */
    if (late <= period / 2u || late >= period) return slot;
    const uint64_t target = slot - (late - period / 2u);
    const uint64_t earliest = last_swap + period;
    return target < earliest ? earliest : target;
}

/* The next slot follows a late swap by a full period. Do not spend the native slot on extra grace. */
static inline uint64_t psx_live_presentation_grace(uint64_t window, uint64_t period, uint64_t slack) {
    if (window == UINT64_MAX || window <= period || window - period <= slack) return slack;
    return window - period < period / 2u ? window - period : period / 2u;
}

/* Fit the remaining motion before preparing the vertices for this slot. */
static inline float psx_live_presentation_fit(PsxLivePresentation *plan, float alpha, uint64_t window,
                                               uint64_t period, uint64_t slack, int follow) {
    if (alpha >= 1.0f || window == UINT64_MAX || window <= slack || !period) return alpha;
    if (follow && plan->slots == 4 && alpha == 0.5f && window - slack <= period) {
        /* After a displayed quarter, split the remaining 3/4 evenly with the native endpoint. */
        plan->slots = 3;
        return 0.625f;
    }
    if (plan->extra != 1) return alpha;
    const uint64_t slots = 2u + (window - slack - 1u) / period;
    if (slots >= plan->slots) return alpha;
    plan->slots = (unsigned)slots;
    return 1.0f / (float)plan->slots;
}

/* A signaled fence can still have consumed the minimum submission budget in the driver. */
static inline float psx_live_presentation_after_poll(float alpha, uint64_t now, uint64_t expires, uint64_t frequency) {
    return now < expires && expires - now > psx_live_presentation_cost(0, frequency) ? alpha : 1.0f;
}

/* Estimate the remaining submission time at two thirds of the last draw, capped at half a slot. */
static inline int psx_live_presentation_redraw_late(const PsxLivePresentation *plan, uint64_t now, uint64_t expires) {
    const uint64_t half = plan->interval / 2u;
    if (plan->extra < 2u || !half || plan->draw_ticks < half) return 0;
    const uint64_t estimate = plan->draw_ticks - plan->draw_ticks / 3u;
    const uint64_t budget = estimate < half ? estimate : half;
    return now >= expires || expires - now <= budget;
}

static inline int psx_live_presentation_optional_on_time(uint64_t now, uint64_t expires) {
    return expires && now < expires;
}

/* Keep the output lattice when a slot is empty; a late swap can move it forward, never compress the next gap. */
static inline uint64_t psx_live_presentation_next_slot(uint64_t previous, uint64_t now, uint64_t last_swap,
                                                       uint64_t period, uint64_t lead, uint64_t slack) {
    if (!period) return now;
    uint64_t next = previous ? previous + period : now + lead;
    if (!psx_live_presentation_slot_after_swap(next, last_swap, period, slack)) next = last_swap + period;
    if (next < now) {
        const uint64_t missed = now - next;
        next += (missed / period + (missed % period != 0u)) * period;
    }
    return next;
}

/* A late capture or fence may be retried inside its slot, not by retiming the output. */
static inline uint64_t psx_live_presentation_retry(uint64_t now, uint64_t prepare, uint64_t predicted, uint64_t poll) {
    if (now >= prepare) return 0;
    const uint64_t soon = now + poll;
    const uint64_t wake = predicted > soon ? predicted : soon;
    return wake < prepare ? wake : 0;
}

/* Keep enough time to draw the UI on the existing picture if the next scene misses this slot. */
static inline uint64_t psx_live_successor_retry(uint64_t now, uint64_t target, uint64_t cost,
                                                uint64_t grace, uint64_t frequency) {
    const uint64_t reserve = psx_live_presentation_cost(0, frequency);
    const uint64_t lead = cost > grace + reserve ? cost - grace : reserve;
    if (target <= lead) return 0;
    return psx_live_presentation_retry(now, target - lead, 0, frequency / 4000u + 1u);
}

/* A copied frame waiting only for its mesh can beat a stale moving average. Never extend its slot. */
static inline uint64_t psx_live_pending_retry(uint64_t now, uint64_t prepare, uint64_t predicted,
                                              uint64_t frequency, int pending) {
    if (!pending || predicted < prepare || now >= prepare) return 0;
    const uint64_t poll = frequency / 4000u + 1u;
    return prepare - now > poll ? now + poll : 0;
}

/* The VBlank since `first` that the emulated clock `cycle` falls in, 0 for a clock before it or no period. */
static inline uint32_t psx_shown_frame_of(uint64_t cycle, uint64_t first, uint64_t period) {
    return period != 0u && cycle > first ? (uint32_t)((cycle - first) / period) : 0u;
}

static inline void psx_shown_log_begin(PsxShownLog *log) {
    memset(log, 0, sizeof *log);
    log->on = 1;
}

/* Returns the picture's number. One that finds the ring full is counted lost and keeps its number. */
/* A host counter's reading as microseconds since egan, 0 for one before it or no frequency. */
static inline uint64_t psx_shown_micros(uint64_t now, uint64_t began, uint64_t frequency) {
    return frequency != 0u && now > began ? (now - began) / frequency * 1000000u + (now - began) % frequency * 1000000u / frequency : 0u;
}

static inline uint32_t psx_shown_log_add(PsxShownLog *log, uint32_t frame, int kind, float alpha, int width, int height, uint64_t micros,
                                         uint32_t previous) {
    const uint32_t sequence = log->sequence++;
    if (log->head - log->tail >= PSX_SHOWN_LOG_SIZE) {
        log->lost++;
        return sequence;
    }
    PsxShownPicture *picture = &log->ring[log->head % PSX_SHOWN_LOG_SIZE];
    picture->sequence = sequence;
    picture->frame = frame;
    picture->alpha = alpha;
    picture->width = (uint16_t)(width > 0 && width < 65536 ? width : 0);
    picture->height = (uint16_t)(height > 0 && height < 65536 ? height : 0);
    picture->kind = (uint8_t)(kind ? 1 : 0);
    picture->micros = micros;
    picture->previous_plus_one = 1u + (kind && alpha < 1.0f ? previous : frame);
    log->head++;
    return sequence;
}

static inline uint32_t psx_shown_log_take(PsxShownLog *log, PsxShownPicture *out, uint32_t room) {
    uint32_t taken = 0u;
    while (taken < room && log->tail != log->head) out[taken++] = log->ring[log->tail++ % PSX_SHOWN_LOG_SIZE];
    return taken;
}

typedef struct {
    PsxShownPicture *pictures;
    uint32_t count, next, shown, missed;
    uint32_t late;     /* missed after the first was shown: the replay fell behind, not the presenter's start */
    uint32_t timeouts; /* game frames handed over before their pictures were shown, the wait given up */
    uint64_t first, period; /* the replay's clock at the recording's first VBlank, and a VBlank's cycles */
} PsxShownScript;

enum { PSX_SHOWN_WAIT, PSX_SHOWN_PRESENT, PSX_SHOWN_DONE };

static inline void psx_shown_script_missed(PsxShownScript *s) {
    s->next++;
    s->missed++;
    if (s->shown) s->late++;
}

/* Each gap skips accepted presentations between two requested captures. */
static inline int psx_shown_schedule(int *gaps, const char *indices, int first, int count) {
    for (int i = 0; i < count; ++i) gaps[i] = 0;
    if (!indices) return 1;
    int previous = 0;
    for (int i = 0; i < count; ++i) {
        int index = 0;
        if (*indices < '0' || *indices > '9') return 0;
        do {
            if (index > 99999999) return 0;
            index = index * 10 + (*indices++ - '0');
        } while (*indices >= '0' && *indices <= '9');
        if (i ? index <= previous : index != first) return 0;
        if (i) gaps[i] = index - previous - 1;
        previous = index;
        if (i + 1 < count && *indices++ != ',') return 0;
    }
    return *indices == 0;
}
/* An endpoint needs one held frame. A picture between frames needs both. */
static inline int psx_shown_script_step(PsxShownScript *s, uint32_t frame, uint32_t previous, int held, float *alpha) {
    while (s->next < s->count) {
        if (!held) return PSX_SHOWN_WAIT;
        const PsxShownPicture *picture = &s->pictures[s->next];
        if (picture->frame > frame) return PSX_SHOWN_WAIT;
        const float place = picture->kind ? picture->alpha : 1.0f;
        const int wrong_pair = picture->previous_plus_one && previous != picture->previous_plus_one - 1u;
        if (picture->frame < frame || (place < 1.0f && (held < 2 || wrong_pair))) {
            psx_shown_script_missed(s);
            continue;
        }
        *alpha = place;
        return PSX_SHOWN_PRESENT;
    }
    return PSX_SHOWN_DONE;
}

static inline void psx_shown_script_presented(PsxShownScript *s) {
    s->next++;
    s->shown++;
}

static inline int psx_shown_script_native_matches(const PsxShownScript *s, uint32_t frame) {
    return s->next < s->count && s->pictures[s->next].frame == frame && !s->pictures[s->next].kind;
}

static inline int psx_shown_script_native_presented(PsxShownScript *s, uint32_t frame) {
    if (!psx_shown_script_native_matches(s, frame)) return 0;
    psx_shown_script_presented(s);
    return 1;
}

/* Nothing is left of the pictures placed before game frame `frame` or an earlier one: the next may be handed over. */
static inline int psx_shown_script_drained(const PsxShownScript *s, uint32_t frame) {
    return s->next >= s->count || s->pictures[s->next].frame > frame;
}

#ifdef __cplusplus
}
#endif

#endif /* GPU_PRESENTATION_H */
