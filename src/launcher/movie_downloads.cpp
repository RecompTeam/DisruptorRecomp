#include "movie_downloads.h"

#include "movie_http.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifndef DISRUPTOR_HD_CATALOG_URL
#define DISRUPTOR_HD_CATALOG_URL ""
#endif

namespace disruptor::movies {
namespace fs = std::filesystem;
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kDownloadStall = std::chrono::seconds(3);

void check_slot(const fs::path& path) {
    std::error_code error;
    const auto type = fs::symlink_status(path, error).type();
    if (type != fs::file_type::not_found && !plain_file(path)) throw std::runtime_error("Invalid HD pack file location");
}

void discard(const fs::path& path) {
    check_slot(path);
    if (plain_file(path)) fs::remove(path);
}

std::optional<uint64_t> integer(std::string_view value) {
    uint64_t result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) return {};
    return result;
}

std::optional<uint64_t> range_bytes(const HttpHeaders& headers, uint64_t offset, uint64_t expected) {
    if (!headers.content_range.starts_with("bytes ")) return {};
    std::string_view range(headers.content_range);
    range.remove_prefix(6);
    const size_t dash = range.find('-'), slash = range.find('/');
    if (dash == range.npos || slash == range.npos || dash >= slash) return {};
    const auto start = integer(range.substr(0, dash));
    const auto end = integer(range.substr(dash + 1, slash - dash - 1));
    const auto total = integer(range.substr(slash + 1));
    if (!start || !end || !total || *start != offset || *total != expected || *end < *start || *end >= *total) return {};
    const uint64_t bytes = *end - *start + 1;
    return !headers.length || *headers.length == bytes ? std::optional<uint64_t>(bytes) : std::nullopt;
}

std::string etag_of(const fs::path& file) {
    try {
        const std::string value = read_small(file, 256);
        if (strong_etag(value)) return value;
    } catch (const std::exception&) {}
    return {};
}

std::optional<Manifest> cached_catalog(const fs::path& root, const std::string& catalog) {
    if (!plain_directory(root)) return {};
    try {
        const std::string data = read_small(root / "catalog.cache", kManifestLimit + 4096);
        const std::string prefix = catalog + "\n";
        if (!data.starts_with(prefix) || data.size() <= prefix.size() + 65 || data[prefix.size() + 64] != '\n') return {};
        Manifest result = parse_manifest(std::string_view(data).substr(prefix.size() + 65));
        if (result.digest == data.substr(prefix.size(), 64)) return result;
    } catch (const std::exception&) {}
    return {};
}

void require_forward(const Manifest& next, const Manifest& previous) {
    if (version_less(next.version, previous.version)) throw std::runtime_error("The catalog offers an older HD pack");
    if (next.version == previous.version && next.digest != previous.digest)
        throw std::runtime_error("The published HD pack changed without a new version");
}

void copy_asset(const fs::path& from, const fs::path& to, uint64_t expected, const std::atomic_bool& stopped) {
    std::ifstream source(from, std::ios::binary);
    if (!source) throw std::runtime_error("Cannot read installed HD file");
    SafeOutput output(to);
    std::array<char, 64 * 1024> buffer{};
    uint64_t copied = 0;
    while (!stopped && source) {
        source.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (source.gcount() > 0) {
            const auto count = static_cast<size_t>(source.gcount());
            if (count > expected - copied) throw std::runtime_error("Installed HD file changed during repair");
            output.write(std::span(buffer.data(), count));
            copied += count;
        }
    }
    if (!stopped && (!source.eof() || copied != expected)) throw std::runtime_error("Cannot read installed HD file");
    output.finish();
}

uint64_t staged_asset_bytes(const fs::path& directory, const Asset& asset) {
    auto file = directory / asset.filename();
    if (matches(file, asset, false)) return asset.bytes;
    file += ".part";
    return std::min(asset.bytes, regular_size(file));
}

uint64_t staged_bytes(const fs::path& directory, const Manifest& manifest) {
    if (!plain_directory(directory)) return 0;
    uint64_t bytes = 0;
    for (const auto& asset : manifest.assets) bytes += staged_asset_bytes(directory, asset);
    return bytes;
}

void fetch_asset(const std::string& url, const fs::path& destination, const Asset& asset,
                 const std::atomic_bool& stopped, const std::function<void(uint64_t, uint64_t)>& progress) {
    fs::path partial = destination, validator = destination;
    partial += ".part";
    validator += ".etag";
    check_slot(destination);
    check_slot(partial);
    check_slot(validator);
    unsigned corrupt = 0;
    std::string last_error = "Download interrupted";
    for (unsigned attempt = 0; attempt < 5 && !stopped; ++attempt) {
        uint64_t offset = regular_size(partial);
        if (offset == asset.bytes && matches(partial, asset, true)) {
            discard(destination);
            fs::rename(partial, destination);
            discard(validator);
            progress(asset.bytes, 0);
            return;
        }
        if (offset >= asset.bytes) {
            discard(partial);
            discard(validator);
            offset = 0;
            progress(0, 0);
            if (++corrupt > 1) throw std::runtime_error("HD file checksum did not match");
        }
        const std::string etag = etag_of(validator);
        uint64_t received = offset, remaining = 0;
        bool restart = false;
        std::unique_ptr<SafeOutput> output;
        const HttpResult result = http_get(url, offset, etag, stopped, [&](const HttpHeaders& response) {
            if (response.status == 416 && offset) { restart = true; return false; }
            if (response.status == 206) {
                if (response.encoded || !offset || (!etag.empty() && response.etag != etag)) { restart = true; return false; }
                const auto range = range_bytes(response, offset, asset.bytes);
                if (!range) { restart = true; return false; }
                remaining = *range;
            } else if (response.status == 200) {
                if (response.encoded) { restart = offset != 0; return false; }
                if (response.length && *response.length != asset.bytes) return false;
                received = 0;
                remaining = asset.bytes;
            } else return false;
            if (!received) discard(partial);
            output = std::make_unique<SafeOutput>(partial, received ? std::optional<uint64_t>(received) : std::nullopt);
            if (strong_etag(response.etag)) write_atomic(validator, response.etag);
            else discard(validator);
            progress(received, 0);
            return true;
        }, [&](std::span<const char> bytes) {
            if (stopped || bytes.size() > remaining) return false;
            output->write(bytes);
            received += bytes.size();
            remaining -= bytes.size();
            progress(received, bytes.size());
            return true;
        });
        if (output) output->finish();
        if (stopped) return;
        if (restart) {
            discard(partial);
            discard(validator);
            progress(0, 0);
        } else if (result.complete && !remaining && received == asset.bytes) {
            if (matches(partial, asset, true)) {
                discard(destination);
                fs::rename(partial, destination);
                discard(validator);
                progress(asset.bytes, 0);
                return;
            }
            discard(partial);
            discard(validator);
            progress(0, 0);
            if (++corrupt > 1) throw std::runtime_error("HD file checksum did not match");
        } else if (!result.error.empty()) last_error = result.error;
        else if (result.headers.status >= 400) last_error = "Server returned HTTP " + std::to_string(result.headers.status);
        else if (result.complete && remaining) last_error = "Server ended the file early";
        if (result.headers.status == 404 || result.headers.status == 403) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(200 * (attempt + 1)));
    }
    if (!stopped) throw std::runtime_error(last_error);
}

} // namespace

std::string configured_movie_catalog() {
#ifdef DISRUPTOR_HD_PACK_DEV_CATALOG
#ifdef _WIN32
    char override_url[2049]{};
    const DWORD length = GetEnvironmentVariableA("PSX_DISRUPTOR_HD_PACK_CATALOG", override_url, sizeof(override_url));
    if (length && length < sizeof(override_url) && trusted_catalog(override_url)) return override_url;
#else
    if (const char* override_url = std::getenv("PSX_DISRUPTOR_HD_PACK_CATALOG"); override_url && trusted_catalog(override_url))
        return override_url;
#endif
#endif
    const std::string url = DISRUPTOR_HD_CATALOG_URL;
    if (url.empty()) return kProjectMovieCatalog;
    return !local_catalog(url) && trusted_catalog(url) ? url : std::string();
}

bool MoviePackStatus::busy() const {
    return phase == DownloadPhase::checking || phase == DownloadPhase::downloading ||
           phase == DownloadPhase::verifying || phase == DownloadPhase::removing;
}

bool MoviePackStatus::blocks_play() const {
    return phase == DownloadPhase::downloading || phase == DownloadPhase::verifying || phase == DownloadPhase::removing;
}

MovieDownloads::MovieDownloads(fs::path user, std::string catalog)
    : root_(std::move(user) / "hd-movies"), catalog_(std::move(catalog)) {
    status_.configured = trusted_catalog(catalog_);
    if (status_.configured) remote_ = cached_catalog(root_, catalog_);
    try { refresh(); }
    catch (const std::exception& error) { status_.phase = DownloadPhase::failed; status_.error = error.what(); }
}

MovieDownloads::~MovieDownloads() {
    stopped_ = true;
    if (worker_.joinable()) worker_.join();
}

MoviePackStatus MovieDownloads::status() const {
    std::scoped_lock lock(mutex_);
    auto result = status_;
    if (result.phase == DownloadPhase::downloading && Clock::now() - last_download_data_ >= kDownloadStall) {
        result.bytes_per_second = 0;
        result.waiting_for_data = true;
    }
    return result;
}

void MovieDownloads::refresh() {
    const auto active = installed(root_);
    const bool pending = has_staged_downloads(root_);
    std::scoped_lock lock(mutex_);
    if (damaged_generation_ && (!active || *damaged_generation_ != active->directory)) damaged_generation_.reset();
    if (active && remote_ && (version_less(remote_->version, active->manifest.version) ||
        (remote_->version == active->manifest.version && remote_->digest != active->manifest.digest))) remote_.reset();
    status_.installed = active.has_value();
    status_.complete = active && active->complete && !damaged_generation_;
    status_.installed_version = active ? active->manifest.version : std::string();
    status_.offered = remote_.has_value();
    status_.available_version = remote_ ? remote_->version : std::string();
    status_.update = active && remote_ && active->manifest.digest != remote_->digest;
    status_.has_partial = pending;
    status_.total = remote_ ? remote_->bytes : active ? active->manifest.bytes : 0;
    status_.received = remote_ && (!active || status_.update || !status_.complete)
        ? staged_bytes(root_ / "downloads" / remote_->digest, *remote_) : status_.complete ? status_.total : 0;
    status_.bytes_per_second = 0;
}

void MovieDownloads::begin(DownloadPhase phase, std::function<bool()> operation) {
    if (status().busy()) return;
    if (worker_.joinable()) worker_.join();
    stopped_ = false;
    {
        std::scoped_lock lock(mutex_);
        status_.phase = phase;
        status_.error.clear();
        status_.bytes_per_second = 0;
        last_download_data_ = Clock::now();
    }
    try { worker_ = std::thread([this, phase, operation = std::move(operation)] {
        std::string error;
        bool completed = false;
        try { completed = operation(); }
        catch (const std::exception& failed) { error = failed.what(); }
        try { refresh(); }
        catch (const std::exception& failed) { if (error.empty()) error = failed.what(); }
        error.resize(std::min({error.size(), error.find('\n'), size_t{240}}));
        std::scoped_lock lock(mutex_);
        status_.error = std::move(error);
        status_.phase = completed ? DownloadPhase::idle : stopped_ ? DownloadPhase::paused : DownloadPhase::failed;
        if (phase == DownloadPhase::checking && !completed && stopped_) visited_ = false;
    }); } catch (const std::exception& error) {
        std::scoped_lock lock(mutex_);
        status_.phase = DownloadPhase::failed;
        status_.error = error.what();
    }
}

void MovieDownloads::check() {
    if (!status().configured) return;
    begin(DownloadPhase::checking, [this] { verify_installed(); return check_catalog(); });
}

void MovieDownloads::verify_installed() {
    const auto active = installed(root_);
    if (!active || !active->complete || stopped_) return;
    PackLock reader(root_ / ".playback.lock", false);
    if (!reader) return;
    bool valid = true;
    for (const auto& asset : active->manifest.assets) {
        if (stopped_) return;
        if (!matches(active->directory / asset.filename(), asset, true)) { valid = false; break; }
    }
    if (stopped_) return;
    std::scoped_lock lock(mutex_);
    if (valid) damaged_generation_.reset();
    else damaged_generation_ = active->directory;
}

void MovieDownloads::visit() {
    if (visited_ || status().busy()) return;
    visited_ = true;
    check();
}

bool MovieDownloads::check_catalog() {
    std::string document;
    const auto result = http_get(catalog_, 0, {}, stopped_, [](const HttpHeaders& headers) {
        return headers.status == 200 && !headers.encoded && (!headers.length || *headers.length <= kManifestLimit);
    }, [&](std::span<const char> bytes) {
        if (bytes.size() > kManifestLimit - document.size()) return false;
        document.append(bytes.data(), bytes.size());
        return true;
    });
    if (stopped_) return false;
    if (!result.complete) throw std::runtime_error(result.headers.status == 404 ? "HD movies have not been published yet" :
        result.error.empty() ? "Cannot read the HD movie catalog" : result.error);
    Manifest next = parse_manifest(document);
    require_directory(root_);
    PackLock writer(root_ / ".download.lock", true);
    if (!writer) throw std::runtime_error("Another launcher is using the HD pack");
    const auto active = installed(root_);
    if (active) require_forward(next, active->manifest);
    if (const auto previous = cached_catalog(root_, catalog_)) require_forward(next, *previous);
    {
        std::scoped_lock lock(mutex_);
        if (remote_) require_forward(next, *remote_);
    }
    if (stopped_) return false;
    write_atomic(root_ / "catalog.cache", catalog_ + "\n" + next.digest + "\n" + document);
    std::scoped_lock lock(mutex_);
    remote_ = std::move(next);
    return true;
}

void MovieDownloads::download() {
    std::optional<Manifest> manifest;
    {
        std::scoped_lock lock(mutex_);
        manifest = remote_;
    }
    if (manifest) begin(DownloadPhase::downloading, [this, manifest = std::move(*manifest)] { return install(manifest); });
}

void MovieDownloads::pause() { stopped_ = true; }

void MovieDownloads::remove(bool downloads_only) {
    begin(DownloadPhase::removing, [this, downloads_only] { remove_packs(root_, downloads_only); return true; });
}

void MovieDownloads::progress(uint64_t received, uint64_t total, double rate, Clock::time_point last_data) {
    std::scoped_lock lock(mutex_);
    status_.received = received;
    status_.total = total;
    status_.bytes_per_second = rate;
    last_download_data_ = last_data;
}

bool MovieDownloads::install(const Manifest& manifest) {
    require_directory(root_);
    PackLock writer(root_ / ".download.lock", true);
    if (!writer) throw std::runtime_error("Another launcher is downloading HD movies");
    if (const auto accepted = cached_catalog(root_, catalog_)) require_forward(manifest, *accepted);
    const auto active = installed(root_);
    if (active && (version_less(manifest.version, active->manifest.version) ||
        (active->manifest.version == manifest.version && active->manifest.digest != manifest.digest)))
        throw std::runtime_error("The cached catalog does not match the installed HD pack version");
    if (activate_verified(root_, manifest, &stopped_)) {
        {
            std::scoped_lock lock(mutex_);
            damaged_generation_.reset();
        }
        prune_old_packs(root_);
        return true;
    }
    if (stopped_) return false;
    require_directory(root_ / "downloads");
    const fs::path staged = root_ / "downloads" / manifest.digest;
    require_directory(staged);
    write_atomic(staged / "manifest.toml", manifest.document);
    std::vector<uint64_t> counted;
    uint64_t received = 0;
    for (const auto& asset : manifest.assets) {
        counted.push_back(staged_asset_bytes(staged, asset));
        received += counted.back();
    }
    if (fs::space(root_).available < manifest.bytes - received) throw std::runtime_error("Not enough disk space for HD movies");
    auto sample_at = Clock::now(), last_publish = sample_at, last_data = sample_at;
    uint64_t sampled_bytes = 0;
    double rate = 0;
    progress(received, manifest.bytes, rate, last_data);
    for (size_t index = 0; index < manifest.assets.size(); ++index) {
        const auto& asset = manifest.assets[index];
        if (stopped_) return false;
        auto report = [&](uint64_t current, uint64_t transferred, bool force = false) {
            const auto now = Clock::now();
            const uint64_t previous = counted[index];
            current = std::min(current, asset.bytes);
            received = received - previous + current;
            counted[index] = current;
            bool resumed = false;
            if (transferred) {
                if (now - last_data >= kDownloadStall) {
                    resumed = true;
                    sample_at = now;
                    sampled_bytes = 0;
                    rate = 0;
                }
                last_data = now;
                sampled_bytes += transferred;
                const double elapsed = std::chrono::duration<double>(now - sample_at).count();
                if (elapsed >= 0.2) {
                    const double measured = sampled_bytes / elapsed;
                    rate = rate > 0 ? rate * 0.7 + measured * 0.3 : measured;
                    sampled_bytes = 0;
                    sample_at = now;
                }
            }
            if (force || resumed || current == asset.bytes || current < previous || now - last_publish >= std::chrono::milliseconds(200)) {
                progress(received, manifest.bytes, rate, last_data);
                last_publish = now;
            }
        };
        const fs::path file = staged / asset.filename();
        check_slot(file);
        if (!matches(file, asset, true)) {
            discard(file);
            if (active) {
                const auto* old = active->manifest.find(asset.kind, asset.id, asset.language);
                if (old && old->sha256 == asset.sha256 && matches(active->directory / old->filename(), asset, true))
                    copy_asset(active->directory / old->filename(), file, asset.bytes, stopped_);
            }
        }
        if (stopped_) return false;
        report(staged_asset_bytes(staged, asset), 0, true);
        if (!matches(file, asset, false)) {
            fetch_asset(asset_url(catalog_, manifest.version, asset.filename()), file, asset, stopped_,
                [&](uint64_t current, uint64_t transferred) { report(current, transferred); });
            if (stopped_) return false;
        }
        auto partial = file, validator = file;
        partial += ".part";
        validator += ".etag";
        discard(partial);
        discard(validator);
        report(asset.bytes, 0, true);
    }
    if (stopped_) return false;
    {
        std::scoped_lock lock(mutex_);
        status_.phase = DownloadPhase::verifying;
    }
    if (!publish(root_, staged, manifest, &stopped_)) return false;
    {
        std::scoped_lock lock(mutex_);
        damaged_generation_.reset();
    }
    prune_old_packs(root_);
    return true;
}

} // namespace disruptor::movies
