#pragma once

#include "game/movies/decoder_api.h"

#include <cstdint>
#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <span>
#include <vector>

namespace disruptor::movies {

inline constexpr size_t kManifestLimit = 256 * 1024;
inline constexpr uint64_t kPackLimit = uint64_t{8} << 30;

enum class Kind { intro, movie };

struct Asset {
    Kind kind;
    unsigned id;
    std::string language, sha256;
    uint64_t bytes;
    HdDecoderInfo video;
    uint32_t first_frame;
    std::string filename() const;
};

struct MoviePicture {
    const Asset* asset;
    uint32_t frame;
};

struct Manifest {
    std::string version, digest, document;
    std::vector<Asset> assets;
    uint64_t bytes = 0;
    const Asset* find(Kind kind, unsigned id, std::string_view language) const;
    const Asset* intro_picture(unsigned id, std::string_view language) const;
    std::optional<MoviePicture> movie_picture(unsigned id, std::string_view language, uint32_t native_frame) const;
};

struct Installed {
    std::filesystem::path directory;
    Manifest manifest;
    bool complete = false;
};

Manifest parse_manifest(std::string_view document);
bool version_less(std::string_view left, std::string_view right);
std::string hash_bytes(std::string_view data);
std::string read_small(const std::filesystem::path& path, size_t limit = kManifestLimit);
bool matches(const std::filesystem::path& path, const Asset& asset, bool verify_hash);
std::optional<Installed> installed(const std::filesystem::path& root);
bool has_staged_downloads(const std::filesystem::path& root);
bool plain_directory(const std::filesystem::path& path);
bool plain_file(const std::filesystem::path& path);
void require_directory(const std::filesystem::path& path);
uint64_t regular_size(const std::filesystem::path& path);
void write_atomic(const std::filesystem::path& file, std::string_view data);
bool publish(const std::filesystem::path& root, const std::filesystem::path& staged, const Manifest& manifest,
             const std::atomic_bool* stopped = nullptr);
bool activate_verified(const std::filesystem::path& root, const Manifest& manifest, const std::atomic_bool* stopped = nullptr);
void remove_packs(const std::filesystem::path& root, bool downloads_only);
void prune_old_packs(const std::filesystem::path& root) noexcept;

class SafeOutput {
public:
    // A new file is opened exclusively. Resuming requires the exact existing size and a single regular-file link.
    SafeOutput(const std::filesystem::path& path, std::optional<uint64_t> resume = {});
    ~SafeOutput();
    SafeOutput(const SafeOutput&) = delete;
    SafeOutput& operator=(const SafeOutput&) = delete;
    void write(std::span<const char> data);
    void finish();
private:
    void close();
    void* handle_ = nullptr;
    int descriptor_ = -1;
};

class PackLock {
public:
    PackLock(const std::filesystem::path& path, bool exclusive);
    ~PackLock();
    PackLock(const PackLock&) = delete;
    PackLock& operator=(const PackLock&) = delete;
    explicit operator bool() const { return locked_; }
private:
    void* handle_ = nullptr;
    int descriptor_ = -1;
    bool locked_ = false;
};

} // namespace disruptor::movies
