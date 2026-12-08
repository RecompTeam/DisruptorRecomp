#pragma once

#include "game/ui/crosshair_style.h"

#include <cstdint>

namespace disruptor::impact_indicator {

bool enabled();
void set_enabled(bool value);
void begin_pose(uint32_t sequence, int top);
void lift_camera_shift(uint32_t sequence, int32_t height_delta);
void reset();
crosshair::Impact shown(int display_y);

} // namespace disruptor::impact_indicator
