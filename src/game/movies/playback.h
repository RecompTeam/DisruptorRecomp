#pragma once

#include "game/movies/pack.h"

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>

namespace disruptor::movies {

struct MovieFrame {
    uint32_t index = 0;
    int width = 0, height = 0, picture_y = 0, picture_height = 0;
    std::vector<uint32_t> pixels;
};

class Playback {
public:
    Playback(const HdDecoderApi& api, std::filesystem::path directory);
    ~Playback();
    Playback(const Playback&) = delete;
    Playback& operator=(const Playback&) = delete;
    void request(const Asset& asset, uint32_t native_frame);
    void clear();
    std::shared_ptr<const MovieFrame> frame();
private:
    void work();
    const HdDecoderApi& api_;
    std::filesystem::path directory_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::optional<Asset> asset_;
    uint32_t target_ = 0;
    uint64_t generation_ = 0;
    bool stopping_ = false;
    std::deque<std::shared_ptr<MovieFrame>> queue_;
    std::thread worker_;
};

} // namespace disruptor::movies
