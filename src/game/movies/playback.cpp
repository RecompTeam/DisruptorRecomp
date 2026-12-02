#include "game/movies/playback.h"

#include <algorithm>
#include <cstdio>
#include <limits>

namespace disruptor::movies {
namespace {
constexpr size_t kBuffered = 4;

std::string utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::shared_ptr<MovieFrame> decode(const HdDecoderApi& api, HdDecoder* decoder, const Asset& asset, uint32_t index) {
    auto frame = std::make_shared<MovieFrame>();
    frame->index = index;
    frame->width = static_cast<int>(asset.video.width);
    frame->height = frame->width * 3 / 4;
    frame->picture_height = static_cast<int>(asset.video.height);
    frame->picture_y = (frame->height - frame->picture_height) / 2;
    frame->pixels.resize(static_cast<size_t>(frame->width) * frame->height, 0xff000000u);
    const size_t offset = static_cast<size_t>(frame->picture_y) * frame->width;
    if (!api.read(decoder, index, frame->pixels.data() + offset, static_cast<size_t>(frame->width) * frame->picture_height))
        return {};
    return frame;
}
} // namespace

Playback::Playback(const HdDecoderApi& api, std::filesystem::path directory)
    : api_(api), directory_(std::move(directory)) {}

Playback::~Playback() {
    {
        std::scoped_lock lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_one();
    if (worker_.joinable()) worker_.join();
}

void Playback::request(const Asset& asset, uint32_t native_frame) {
    if (asset.kind != Kind::movie || native_frame < asset.first_frame || native_frame - asset.first_frame >= asset.video.frames) {
        clear();
        return;
    }
    const uint32_t index = native_frame - asset.first_frame;
    std::scoped_lock lock(mutex_);
    if (!asset_ || asset_->id != asset.id || asset_->language != asset.language || index < target_) {
        asset_ = asset;
        ++generation_;
        queue_.clear();
    }
    target_ = index;
    while (!queue_.empty() && queue_.front()->index < target_) queue_.pop_front();
    if (!worker_.joinable()) worker_ = std::thread(&Playback::work, this);
    changed_.notify_one();
}

void Playback::clear() {
    std::scoped_lock lock(mutex_);
    if (!asset_) return;
    asset_.reset();
    ++generation_;
    queue_.clear();
    changed_.notify_one();
}

std::shared_ptr<const MovieFrame> Playback::frame() {
    std::scoped_lock lock(mutex_);
    if (!queue_.empty() && queue_.front()->index == target_) return queue_.front();
    return {};
}

void Playback::work() {
    std::unique_ptr<HdDecoder, decltype(api_.close)> decoder(nullptr, api_.close);
    uint64_t opened = std::numeric_limits<uint64_t>::max();
    bool failed = false;
    std::unique_lock lock(mutex_);
    auto next = [&] { return queue_.empty() ? target_ : queue_.back()->index + 1; };
    while (!stopping_) {
        changed_.wait(lock, [&] {
            return stopping_ || generation_ != opened ||
                (asset_ && !failed && queue_.size() < kBuffered && next() < asset_->video.frames);
        });
        if (stopping_) break;
        if (generation_ != opened) {
            const auto asset = asset_;
            opened = generation_;
            lock.unlock();
            decoder.reset();
            failed = false;
            try {
                if (asset) {
                    const auto file = directory_ / asset->filename();
                    if (matches(file, *asset, true)) decoder.reset(api_.open(utf8(file).c_str(), &asset->video));
                    if (!decoder) {
                        failed = true;
                        std::fprintf(stderr, "disruptor: HD movie %u unavailable, using the original\n", asset->id);
                    } else std::fprintf(stderr, "disruptor: HD movie %u ready (%ux%u, %u frames at %u FPS)\n",
                        asset->id, asset->video.width, asset->video.height, asset->video.frames, asset->video.fps);
                }
            } catch (const std::exception&) { failed = true; }
            lock.lock();
            continue;
        }
        const Asset asset = *asset_;
        const uint32_t index = next();
        lock.unlock();
        std::shared_ptr<MovieFrame> picture;
        try { picture = decode(api_, decoder.get(), asset, index); }
        catch (const std::exception&) {}
        lock.lock();
        if (opened != generation_) continue;
        if (!picture) {
            failed = true;
            std::fprintf(stderr, "disruptor: HD movie %u frame %u unavailable, using the original\n", asset.id, index);
        } else if (index >= target_) queue_.push_back(std::move(picture));
    }
}

} // namespace disruptor::movies
