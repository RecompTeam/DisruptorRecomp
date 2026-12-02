#include "game/render/hd_intro.h"

#include "texture_image_decode.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <fstream>
#include <optional>
#include <string>
#include <utility>

namespace disruptor::hd_intro {
namespace {

constexpr unsigned kSlots = 3;
constexpr uint32_t kMinHeight = 240;
constexpr uint32_t kMaxHeight = 2160;
constexpr size_t kDecodedBudget = size_t{2880} * kMaxHeight * 4;

std::optional<StillScreens> g_screens;

uint32_t opaque_pixel(const uint8_t *rgba) {
    const auto channel = [alpha = rgba[3]](uint8_t value) {
        return (static_cast<uint32_t>(value) * alpha + 127u) / 255u;
    };
    return 0xFF000000u | (channel(rgba[0]) << 16) | (channel(rgba[1]) << 8) | channel(rgba[2]);
}

uint32_t darkened_pixel(uint32_t pixel, uint8_t fade) {
    const auto channel = [fade](uint32_t value) {
        return static_cast<uint32_t>(std::max(0, static_cast<int>(value & 255u) - fade));
    };
    return 0xFF000000u | (channel(pixel >> 16) << 16) | (channel(pixel >> 8) << 8) | channel(pixel);
}

} // namespace

StillScreens::StillScreens(std::filesystem::path directory) : directory_(std::move(directory)) {}

bool StillScreens::load(unsigned slot, const std::filesystem::path& path, unsigned width, unsigned height) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error || !size || size > TEXTURE_IMAGE_MAX_ENCODED_BYTES) return false;

    std::vector<uint8_t> encoded(static_cast<size_t>(size));
    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char *>(encoded.data()), static_cast<std::streamsize>(encoded.size()))) return false;
    TextureImageProbe probe;
    std::string diagnostic;
    if (!texture_image_probe(encoded.data(), encoded.size(), kDecodedBudget, probe, diagnostic) ||
        probe.format != TextureImageFormat::Png || !probe.width || probe.height < kMinHeight ||
        probe.height > kMaxHeight || probe.width * 3u != probe.height * 4u ||
        (width && (probe.width != width || probe.height != height))) {
        std::fprintf(stderr, "disruptor: HD intro slot %u: expected a 4:3 PNG, 240-2160 pixels high\n", slot);
        return false;
    }
    DecodedTextureImage decoded;
    if (!texture_image_decode(encoded.data(), encoded.size(), kDecodedBudget, decoded, diagnostic)) {
        std::fprintf(stderr, "disruptor: HD intro slot %u: %s\n", slot, diagnostic.c_str());
        return false;
    }
    if (decoded.width != probe.width || decoded.height != probe.height ||
        decoded.rgba.size() != static_cast<size_t>(probe.width) * probe.height * 4) return false;
    source_.resize(static_cast<size_t>(decoded.width) * decoded.height);
    shaded_.resize(source_.size());
    for (size_t index = 0; index < source_.size(); ++index)
        source_[index] = opaque_pixel(decoded.rgba.data() + index * 4);
    width_ = static_cast<int>(decoded.width);
    height_ = static_cast<int>(decoded.height);
    std::fprintf(stderr, "disruptor: HD intro slot %u: %dx%d\n", slot, width_, height_);
    return true;
}

void StillScreens::note_frame(unsigned slot, uint8_t fade) {
    note_file(slot, fade, directory_ / (std::to_string(slot) + ".png"), 0, 0);
}

void StillScreens::note_file(unsigned slot, uint8_t fade, const std::filesystem::path& file, unsigned width, unsigned height) {
    if (slot >= kSlots) {
        clear();
        return;
    }
    if (slot_ != static_cast<int>(slot)) {
        clear();
        slot_ = static_cast<int>(slot);
        try {
            (void)load(slot, file, width, height);
        } catch (const std::exception &error) {
            std::vector<uint32_t>().swap(source_);
            std::vector<uint32_t>().swap(shaded_);
            width_ = height_ = 0;
            std::fprintf(stderr, "disruptor: HD intro slot %u: %s\n", slot, error.what());
        }
    }
    fade_ = fade;
}

void StillScreens::clear() {
    if (slot_ < 0) return;
    slot_ = -1;
    width_ = height_ = 0;
    shaded_fade_ = -1;
    std::vector<uint32_t>().swap(source_);
    std::vector<uint32_t>().swap(shaded_);
}

bool StillScreens::frame(PsxHdIntroFrame &out) {
    out = {};
    if (source_.empty()) return false;
    if (!fade_) {
        out = {source_.data(), width_, height_};
        return true;
    }
    if (shaded_fade_ != fade_) {
        for (size_t index = 0; index < source_.size(); ++index)
            shaded_[index] = darkened_pixel(source_[index], fade_);
        shaded_fade_ = fade_;
    }
    out = {shaded_.data(), width_, height_};
    return true;
}

void note_file(unsigned slot, uint8_t fade, const std::filesystem::path& file, unsigned width, unsigned height) {
    if (!g_screens) g_screens.emplace(std::filesystem::path{});
    g_screens->note_file(slot, fade, file, width, height);
}

void clear_frame() {
    if (g_screens) g_screens->clear();
}

} // namespace disruptor::hd_intro

extern "C" int psx_game_hd_intro_frame(PsxHdIntroFrame *frame) {
    if (!frame) return 0;
    *frame = {};
    return disruptor::hd_intro::g_screens && disruptor::hd_intro::g_screens->frame(*frame);
}
