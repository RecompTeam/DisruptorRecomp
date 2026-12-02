#pragma once

#include <cstdint>

namespace disruptor::movies {

void enable(bool enabled);
bool enabled();
void intro(unsigned slot, uint8_t fade);
void movie(unsigned id, uint32_t native_frame);
void clear();

} // namespace disruptor::movies
