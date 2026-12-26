#include "gpu_presentation.h"
#include "gpu_scene_frame.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <memory>
#include <vector>

namespace {

int g_failures = 0;

void expect(bool condition, const char *message) {
    if (condition) return;
    ++g_failures;
    if (g_failures <= 20) std::cerr << "FAIL: " << message << '\n';
}

void test_native_and_scene_publication_are_independent() {
    PsxTemporalPublication publication{2, 3};
    expect(psx_temporal_scene_current(&publication, 2) && psx_temporal_scene_pending(&publication, 3),
           "the existing scene remains usable until the next native picture is published");
    expect(!psx_temporal_scene_current(&publication, 3) && psx_temporal_scene_pending(&publication, 3),
           "a new native picture can be displayed while its scene is being matched");
    expect(psx_temporal_scene_finish(&publication, 3, 3, 1) && psx_temporal_scene_current(&publication, 3) &&
               !psx_temporal_scene_pending(&publication, 3),
           "an on-time result enables only the matching interval");
    publication.pending = 4;
    expect(!psx_temporal_scene_finish(&publication, 5, 4, 1) && !psx_temporal_scene_current(&publication, 5),
           "an obsolete match cannot replace a newer native picture");
    expect(publication.pending == 0 && publication.scene == 3,
           "finishing an obsolete job clears only its pending state");
    publication.pending = 5;
    expect(!psx_temporal_scene_finish(&publication, 5, 4, 1) && publication.pending == 5,
           "an obsolete notification cannot clear a different pending interval");
    expect(!psx_temporal_scene_finish(&publication, 5, 5, 0) && publication.pending == 0 && publication.scene == 3,
           "canceled or old-generation jobs cannot publish");
    publication = {};
    expect(!psx_temporal_scene_current(&publication, 0) && !psx_temporal_scene_pending(&publication, 0),
           "a reset or uninitialized capture never qualifies as a scene");
    expect(!psx_temporal_native_due(2, 1000, 100, 1050, 1099) &&
               psx_temporal_native_due(2, 1000, 100, 1050, 1100) &&
               psx_temporal_native_due(2, 1000, 100, 1100, 0),
           "the native picture is available at its source deadline or the slot that reaches it");
    expect(!psx_temporal_native_due(2, 1000, 100, 999, 0),
           "a counter earlier than the source does not expire the native picture");
    expect(!psx_temporal_native_due(0, 1000, 1, 1050, 1100) &&
               !psx_temporal_native_due(1, 1000, 1, 1050, 1100),
           "the direct startup pictures have no established source interval and keep their pending scene");
    for (uint64_t pending : {0u, 6u}) {
        PsxTemporalPublication expired{5, pending};
        const bool at_start = psx_temporal_native_due(2, 1000, 100, 1099, 0);
        const bool at_publication = psx_temporal_native_due(2, 1000, 100, 1100, 0);
        expect(!at_start && !psx_temporal_scene_finish(&expired, 6, 6, !at_publication) &&
                   !expired.pending && expired.scene == 5,
               "an expired job cannot publish whether the native picture has been activated or is pending");
    }
    PsxTemporalPublication startup{1, 2};
    expect(!psx_temporal_native_due(1, 1000, 1, 1080, 1100) && psx_temporal_scene_pending(&startup, 2),
           "a presenter slot during the delayed second match must not cancel the pending scene");
    expect(psx_temporal_scene_finish(&startup, 2, 2, 1) && psx_temporal_scene_current(&startup, 2),
           "the delayed second scene can seed the first usable interpolated interval");
}

void test_ao_grid() {
    const auto full_hd = psx_ao_grid(1920, 1080, 1);
    expect(full_hd.width == 1920 && full_hd.height == 1080, "Full HD keeps the original AO grid");
    const auto high = psx_ao_grid(2560, 1440, 1);
    expect(high.width == 1280 && high.height == 720, "larger images shade one quarter of their display pixels");
    const auto odd = psx_ao_grid(2559, 1441, 1);
    expect(odd.width == 1280 && odd.height == 721, "odd viewport sizes round the shading grid up");
    const auto diagnostic = psx_ao_grid(3840, 2160, 0);
    expect(diagnostic.width == 3840 && diagnostic.height == 2160, "diagnostics retain a sample at every display pixel");
    const auto short_view = psx_ao_grid(3840, 800, 1);
    expect(short_view.width == 3840 && short_view.height == 800, "short views retain their vertical detail");
}

void test_temporal_target_layout() {
    PsxTemporalTargetLayout compact{},legacy{},full{};
    expect(psx_temporal_target_layout(320,240,8,512,1,&compact) &&
           compact.width_pixels==2560 && compact.visible_rows==1920 && compact.storage_rows==2048,
           "half-height storage keeps binary UV scaling and a clear guard band");
    expect(psx_temporal_target_layout(320,240,8,512,0,&legacy) && legacy.storage_rows==4096,
           "the diagnostic legacy surface retains its old storage height");
    expect(std::abs(compact.v0*compact.storage_rows-4.0f)<0.001f &&
           std::abs(compact.v1*compact.storage_rows-1916.0f)<0.001f &&
           std::abs(legacy.v0*legacy.storage_rows-4.0f)<0.001f &&
           std::abs(legacy.v1*legacy.storage_rows-1916.0f)<0.001f,
           "compact and legacy mappings sample the same native pixel centres");
    expect(psx_temporal_target_layout(320,256,4,512,1,&full) && full.storage_rows==1025,
           "a visible band reaching the half-height boundary retains one clear guard texel");
    expect(psx_temporal_target_layout(320,512,4,512,1,&full) && full.storage_rows==2048,
           "a full-height surface needs no extra guard texel");
    expect(!psx_temporal_target_layout(INT_MAX,240,8,512,1,&full) &&
           !psx_temporal_target_layout(320,513,4,512,1,&full) &&
           !psx_temporal_target_layout(320,240,0,512,1,&full),
           "invalid and overflowing dimensions are refused before any allocation");
}

void test_live_display_reserves_a_native_slot() {
    PsxLivePresentation plan{};
    expect(psx_live_presentation_sample(&plan, 1, 16667, 8333, 1) == 0.5f,
           "a 120 Hz display gets a single midpoint for a 60 Hz capture");
    expect(psx_live_presentation_sample(&plan, 1, 16667, 8333, 1) == 1.0f,
           "the second slot is reserved for the game image");
    psx_live_presentation_shown(&plan, 1, 1.0f);
    expect(psx_live_presentation_sample(&plan, 2, 16667, 8333, 0) == 1.0f,
           "a busy render pipeline gives the slot directly to the game image");
    psx_live_presentation_shown(&plan, 2, 1.0f);
    expect(psx_live_presentation_sample(&plan, 2, 16667, 8333, 1) == 1.0f,
           "a pair that already showed its endpoint cannot generate a frame behind it");
    expect(psx_live_presentation_sample(&plan, 3, 16667, 8333, 1) == 0.5f,
           "the next ready capture can interpolate again");
    expect(psx_live_presentation_sample(&plan, 4, 16667, 8333, 1) == 1.0f,
           "a missed endpoint gives the next available slot to the game");
}

void test_live_display_carries_fractional_slots() {
    PsxLivePresentation plan{};
    unsigned shown = 0;
    for (uint64_t capture = 1; capture <= 5; ++capture) {
        for (int slot = 0; slot < 4; ++slot) {
            const float alpha = psx_live_presentation_sample(&plan, capture, 16667, 6944, 1);
            ++shown;
            psx_live_presentation_shown(&plan, capture, alpha);
            if (alpha == 1.0f) break;
        }
        expect(plan.native_capture == capture, "every live pair offers an endpoint");
    }
    expect(shown == 12, "five 60 Hz captures use twelve slots on a 144 Hz display");
}

void test_live_display_smooths_capture_jitter() {
    constexpr uint64_t display_period = 8333;
    constexpr uint64_t source_period = 2 * display_period;
    constexpr uint64_t jitter = 4300;
    PsxLivePresentation plan{};
    uint64_t capture = 0;
    for (const uint64_t elapsed : {source_period, source_period - jitter, source_period + jitter, source_period}) {
        ++capture;
        expect(psx_live_presentation_sample(&plan, capture, elapsed, display_period, 1) == 0.5f,
               "one short interval and its correction preserve the midpoint");
        expect(psx_live_presentation_sample(&plan, capture, elapsed, display_period, 1) == 1.0f,
               "the smoothed plan still reserves an endpoint");
        psx_live_presentation_shown(&plan, capture, 1.0f);
    }
}

void test_live_display_preserves_endpoints_when_the_source_rate_changes() {
    constexpr uint64_t display_period = 16667;
    constexpr uint64_t slow_period = 2 * display_period;
    for (const bool previous_shown : {false, true}) {
        PsxLivePresentation plan{};
        expect(psx_live_presentation_sample(&plan, 1, slow_period, display_period, 1) == 0.5f,
               "a 30 Hz frame has room for a midpoint at 60 Hz");
        if (previous_shown) psx_live_presentation_shown(&plan, 1, 1.0f);
        expect(psx_live_presentation_previous_due(&plan, 2, display_period, display_period) == !previous_shown,
               "a pending endpoint survives the change from 30 to 60 Hz");
        psx_live_presentation_shown(&plan, 1, 1.0f);
        expect(psx_live_presentation_sample(&plan, 2, display_period, display_period, 1) == 1.0f,
               "the faster source leaves no extra slot even while its estimate catches up");
        psx_live_presentation_shown(&plan, 2, 1.0f);

        bool has_midpoint = false;
        for (uint64_t capture = 3; capture < 8; ++capture) {
            expect(!psx_live_presentation_previous_due(&plan, capture, slow_period, display_period),
                   "a shown endpoint is not repeated when the source slows again");
            if (psx_live_presentation_sample(&plan, capture, slow_period, display_period, 1) < 1.0f) {
                has_midpoint = true;
                expect(psx_live_presentation_sample(&plan, capture, slow_period, display_period, 1) == 1.0f,
                       "the slower source still reserves a native slot");
            }
            psx_live_presentation_shown(&plan, capture, 1.0f);
        }
        expect(has_midpoint, "interpolation resumes at the slower source rate");
    }
}

void test_live_display_clock_keeps_slots_and_never_catches_up() {
    constexpr uint64_t period = 8333, lead = 1500, slack = 1000;
    expect(psx_live_presentation_next_slot(100000, 100500, 100200, period, lead, slack) == 108333,
           "small swap jitter leaves the next slot on the original lattice");
    expect(psx_live_presentation_next_slot(100000, 102100, 102000, period, lead, slack) == 110333,
           "a late swap moves the next deadline forward by a full interval");
    expect(psx_live_presentation_next_slot(100000, 121000, 100000, period, lead, slack) == 124999,
           "empty or missed slots are skipped rather than delivered in a burst");
    expect(psx_live_presentation_next_slot(100000, 105000, 100000, period, 7000, slack) == 108333,
           "an incomplete preparation lead starts immediately without dropping a still-future slot");
    expect(psx_live_presentation_next_slot(0, 105000, 100000, period, lead, slack) == 108333,
           "a new pair cannot follow a direct swap too closely");
    expect(!psx_live_presentation_slot_after_swap(104959, 100000, period, slack) &&
               psx_live_presentation_slot_after_swap(108333, 100000, period, slack),
           "the recorded 4.96 ms catch-up interval is rejected at 120 FPS");
}

void test_live_pair_preparation_and_ordered_draws() {
    constexpr uint64_t capture = 100000, source = 16667, period = 4167;
    expect(psx_live_pair_anchor(capture, 102000, 3400, source, period) == 102000 &&
               psx_live_pair_anchor(capture, 105000, 3400, source, period) == 103400 &&
               psx_live_pair_anchor(capture, 112000, 9200, source, period) == 104167,
           "pair timing credits only measured publication delay capped at a single host slot");
    expect(psx_live_pair_anchor(capture, 116667, 4500, source, period) == capture &&
               psx_live_pair_anchor(capture, 99000, 4500, source, period) == capture &&
               psx_live_pair_anchor(capture, 105000, 4500, source, 8333) == capture,
           "stale captures and lower display ratios retain their source time");
    PsxLivePresentation plan{};
    plan.capture = 11;
    plan.extra = 2;
    expect(psx_live_follow_draw(&plan, 11, 11) && !psx_live_follow_draw(&plan, 11, 10) &&
               !psx_live_follow_draw(&plan, 12, 12), "only the immediately preceding phase of this pair qualifies");
    plan.native_capture = 11;
    expect(!psx_live_follow_draw(&plan, 11, 11), "a native endpoint closes the pair");
    plan.native_capture = 10;
    plan.extra = 3;
    expect(!psx_live_follow_draw(&plan, 11, 11), "a third draw must check progress again");
}

void test_high_rate_immediate_window() {
    constexpr uint64_t source = 16667, period = 4167, slack = 520, capture = 100000;
    expect(psx_live_presentation_window(period, capture, source, 110000, 0) == UINT64_MAX &&
               psx_live_presentation_window(8333, capture, source, 110000, 1) == UINT64_MAX,
           "synchronized presentation and a single midpoint keep their pacing");
    expect(psx_live_presentation_window(period, capture, period * 3 - 1, 110000, 1) == UINT64_MAX &&
               psx_live_presentation_window(period, capture, period * 3, 110000, 1) == 2501,
           "the most recent source interval must fit three complete slots before extending a deadline");
    expect(psx_live_presentation_optional_on_time(109999, 110000) &&
               !psx_live_presentation_optional_on_time(110000, 110000),
           "window setup reaching the target must cancel an optional draw admitted one tick before it");
    PsxLivePresentation late{};
    late.capture = 42;
    late.native_capture = 41;
    late.slots = 4;
    late.extra = 1;
    const uint64_t boundary = 2 * period + slack;
    expect(psx_live_pair_can_replan(&late, boundary + 1, period, slack) &&
               !psx_live_pair_can_replan(&late, boundary, period, slack) &&
               !psx_live_pair_can_replan(&late, UINT64_MAX, period, slack) &&
               !psx_live_pair_can_replan(&late, 0, period, slack),
           "a missed first quarter can be replanned only inside a sufficiently long immediate window");
    late.extra = 2;
    expect(!psx_live_pair_can_replan(&late, source, period, slack), "a later phase cannot reopen a pair");
    late.extra = 0;
    late.native_capture = late.capture;
    expect(!psx_live_pair_can_replan(&late, source, period, slack), "a shown endpoint remains closed");
    const auto grace = psx_live_presentation_grace(5000, period, slack);
    const auto next = psx_live_presentation_next_slot(110000, 110000 + grace - 1, 110000 + grace - 1,
                                                       period, 1000, slack);
    expect(grace == 833 && next <= 115000 && psx_live_presentation_grace(UINT64_MAX, period, slack) == slack &&
               psx_live_presentation_grace(period, period, slack) == slack,
           "a late submission cannot spend the full period reserved for a native slot");
    const auto window = psx_live_presentation_window(period, capture, source, 110000, 1);
    expect(window == 6667 && psx_live_presentation_window(period, capture, source, 117000, 1) == 0,
           "the swap window ends at the next source interval");
    PsxLivePresentation plan{};
    const auto first = psx_live_presentation_sample(&plan, 1, source, period, 1);
    expect(first == 0.25f && psx_live_presentation_fit(&plan, first, window, period, slack, 0) == 1.0f / 3.0f,
           "two remaining intermediate slots divide motion in thirds");
    const auto second = psx_live_presentation_sample(&plan, 1, source, period, 1);
    expect(psx_live_presentation_fit(&plan, second, 1000, period, slack, 1) == 2.0f / 3.0f &&
               psx_live_presentation_sample(&plan, 1, source, period, 1) == 1.0f,
           "the next sample keeps the established step and the final slot stays native");
}

void test_last_intermediate_after_a_shown_quarter() {
    constexpr uint64_t source = 16667, period = 4167, slack = 520;
    PsxLivePresentation plan{};
    const auto quarter = psx_live_presentation_sample(&plan, 1, source, period, 1);
    expect(quarter == 0.25f, "four slots begin with a quarter");
    psx_live_presentation_shown(&plan, 1, quarter);
    const auto half = psx_live_presentation_sample(&plan, 1, source, period, 1);
    const int follow = psx_live_follow_draw(&plan, 1, 1);
    expect(psx_live_presentation_fit(&plan, half, UINT64_MAX, period, slack, follow) == 0.5f &&
               psx_live_presentation_fit(&plan, half, period + slack + 1, period, slack, follow) == 0.5f &&
               psx_live_presentation_fit(&plan, half, period + slack, period, slack, 0) == 0.5f,
           "keep the midpoint when another phase fits or the quarter was not shown");
    const auto last = psx_live_presentation_fit(&plan, half, period + slack, period, slack, follow);
    expect(last - quarter == 1.0f - last, "the last two steps after the quarter cover equal distances");
    psx_live_presentation_shown(&plan, 1, last);
    expect(psx_live_presentation_sample(&plan, 1, source, period, 1) == 1.0f,
           "a shortened pair goes straight to the native endpoint");
}

void test_late_endpoint_preserves_the_next_slot() {
    constexpr uint64_t captured = 100000, duration = 16667, period = 4166, slot = 120000;
    const auto endpoint = [&](uint64_t previous, uint64_t deadline) {
        return psx_live_presentation_endpoint_target(deadline, previous, period, captured, duration);
    };
    const auto target = endpoint(111667, slot);
    expect(target == 118750 && psx_live_presentation_next_slot(slot, target, target, period, 3500, 520) == slot + period,
           "an overdue endpoint can use part of a vacant slot without shifting the next phase");
    expect(endpoint(115500, slot) == 115500 + period && endpoint(116000, slot) == slot,
           "a preceding swap still reserves its complete period");
    expect(endpoint(0, slot) == slot && endpoint(110000, 118750) == 118750 &&
               endpoint(110000, 120833) == 120833 && endpoint(90000, 99999) == 99999,
           "startup, timely frames, a full interval of backlog and stale targets retain their deadlines");
}

void test_live_display_prepares_and_retries_inside_the_same_slot() {
    constexpr uint64_t freq = 1000000, period = 8333;
    const uint64_t slack = psx_live_presentation_slack(period, freq);
    expect(slack == 1000 && psx_live_presentation_cost(0, freq) == 1000,
           "the clock only tolerates a small fraction of a presentation interval");
    expect(psx_live_presentation_lead(period, 2000, slack) == 3000 &&
               psx_live_presentation_lead(period, 10000, slack) == period - slack,
           "preparation lead is bounded even when the optional GPU work grows expensive");
    expect(psx_live_presentation_after_poll(0.5f, 108999, 110000, freq) == 0.5f &&
               psx_live_presentation_after_poll(0.5f, 109000, 110000, freq) == 1.0f &&
               psx_live_presentation_after_poll(0.5f, 109001, 110000, freq) == 1.0f &&
               psx_live_presentation_after_poll(0.5f, 110001, 110000, freq) == 1.0f,
           "a ready fence with at most one millisecond left must select the current endpoint");
    PsxLivePresentation plan{};
    psx_live_presentation_sample(&plan, 1, 16668, 4167, 1);
    plan.draw_ticks = 2400;
    expect(!psx_live_presentation_redraw_late(&plan, 109000, 110000), "the first phase has no earlier draw");
    psx_live_presentation_sample(&plan, 1, 16668, 4167, 1);
    expect(!psx_live_presentation_redraw_late(&plan, 108399, 110000) &&
               psx_live_presentation_redraw_late(&plan, 108400, 110000) &&
               psx_live_presentation_redraw_late(&plan, 110001, 110000),
           "a prepared redraw needs time for the remaining work of this pair");
    plan.draw_ticks = UINT64_MAX;
    expect(!psx_live_presentation_redraw_late(&plan, 107916, 110000) &&
               psx_live_presentation_redraw_late(&plan, 107917, 110000),
           "a stall reserves at most half a slot");
    plan.draw_ticks = 1200;
    expect(!psx_live_presentation_redraw_late(&plan, 109500, 110000), "a cheap draw keeps the existing deadline");
    psx_live_presentation_drop_optional(&plan, 1);
    expect(psx_live_presentation_sample(&plan, 1, 16668, 4167, 1) == 1.0f, "the native endpoint remains due");
    psx_live_presentation_shown(&plan, 1, 1.0f);
    psx_live_presentation_sample(&plan, 2, 16668, 4167, 1);
    expect(!plan.draw_ticks, "a new pair starts without an estimate");
    plan.draw_ticks = 2400;
    psx_live_presentation_sample(&plan, 2, 16668, 4000, 1);
    expect(!plan.draw_ticks, "changing the display period discards the old estimate");
    expect(psx_live_presentation_retry(100000, 103000, 101500, 500) == 101500,
           "a predicted capture can wake the presenter before its existing deadline");
    expect(psx_live_presentation_retry(100000, 103000, 104000, 500) == 0 &&
               psx_live_presentation_retry(102700, 103000, 0, 500) == 0,
           "a retry cannot shift an expired slot or steal the next one");
    expect(psx_live_pending_retry(100000, 103000, 104000, freq, 1) == 100251 &&
               !psx_live_pending_retry(100000, 103000, 104000, freq, 0) &&
               !psx_live_pending_retry(102749, 103000, 104000, freq, 1) &&
               !psx_live_pending_retry(103001, 103000, 104000, freq, 1) &&
               !psx_live_pending_retry(100000, 103000, 101500, freq, 1),
           "only a pending copy can retry a stale prediction and only inside its preparation window");
    const uint64_t upcoming = psx_live_presentation_window(4166, 100000, 16667, 104166, 1);
    const uint64_t grace = psx_live_presentation_grace(upcoming, 4166, 520);
    expect(psx_live_successor_retry(101000, 104166, 3900, grace, freq) == 101251 &&
               !psx_live_successor_retry(101000, 104166, 3900, 520, freq),
           "the first phase of the copied pair can still fit after the old endpoint ran out of time");
    expect(!psx_live_successor_retry(102915, 104166, 1000, grace, freq) &&
               !psx_live_successor_retry(104167, 104166, 1000, grace, freq) &&
               !psx_live_successor_retry(1, 999, 1000, grace, freq),
           "a retry leaves a full millisecond for the UI, including near clock startup");
}

void test_live_display_keeps_a_ready_pairs_endpoint_at_the_next_slot() {
    constexpr uint64_t period = 8333, source = 16683, lead = 1500, slack = 1000;
    PsxLivePresentation plan{};
    expect(psx_live_presentation_sample(&plan, 1, source, period, 1) == 0.5f,
           "a complete pair gets its midpoint first");
    const uint64_t midpoint = 111530;
    const uint64_t endpoint = psx_live_presentation_next_slot(108333, midpoint, midpoint, period, lead, slack);
    expect(endpoint == midpoint + period && psx_live_presentation_sample(&plan, 1, source, period, 1) == 1.0f,
           "a delayed midpoint still holds its native endpoint for a full target interval");
    psx_live_presentation_shown(&plan, 1, 1.0f);
    expect(psx_live_presentation_sample(&plan, 2, source, period, 0) == 1.0f,
           "backpressure drops optional work instead of growing a queue of endpoints");
}

void test_live_display_rechecks_expiry_after_wait_and_leads_synchronized_swaps() {
    constexpr uint64_t period = 8333, slack = 1000, deadline = 108333;
    expect(psx_live_presentation_optional_on_time(107900, deadline + slack),
           "an optional picture prepared before its slot may wait for it");
    expect(!psx_live_presentation_optional_on_time(109433, deadline + slack) &&
               !psx_live_presentation_optional_on_time(deadline + slack, deadline + slack),
           "an overshooting timer expires the prepared optional picture before swap");
    expect(psx_live_presentation_swap_target(deadline, 100000, period, slack, 0) == deadline,
           "immediate and adaptive presentation wait for the target slot");
    const uint64_t submit = psx_live_presentation_swap_target(deadline, 100000, period, slack, 1);
    expect(submit == 107333 && submit < deadline &&
               psx_live_presentation_slot_after_swap(submit, 100000, period, slack),
           "synchronized presentation submits before the intended 120 Hz vblank without risking a short interval");
    expect(psx_live_presentation_swap_target(deadline, 100500, period, slack, 1) == 107833,
           "a late preceding swap limits the synchronized submission lead");
}

void test_live_display_canceled_optional_reserves_the_endpoint_at_higher_ratios() {
    constexpr uint64_t period = 8333;
    for (const unsigned slots : {2u, 3u, 4u}) {
        const uint64_t source = period * slots;
        PsxLivePresentation plan{};
        expect(psx_live_presentation_sample(&plan, 1, source, period, 1) == 1.0f / static_cast<float>(slots),
               "the first optional phase is available at every display ratio");
        psx_live_presentation_drop_optional(&plan, 1);
        expect(psx_live_presentation_sample(&plan, 1, source, period, 1) == 1.0f,
               "a canceled optional draw reserves the next slot for the native endpoint, even at 4:1");
        expect(psx_live_presentation_previous_due(&plan, 2, source, period),
               "a newer published pair still preserves the retained native endpoint after cancellation");
        psx_live_presentation_shown(&plan, 1, 1.0f);
        expect(psx_live_presentation_sample(&plan, 2, source, period, 1) == 1.0f / static_cast<float>(slots),
               "the next complete pair may interpolate again after the endpoint is shown");
    }
}

void test_the_log_numbers_pictures_from_its_start() {
    auto log = std::make_unique<PsxShownLog>();
    psx_shown_log_begin(log.get());
    expect(psx_shown_log_add(log.get(), 0u, 0, 1.0f, 3840, 2160, 0u, 0u) == 0u, "the first picture is number 0");
    expect(psx_shown_log_add(log.get(), 1u, 1, 0.25f, 3840, 2160, 8333u, 0u) == 1u, "the next one 1");
    PsxShownPicture out[4]{};
    expect(psx_shown_log_take(log.get(), out, 4u) == 2u, "both are taken");
    expect(out[0].frame == 0u && out[0].kind == 0u && out[0].alpha == 1.0f, "a game frame's own swap in the log's first VBlank");
    expect(out[1].sequence == 1u && out[1].frame == 1u && out[1].kind == 1u && out[1].alpha == 0.25f && out[1].width == 3840u &&
               out[1].height == 2160u && out[0].micros == 0u && out[1].micros == 8333u,
           "an in-between picture keeps its game frame, its place, the window's size and its time");
    expect(psx_shown_micros(10000000u + 83330u, 10000000u, 10000000u) == 8333u && psx_shown_micros(48000u * 7200u, 0u, 48000u) == 7200000000u,
           "a counter's reading is microseconds since the log began, at any frequency and past an hour");
    expect(psx_shown_micros(5u, 9u, 10000000u) == 0u && psx_shown_micros(9u, 5u, 0u) == 0u, "a reading before the beginning or no frequency is 0, never a wrapped time");
    expect(psx_shown_log_take(log.get(), out, 4u) == 0u, "a picture is taken once");
}

void test_a_full_log_counts_the_lost_and_keeps_numbering() {
    auto log = std::make_unique<PsxShownLog>();
    psx_shown_log_begin(log.get());
    for (uint32_t i = 0; i < PSX_SHOWN_LOG_SIZE + 3u; ++i) psx_shown_log_add(log.get(), i, 1, 0.5f, 640, 360, i, 0u);
    expect(log->lost == 3u, "pictures past a full ring are counted lost");
    std::vector<PsxShownPicture> out(PSX_SHOWN_LOG_SIZE);
    expect(psx_shown_log_take(log.get(), out.data(), PSX_SHOWN_LOG_SIZE) == PSX_SHOWN_LOG_SIZE, "the ring gives what it kept");
    expect(psx_shown_log_add(log.get(), 0u, 1, 0.5f, 640, 360, 0u, 0u) == PSX_SHOWN_LOG_SIZE + 3u, "the next picture's number counts the lost ones");
    PsxShownPicture one{};
    expect(psx_shown_log_take(log.get(), &one, 1u) == 1u && one.sequence == PSX_SHOWN_LOG_SIZE + 3u, "and it is kept once there is room");
}

void test_a_frame_is_named_by_its_vblank() {
    expect(psx_shown_frame_of(1000u + 3u * 564480u + 7u, 1000u, 564480u) == 3u, "a present within the fourth VBlank's period is frame 3");
    expect(psx_shown_frame_of(1000u + 564480u, 1000u, 564480u) == 1u && psx_shown_frame_of(1000u + 564479u, 1000u, 564480u) == 0u,
           "a VBlank's first cycle begins its frame");
    expect(psx_shown_frame_of(900u, 1000u, 564480u) == 0u && psx_shown_frame_of(5000u, 1000u, 0u) == 0u,
           "a clock before the first VBlank or no period is frame 0, never a wrapped one");
}

std::vector<PsxShownPicture> script_of(std::initializer_list<std::pair<uint32_t, float>> pictures) {
    std::vector<PsxShownPicture> out;
    uint32_t sequence = 0;
    for (const auto &[frame, alpha] : pictures) out.push_back({sequence++, frame, alpha, 640, 360, static_cast<uint8_t>(alpha < 1.0f)});
    return out;
}

void test_the_script_presents_each_picture_at_its_game_frame() {
    std::vector<PsxShownPicture> pictures = script_of({{1u, 0.25f}, {1u, 0.75f}, {2u, 0.5f}, {3u, 1.0f}});
    PsxShownScript script{pictures.data(), static_cast<uint32_t>(pictures.size()), 0, 0, 0, 0, 0, 0, 0};
    float alpha = -1.0f;
    expect(psx_shown_script_step(&script, 0u, 0u, 2, &alpha) == PSX_SHOWN_WAIT, "it waits for the game frame its first picture follows");
    expect(!psx_shown_script_drained(&script, 1u) && psx_shown_script_drained(&script, 0u),
           "the game frame after the waiting one may come, the one after a picture still owed may not");
    expect(psx_shown_script_step(&script, 1u, 0u, 2, &alpha) == PSX_SHOWN_PRESENT && alpha == 0.25f, "then the first picture at its place");
    psx_shown_script_presented(&script);
    expect(psx_shown_script_step(&script, 1u, 0u, 2, &alpha) == PSX_SHOWN_PRESENT && alpha == 0.75f, "then the second one of that frame");
    psx_shown_script_presented(&script);
    expect(psx_shown_script_drained(&script, 1u), "with both shown the next game frame may come");
    expect(psx_shown_script_step(&script, 1u, 0u, 2, &alpha) == PSX_SHOWN_WAIT, "and nothing more is drawn before it");
    expect(psx_shown_script_step(&script, 2u, 0u, 2, &alpha) == PSX_SHOWN_PRESENT && alpha == 0.5f, "the next frame's picture");
    psx_shown_script_presented(&script);
    expect(psx_shown_script_step(&script, 3u, 0u, 2, &alpha) == PSX_SHOWN_PRESENT && alpha == 1.0f, "a game frame's own swap shows that frame");
    psx_shown_script_presented(&script);
    expect(psx_shown_script_step(&script, 4u, 0u, 2, &alpha) == PSX_SHOWN_DONE && script.shown == 4u && script.missed == 0u,
           "the script ends with every picture shown");
}

void test_a_game_frames_own_swap_shows_that_frame() {
    std::vector<PsxShownPicture> pictures = {{0u, 2u, 0.3f, 640, 360, 0u}};
    PsxShownScript script{pictures.data(), 1u, 0, 0, 0, 0, 0, 0, 0};
    float alpha = -1.0f;
    expect(psx_shown_script_step(&script, 2u, 0u, 1, &alpha) == PSX_SHOWN_PRESENT && alpha == 1.0f,
           "a swap the game made itself shows the later frame whatever place it was logged with");
}

void test_one_retained_frame_cannot_interpolate() {
    PsxShownPicture pair{0u, 8u, 0.5f, 960, 540, 1u, 0u, 5u};
    PsxShownScript match{&pair, 1u}, mismatch{&pair, 1u};
    float mix = 0.0f;
    expect(psx_shown_script_step(&match, 8u, 4u, 2, &mix) == PSX_SHOWN_PRESENT && mix == .5f &&
           psx_shown_script_step(&mismatch, 8u, 6u, 2, &mix) == PSX_SHOWN_DONE && mismatch.missed == 1u,
           "4 to 8 and 6 to 8 have different endpoints even with identical alpha");
    std::vector<PsxShownPicture> pictures = script_of({{2u, 0.5f}, {2u, 1.0f}});
    PsxShownScript script{pictures.data(), 2u, 0, 0, 0, 0, 0, 0, 0};
    float alpha = -1.0f;
    expect(psx_shown_script_step(&script, 2u, 0u, 1, &alpha) == PSX_SHOWN_PRESENT && alpha == 1.0f && script.missed == 1u,
           "one retained frame can show an endpoint but not an intermediate picture");
}

void test_a_direct_swap_consumes_its_saved_picture_once() {
    std::vector<PsxShownPicture> pictures = {{0u, 0u, 1.0f}, {1u, 0u, 1.0f, 640, 360, 1u}};
    PsxShownScript script{pictures.data(), 2u, 0, 0, 0, 0, 0, 0, 0};
    expect(psx_shown_script_native_presented(&script, 0u) && script.shown == 1u && script.next == 1u,
           "the direct swap consumes the saved game frame");
    expect(!psx_shown_script_native_presented(&script, 0u) && script.shown == 1u,
           "the next recorded presenter picture remains distinct");
}

void test_pictures_it_can_no_longer_draw_are_missed() {
    std::vector<PsxShownPicture> pictures = script_of({{0u, 0.5f}, {1u, 0.5f}, {2u, 0.3f}, {2u, 0.6f}, {4u, 0.5f}});
    PsxShownScript script{pictures.data(), static_cast<uint32_t>(pictures.size()), 0, 0, 0, 0, 0, 0, 0};
    float alpha = -1.0f;
    expect(psx_shown_script_step(&script, 0u, 0u, 0, &alpha) == PSX_SHOWN_WAIT && script.next == 0u && script.missed == 0u,
           "the first saved frame waits for a snapshot without being missed");
    expect(psx_shown_script_step(&script, 2u, 0u, 2, &alpha) == PSX_SHOWN_PRESENT && alpha == 0.3f && script.missed == 2u,
           "a picture of a game frame already replaced is missed, the current frame's is drawn");
    psx_shown_script_presented(&script);
    psx_shown_script_presented(&script);
    expect(psx_shown_script_step(&script, 3u, 0u, 2, &alpha) == PSX_SHOWN_WAIT && psx_shown_script_drained(&script, 3u),
           "a game frame with no picture of its own lets the next come at once");
    expect(psx_shown_script_step(&script, 5u, 0u, 2, &alpha) == PSX_SHOWN_DONE && script.missed == 3u && script.shown == 2u,
           "a frame passed by is missed too");
    expect(script.late == 1u, "only the picture missed after one was shown counts as the replay falling behind");
}

}  // namespace

int main() {
    int gaps[3]{};
    expect(psx_shown_schedule(gaps,"4,5,13",4,3) && gaps[0]==0 && gaps[1]==0 && gaps[2]==7,
           "both capture paths select the same sparse presentations");
    expect(!psx_shown_schedule(gaps,"4,4,13",4,3) && !psx_shown_schedule(gaps,"4,5",4,3),
           "duplicate and incomplete schedules cannot silently shift a comparison");
    const auto phase = gpu_scene_phase(.5f,20,21,65535,65536,20,21);
    expect(phase.water_valid && phase.water==65535.5f && phase.current==.5f && phase.departing==-.5f,
           "liquid phase survives wrap and departing art advances from the earlier endpoint");
    const auto mixed = gpu_scene_phase(.5f,20,21,20,21,20,-2);
    expect(mixed.current==0.f && mixed.departing==-.5f && gpu_scene_animated(20,21,20,-2),
           "a mixed effect clock leaves independently animated water and departing art intact");
    const auto flash = gpu_scene_phase(.5f,20,23,-1,-1,20,-2);
    expect(flash.flash_pair && flash.current==0.f, "a screen pulse has its own clock even with mixed sprite ticks");
    const auto lens = gpu_scene_lens(PSX_CAMERA_PANINI,568.f,32.f,160.f,160.f);
    const auto light = gpu_scene_lighting(lens,1136.f,480.f,4,32.f,100.f,1.f,1);
    expect(light.teleport_warp && light.projection[3]==480.f && light.view[3]==1.f,
           "a rotated camera applies pitch once and preserves the teleport flag");
    test_native_and_scene_publication_are_independent();
    test_ao_grid();
    test_temporal_target_layout();
    expect(psx_live_native_rate_matches(59.94, 60.0) && psx_live_native_rate_matches(59.94, 59.8) &&
               psx_live_native_rate_matches(50.0, 50.0),
           "rounded NTSC or PAL target rates match native cadence");
    expect(!psx_live_native_rate_matches(50.0, 60.0) && !psx_live_native_rate_matches(59.94, 90.0) &&
               !psx_live_native_rate_matches(59.94, 30.0) && !psx_live_native_rate_matches(59.94, -1.0),
           "a higher target, lower explicit cap or uncapped target keeps its own presenter");
    test_live_display_reserves_a_native_slot();
    test_live_display_carries_fractional_slots();
    test_live_display_smooths_capture_jitter();
    test_live_display_preserves_endpoints_when_the_source_rate_changes();
    test_live_display_clock_keeps_slots_and_never_catches_up();
    test_high_rate_immediate_window();
    test_last_intermediate_after_a_shown_quarter();
    test_live_pair_preparation_and_ordered_draws();
    test_late_endpoint_preserves_the_next_slot();
    test_live_display_prepares_and_retries_inside_the_same_slot();
    test_live_display_keeps_a_ready_pairs_endpoint_at_the_next_slot();
    test_live_display_rechecks_expiry_after_wait_and_leads_synchronized_swaps();
    test_live_display_canceled_optional_reserves_the_endpoint_at_higher_ratios();
    expect(psx_live_presentation_observe_cost(1000, 40000, 4000) == 4000 &&
               psx_live_presentation_observe_cost(40000, 1000, 4000) < 4000,
           "an optional stall cannot keep the cost estimate above a whole output period");
    test_the_log_numbers_pictures_from_its_start();
    test_a_full_log_counts_the_lost_and_keeps_numbering();
    test_a_frame_is_named_by_its_vblank();
    test_the_script_presents_each_picture_at_its_game_frame();
    test_pictures_it_can_no_longer_draw_are_missed();
    test_a_game_frames_own_swap_shows_that_frame();
    test_one_retained_frame_cannot_interpolate();
    test_a_direct_swap_consumes_its_saved_picture_once();
    if (g_failures != 0) {
        std::cerr << g_failures << " failure(s)\n";
        return 1;
    }
    std::cout << "GPU presentation log and script: PASS\n";
    return 0;
}
