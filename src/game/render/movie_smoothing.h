#pragma once

extern "C" {
int disruptor_smooth_movies_enabled(void);
void disruptor_smooth_movies_set_enabled(int enabled);
int disruptor_movie_fill_enabled(void);
void disruptor_movie_fill_set_enabled(int enabled);
}
