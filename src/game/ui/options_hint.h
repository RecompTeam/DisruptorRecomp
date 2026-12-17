#pragma once

#ifdef __cplusplus
#include <atomic>
#include <cstdint>

namespace disruptor::menu {
enum class ReturnTo { none, pause, title };
inline std::atomic<ReturnTo> pc_parent{ReturnTo::none};
enum class Cue { silent, move, accept, back };
inline std::atomic<Cue> pc_sound{Cue::silent};
void prepare_pc_font(bool title);
inline std::atomic<ReturnTo> back_sound{ReturnTo::none};

inline bool take_back_sound(ReturnTo place) {
    return back_sound.load(std::memory_order_relaxed) == place && back_sound.compare_exchange_strong(place, ReturnTo::none);
}
}

extern "C" {
#endif
void disruptor_options_hint_open(void);
int disruptor_pc_paused(void);
#ifdef __cplusplus
}
#endif
