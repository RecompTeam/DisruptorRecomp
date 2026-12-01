#pragma once

#include "game/settings/game_user_settings.h"

namespace disruptor::retail_options {

enum class Control { music, sound, sway };

void configure(const PSXRecompV4::GameUserSettings &settings, bool replay);
int get(Control control);
void set(Control control, int value);
void state_loaded();

} // namespace disruptor::retail_options
