#pragma once

#ifdef __cplusplus
#include <atomic>

namespace disruptor::menu {
enum class ReturnTo { none, pause, title };
inline std::atomic<ReturnTo> back_sound{ReturnTo::none};

inline bool take_back_sound(ReturnTo place) {
    return back_sound.load(std::memory_order_relaxed) == place && back_sound.compare_exchange_strong(place, ReturnTo::none);
}
}

extern "C" {
#endif
void disruptor_options_hint_open(void);
#ifdef __cplusplus
}
#endif
