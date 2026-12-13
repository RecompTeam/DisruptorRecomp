#include "game/audio/bass_cut.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>

namespace disruptor::audio {

namespace {

static_assert(std::atomic<int>::is_always_lock_free);

std::atomic<int> g_cut{0};
BassFilter g_output;

}  // namespace

int cut_off_hz(BassCut cut) {
    switch (cut) {
        case BassCut::reduced: return 80;
        case BassCut::tv_speaker: return 160;
        case BassCut::original: break;
    }
    return 0;
}

double BassFilter::Section::step(int channel, double in) {
    if (through) return in;
    double &first = state[channel][0];
    double &second = state[channel][1];
    const double out = b0 * in + first;
    first = b1 * in - a1 * out + second;
    second = b2 * in - a2 * out;
    if (std::fabs(first) < 1e-20) first = 0.0;
    if (std::fabs(second) < 1e-20) second = 0.0;
    return out;
}

BassFilter::Section BassFilter::section_for(int hz, int rate) {
    Section section;
    if (hz == 0 || rate <= 2 * hz) return section;
    const double w0 = 2.0 * std::numbers::pi * hz / rate;
    const double alpha = std::sin(w0) / std::numbers::sqrt2;
    const double a0 = 1.0 + alpha;
    section.through = false;
    section.b0 = (1.0 + std::cos(w0)) / 2.0 / a0;
    section.b1 = -2.0 * section.b0;
    section.b2 = section.b0;
    section.a1 = -2.0 * std::cos(w0) / a0;
    section.a2 = (1.0 - alpha) / a0;
    return section;
}

void BassFilter::run(int16_t *stereo, int frames, BassCut cut, int rate, bool enhance) {
    const int hz = std::max(cut_off_hz(cut), enhance ? 30 : 0);
    if (!stereo || frames <= 0) return;
    const bool switching = fade_left_ > 0 && rate == rate_ && hz != hz_;
    if (switching && hz != previous_hz_) {
        // Finish the active blend before reusing a filter for a third cutoff.
        const int remaining = std::min(frames, fade_left_);
        process(stereo, remaining, enhance);
        frames -= remaining;
        if (!frames) return;
        stereo += 2 * remaining;
    }
    if (switching && hz == previous_hz_) {
        std::swap(previous_, current_);
        std::swap(previous_hz_, hz_);
        fade_left_ = fade_length_ - fade_left_;
    } else if (hz != hz_ || rate != rate_) {
        previous_hz_ = rate == rate_ ? hz_ : -1;
        previous_ = current_;
        current_ = section_for(hz, rate);
        hz_ = hz;
        rate_ = rate;
        fade_length_ = fade_left_ = previous_.through && current_.through ? 0 : std::max(rate / 50, 1);
    }
    if (current_.through && fade_left_ == 0 && !enhance && protection_ == 0.0) return;
    process(stereo, frames, enhance);
}

void BassFilter::process(int16_t *stereo, int frames, bool enhance) {
    const double step = (enhance ? 1.0 : -1.0) / std::max(rate_ / 50, 1);
    for (int frame = 0; frame < frames; ++frame) {
        protection_ = std::clamp(protection_ + step, 0.0, 1.0);
        const double share = fade_left_ > 0 ? 1.0 - static_cast<double>(fade_left_) / fade_length_ : 1.0;
        for (int channel = 0; channel < 2; ++channel) {
            const double in = stereo[2 * frame + channel];
            double out = current_.step(channel, in);
            if (fade_left_ > 0) out = previous_.step(channel, in) * (1.0 - share) + out * share;
            // The high-pass can overshoot even when the incoming mix was below full scale.
            if (protection_ > 0.0 && std::abs(out) > 30000.0)
                out = std::lerp(std::clamp(out, -32768.0, 32767.0), audio_soft_peak(out, 30000.0, 2000.0), protection_);
            stereo[2 * frame + channel] = static_cast<int16_t>(std::clamp(std::lround(out), -32768L, 32767L));
        }
        if (fade_left_ > 0) --fade_left_;
    }
}

void shape_output(int16_t *stereo, int frames, int rate) {
    g_output.run(stereo, frames, static_cast<BassCut>(g_cut.load(std::memory_order_relaxed)), rate, true);
}

}  // namespace disruptor::audio

extern "C" int disruptor_bass_cut(void) { return disruptor::audio::g_cut.load(std::memory_order_relaxed); }

extern "C" void disruptor_bass_cut_set(int cut) {
    disruptor::audio::g_cut.store(std::clamp(cut, 0, 2), std::memory_order_relaxed);
}
