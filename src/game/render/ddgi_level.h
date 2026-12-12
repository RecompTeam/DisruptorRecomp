#pragma once

#include <cstddef>
#include <cstdint>

struct PsxNightVertex;

namespace disruptor::ddgi_level {

/* Hands the renderer every face of the level's rooms, lit as the game lights them near, when they changed and lighting is on. */
void publish_if_changed();
void begin_moving_frame(uint32_t pose);
void note_moving_mesh(uint32_t pose, uint32_t mesh);
void publish_moving_frame(uint32_t pose);
int night_area(std::size_t queued_frames = 0);
const PsxNightVertex *night_geometry(int area, int *vertices);
void invalidate_night_area();

}  // namespace disruptor::ddgi_level
