#pragma once

#include "game/movies/pack.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

namespace disruptor::movies {

enum class DownloadPhase { idle, checking, downloading, verifying, paused, failed, removing };

struct MoviePackStatus {
    DownloadPhase phase = DownloadPhase::idle;
    std::string installed_version, available_version, error;
    bool installed = false, complete = false, offered = false, configured = false, update = false, has_partial = false;
    uint64_t received = 0, total = 0;
    double bytes_per_second = 0;
    bool waiting_for_data = false;
    bool busy() const;
    bool blocks_play() const;
};

class MovieDownloads {
public:
    MovieDownloads(std::filesystem::path user, std::string catalog);
    ~MovieDownloads();
    MovieDownloads(const MovieDownloads&) = delete;
    MovieDownloads& operator=(const MovieDownloads&) = delete;
    MoviePackStatus status() const;
    void check();
    void download();
    void pause();
    void remove(bool downloads_only);
    void visit();
private:
    void begin(DownloadPhase phase, std::function<bool()> operation);
    void refresh();
    void verify_installed();
    bool check_catalog();
    bool install(const Manifest& manifest);
    void progress(uint64_t received, uint64_t total, double rate, std::chrono::steady_clock::time_point last_data);
    std::filesystem::path root_;
    std::string catalog_;
    mutable std::mutex mutex_;
    MoviePackStatus status_;
    std::chrono::steady_clock::time_point last_download_data_{};
    std::optional<Manifest> remote_;
    std::optional<std::filesystem::path> damaged_generation_;
    std::thread worker_;
    std::atomic_bool stopped_{false};
    std::atomic_bool visited_{false};
};

std::string configured_movie_catalog();

} // namespace disruptor::movies
