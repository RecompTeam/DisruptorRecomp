#pragma once

/* Match the linear slope at the knee. A loud effect on one side must not modulate the opposite channel. */
static inline double audio_soft_peak(double sample, double knee, double headroom) {
    const double magnitude = sample < 0.0 ? -sample : sample;
    if (magnitude <= knee) return sample;
    const double excess = magnitude - knee;
    const double limited = knee + excess / (1.0 + excess / headroom);
    return sample < 0.0 ? -limited : limited;
}
