#pragma once

#include "game/settings/options.h"
#include "gpu_ddgi.h"

namespace disruptor::render {

inline void apply_shadow_lighting(const settings::Settings& preferences, bool shadows, bool replay) {
    gl_renderer_set_ddgi_shadows(shadows);
    gl_renderer_set_ddgi_sun(settings::sky_lighting_enabled(preferences, shadows, replay));
}

} // namespace disruptor::render
