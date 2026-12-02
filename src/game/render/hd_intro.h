#pragma once

#include "game_host.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace disruptor::hd_intro {

class StillScreens {
public:
    explicit StillScreens(std::filesystem::path directory);
    void note_frame(unsigned slot, uint8_t fade);
    void note_file(unsigned slot, uint8_t fade, const std::filesystem::path& file, unsigned width, unsigned height);
    void clear();
    bool frame(PsxHdIntroFrame &out);

private:
    bool load(unsigned slot, const std::filesystem::path& file, unsigned width, unsigned height);

    std::filesystem::path directory_;
    int slot_ = -1;
    int width_ = 0, height_ = 0;
    uint8_t fade_ = 0;
    int shaded_fade_ = -1;
    std::vector<uint32_t> source_, shaded_;
};

void note_file(unsigned slot, uint8_t fade, const std::filesystem::path& file, unsigned width, unsigned height);
void clear_frame();

} // namespace disruptor::hd_intro
