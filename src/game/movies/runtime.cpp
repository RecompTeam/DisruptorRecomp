#include "game/movies/runtime.h"

#include "game/language/language.h"
#include "game/movies/codec_library.h"
#include "game/movies/playback.h"
#include "game/render/hd_intro.h"
#include "game/settings/user_folder.h"
#include "game_host.h"

#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace disruptor::movies {
namespace {

std::string_view language() {
    const char* name = disruptor_language_disc_name();
    return name && *name ? name : "English";
}

class Runtime {
public:
    Runtime(const std::filesystem::path& root, const std::filesystem::path& program)
        : lock_(root / ".playback.lock", false), codec_(program) {
        if (!lock_) throw std::runtime_error("HD movies are being removed");
        auto pack = installed(root);
        if (!pack) throw std::runtime_error("HD movie pack is not installed");
        pack_ = std::move(*pack);
        if (codec_.api()) playback_ = std::make_unique<Playback>(*codec_.api(), pack_.directory);
        else if (std::ranges::any_of(pack_.manifest.assets, [](const Asset& asset) { return asset.kind == Kind::movie; }))
            throw std::runtime_error("HD movie decoder is unavailable");
    }

    void intro(unsigned slot, uint8_t fade) {
        if (playing_) leave_movie();
        if (slot != intro_slot_ || intro_language_ != language()) {
            hd_intro::clear_frame();
            intro_slot_ = slot;
            intro_language_ = language();
            intro_ = pack_.manifest.find(Kind::intro, slot, intro_language_);
            if (intro_) {
                const auto path = pack_.directory / intro_->filename();
                if (!matches(path, *intro_, true)) intro_ = nullptr;
                else intro_path_ = path;
            }
        }
        if (intro_) hd_intro::note_file(slot, fade, intro_path_, intro_->video.width, intro_->video.height);
    }

    void movie(unsigned id, uint32_t number) {
        leave_intro();
        if (!playback_) return;
        if (const auto* asset = pack_.manifest.find(Kind::movie, id, language())) {
            if (number < asset->first_frame || number - asset->first_frame >= asset->video.frames) leave_movie();
            else {
                playback_->request(*asset, number);
                playing_ = true;
            }
        } else leave_movie();
    }

    void clear() {
        leave_intro();
        leave_movie();
    }

    bool frame(PsxHdMovieFrame& frame) {
        if (!playing_) return false;
        presented_ = playback_->frame();
        if (!presented_) return false;
        frame = {{presented_->pixels.data(), presented_->width, presented_->height},
                 presented_->picture_y, presented_->picture_height};
        return true;
    }
private:
    void leave_intro() {
        if (intro_slot_ == ~0u) return;
        hd_intro::clear_frame();
        intro_slot_ = ~0u;
        intro_ = nullptr;
    }
    void leave_movie() {
        if (!playing_) return;
        playback_->clear();
        presented_.reset();
        playing_ = false;
    }

    PackLock lock_;
    Installed pack_;
    CodecLibrary codec_;
    std::unique_ptr<Playback> playback_;
    std::shared_ptr<const MovieFrame> presented_;
    bool playing_ = false;
    unsigned intro_slot_ = ~0u;
    std::string intro_language_;
    std::filesystem::path intro_path_;
    const Asset* intro_ = nullptr;
};

std::unique_ptr<Runtime> runtime;

} // namespace

void enable(bool value) {
    if (!value) {
        if (runtime) runtime->clear();
        runtime.reset();
        return;
    }
    if (runtime) return;
    try {
        const auto root = user_folder::in_user_folder("hd-movies");
        if (plain_directory(root)) runtime = std::make_unique<Runtime>(root, user_folder::program_folder());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "disruptor: HD movies: %s\n", error.what());
    }
}

bool enabled() { return runtime != nullptr; }

void intro(unsigned slot, uint8_t fade) {
    if (runtime) runtime->intro(slot, fade);
}

void movie(unsigned id, uint32_t number) {
    if (runtime) runtime->movie(id, number);
}

void clear() {
    if (runtime) runtime->clear();
}

} // namespace disruptor::movies

extern "C" int psx_game_hd_movie_frame(PsxHdMovieFrame* frame) {
    if (!frame) return 0;
    *frame = {};
    return disruptor::movies::runtime && disruptor::movies::runtime->frame(*frame);
}
