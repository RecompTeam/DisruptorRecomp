#include "game/movies/pack.h"

#include "psx_sha256.h"
#include "psx_sha256_file.h"

#define TOML11_USE_UNRELEASED_TOML_FEATURES
#include "toml.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <chrono>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace disruptor::movies {
namespace fs = std::filesystem;
namespace {

struct SharedMovieTimeline {
    unsigned id;
    uint32_t ntsc_frames, pal_frames;
    int pal_offset = 0;
    uint32_t pal_numerator = 1200, pal_denominator = 1001;
};

// The Japanese streams match the US streams exactly; PAL frame comparisons account for the 29.97-to-25 conversion.
constexpr SharedMovieTimeline kSharedMovieTimelines[] = {
    {0, 361, 361, 0, 1, 1},
    {3, 3681, 3070},
    {4, 1761, 1471, -1},
    {5, 2274, 1897, -1},
    {6, 2398, 2003, -1},
    {7, 4304, 3587, -1},
    {8, 2834, 2365},
    {9, 3569, 2976, -1},
    {10, 1501, 1249, -1},
    {11, 2260, 1881},
    {12, 3415, 2852, -1},
    {13, 4409, 3679},
    {14, 761, 635, -2, 6, 5},
    {15, 765, 643, -1, 6, 5},
    {16, 957, 796},
};

bool pal_language(std::string_view language) { return language == "French" || language == "German"; }
bool shares_us_pictures(std::string_view language) { return pal_language(language) || language == "Japanese"; }

bool hexadecimal(std::string_view value) {
    return value.size() == 64 && std::ranges::all_of(value, [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
    });
}

bool decimal(std::string_view value) {
    return !value.empty() && std::ranges::all_of(value, [](char ch) { return ch >= '0' && ch <= '9'; });
}

std::optional<std::array<uint32_t, 3>> version_parts(std::string_view value) {
    if (value.empty() || value.size() > 32) return {};
    std::array<uint32_t, 3> parts{};
    for (unsigned part = 0; part < 3; ++part) {
        const size_t dot = value.find('.');
        const auto field = value.substr(0, dot);
        if (!decimal(field) || (dot == value.npos) != (part == 2) || (field.size() > 1 && field.front() == '0')) return {};
        const auto parsed = std::from_chars(field.data(), field.data() + field.size(), parts[part]);
        if (parsed.ec != std::errc{} || parsed.ptr != field.data() + field.size()) return {};
        if (part == 2) return parts;
        value.remove_prefix(dot + 1);
    }
    return {};
}

bool generation_name(std::string_view name) {
    return name.size() > 65 && name.size() <= 85 && name[64] == '-' && hexadecimal(name.substr(0, 64)) &&
           decimal(name.substr(65));
}

std::string hex(const uint8_t (&digest)[32]) {
    std::string result;
    result.reserve(64);
    for (uint8_t byte : digest) {
        result += "0123456789abcdef"[byte >> 4];
        result += "0123456789abcdef"[byte & 15];
    }
    return result;
}

bool plain(const fs::path& path, fs::file_type type) {
    std::error_code error;
    if (fs::symlink_status(path, error).type() != type || error) return false;
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
#endif
    if (type == fs::file_type::regular && (fs::hard_link_count(path, error) != 1 || error)) return false;
    return true;
}

bool cancelled(const std::atomic_bool* stopped) { return stopped && stopped->load(); }

#ifndef _WIN32
int open_parent(const fs::path& path) {
    int directory = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    for (const auto& component : fs::absolute(path).lexically_normal().parent_path().relative_path()) {
        if (directory < 0) break;
        const int next = openat(directory, component.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(directory);
        directory = next;
    }
    return directory;
}
#else
std::wstring expected_path(const fs::path& path) {
    const auto absolute = fs::absolute(path).lexically_normal();
    std::wstring parent = absolute.parent_path().wstring();
    const DWORD length = GetLongPathNameW(parent.c_str(), nullptr, 0);
    if (length && length <= 32768) {
        std::wstring long_name(length, L'\0');
        const DWORD found = GetLongPathNameW(parent.c_str(), long_name.data(), length);
        if (found && found < length) { long_name.resize(found); parent = std::move(long_name); }
    }
    std::wstring value = (fs::path(parent) / absolute.filename()).wstring();
    if (value.starts_with(L"\\\\?\\")) return value;
    if (value.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + value.substr(2);
    return L"\\\\?\\" + value;
}

bool same_opened_path(HANDLE handle, const std::wstring& expected) {
    const DWORD length = GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!length || length > 32768) return false;
    std::wstring actual(length, L'\0');
    const DWORD found = GetFinalPathNameByHandleW(handle, actual.data(), length, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (!found || found >= length) return false;
    actual.resize(found);
    return CompareStringOrdinal(actual.c_str(), -1, expected.c_str(), -1, TRUE) == CSTR_EQUAL;
}
#endif

uint32_t bounded(const toml::value& value, const char* key, uint32_t low, uint32_t high) {
    const int64_t number = toml::find<int64_t>(value, key);
    if (number < low || number > high) throw std::runtime_error(std::string("Invalid media field: ") + key);
    return static_cast<uint32_t>(number);
}

std::string active_name(const fs::path& root) {
    try {
        const std::string name = read_small(root / "active", 85);
        return generation_name(name) ? name : std::string{};
    } catch (const std::exception&) { return {}; }
}

void discard_generations(const fs::path& directory, bool staged, std::string_view keep = {}) {
    if (!plain_directory(directory)) return;
    for (const auto& entry : fs::directory_iterator(directory)) {
        const std::string name = entry.path().filename().string();
        if (name == keep || !(staged ? hexadecimal(name) : generation_name(name)) || !plain_directory(entry.path())) continue;
        // A pack owns only its immediate files, and a nested directory is never created by the installer.
        for (const auto& file : fs::directory_iterator(entry.path())) {
            if (plain(file.path(), fs::file_type::regular)) fs::remove(file.path());
        }
        std::error_code ignored;
        fs::remove(entry.path(), ignored);
    }
}

} // namespace

std::string Asset::filename() const {
    return (kind == Kind::intro ? "intro-" : "movie-") + language + "-" + std::to_string(id) +
           (kind == Kind::intro ? ".png" : ".mp4");
}

const Asset* Manifest::find(Kind kind, unsigned id, std::string_view language) const {
    const Asset* shared = nullptr;
    for (const Asset& asset : assets) {
        if (asset.kind != kind || asset.id != id) continue;
        if (asset.language == language) return &asset;
        if (asset.language == "all") shared = &asset;
    }
    return shared;
}

const Asset* Manifest::intro_picture(unsigned id, std::string_view language) const {
    if (const auto* asset = find(Kind::intro, id, language)) return asset;
    // The language overlay keeps the US disc's three intro pictures.
    return shares_us_pictures(language) ? find(Kind::intro, id, "English") : nullptr;
}

std::optional<MoviePicture> Manifest::movie_picture(unsigned id, std::string_view language, uint32_t native_frame) const {
    if (const auto* asset = find(Kind::movie, id, language)) {
        if (native_frame < asset->first_frame || native_frame - asset->first_frame >= asset->video.frames) return {};
        return MoviePicture{asset, native_frame};
    }
    if (!shares_us_pictures(language)) return {};
    const auto timeline = std::ranges::find(kSharedMovieTimelines, id, &SharedMovieTimeline::id);
    if (timeline == std::end(kSharedMovieTimelines)) return {};
    const auto* asset = find(Kind::movie, id, "English");
    if (!asset || asset->video.fps != 30 || asset->first_frame != 1 || asset->video.frames != timeline->ntsc_frames) return {};
    const bool pal = pal_language(language);
    if (native_frame == 0 || native_frame > (pal ? timeline->pal_frames : timeline->ntsc_frames)) return {};
    if (!pal) return MoviePicture{asset, native_frame};
    const int64_t index = (int64_t(native_frame - 1) * timeline->pal_numerator + timeline->pal_denominator / 2) /
        timeline->pal_denominator + timeline->pal_offset;
    return MoviePicture{asset, 1 + static_cast<uint32_t>(std::clamp<int64_t>(index, 0, timeline->ntsc_frames - 1))};
}

std::string hash_bytes(std::string_view data) {
    uint8_t digest[32];
    psx_sha256_compute(reinterpret_cast<const uint8_t*>(data.data()), data.size(), digest);
    return hex(digest);
}

bool version_less(std::string_view left, std::string_view right) {
    return version_parts(left).value() < version_parts(right).value();
}

Manifest parse_manifest(std::string_view document) {
    if (document.empty() || document.size() > kManifestLimit) throw std::runtime_error("Invalid HD pack manifest size");
    std::istringstream input{std::string(document)};
    const toml::value data = toml::parse(input, "HD pack manifest");
    if (toml::find<int>(data, "schema") != 1) throw std::runtime_error("This HD pack needs a newer game version");
    Manifest manifest;
    manifest.version = toml::find<std::string>(data, "version");
    if (!version_parts(manifest.version)) throw std::runtime_error("Invalid HD pack version");
    const auto& entries = toml::find(data, "asset").as_array();
    if (entries.empty() || entries.size() > 100) throw std::runtime_error("Invalid HD pack asset count");
    std::set<std::tuple<Kind, unsigned, std::string>> unique;
    for (const auto& entry : entries) {
        Asset asset{};
        const std::string kind = toml::find<std::string>(entry, "kind");
        if (kind == "intro") asset.kind = Kind::intro;
        else if (kind == "movie") asset.kind = Kind::movie;
        else throw std::runtime_error("Unknown HD asset type");
        asset.id = bounded(entry, "id", 0, asset.kind == Kind::intro ? 2 : 19);
        asset.language = toml::find<std::string>(entry, "language");
        if (asset.language != "English" && asset.language != "French" && asset.language != "German" &&
            asset.language != "Japanese" && !(asset.kind == Kind::intro && asset.language == "all"))
            throw std::runtime_error("Unknown HD asset language");
        if (!unique.emplace(asset.kind, asset.id, asset.language).second) throw std::runtime_error("Duplicate HD asset");
        asset.sha256 = toml::find<std::string>(entry, "sha256");
        if (!hexadecimal(asset.sha256)) throw std::runtime_error("Invalid HD asset digest");
        asset.bytes = bounded(entry, "bytes", 1, 1024u * 1024u * 1024u);
        asset.video.width = bounded(entry, "width", 320, asset.kind == Kind::intro ? 2880 : 1920);
        asset.video.height = bounded(entry, "height", asset.kind == Kind::intro ? 240 : 180,
                                     asset.kind == Kind::intro ? 2160 : 1440);
        if (asset.kind == Kind::intro) {
            if (asset.video.width * 3 != asset.video.height * 4 || asset.bytes > 64u * 1024u * 1024u)
                throw std::runtime_error("Invalid HD intro dimensions or size");
        } else {
            if (asset.video.width % 4 || asset.video.height % 2 || asset.video.width * 3 < asset.video.height * 4)
                throw std::runtime_error("Invalid HD movie aspect ratio");
            asset.video.fps = bounded(entry, "fps", 25, 30);
            if (asset.video.fps != 25 && asset.video.fps != 30) throw std::runtime_error("Invalid HD movie frame rate");
            asset.video.frames = bounded(entry, "frames", 1, 54000);
            asset.first_frame = bounded(entry, "first_frame", 0, 1000);
            const std::string codec = toml::find<std::string>(entry, "codec");
            if (codec == "av1") asset.video.codec = HD_CODEC_AV1;
            else if (codec == "h264") asset.video.codec = HD_CODEC_H264;
            else throw std::runtime_error("Unsupported HD movie codec");
        }
        manifest.bytes += asset.bytes;
        if (manifest.bytes > kPackLimit) throw std::runtime_error("HD pack is too large");
        manifest.assets.push_back(std::move(asset));
    }
    manifest.digest = hash_bytes(document);
    manifest.document = document;
    return manifest;
}

bool plain_directory(const fs::path& path) { return plain(path, fs::file_type::directory); }
bool plain_file(const fs::path& path) { return plain(path, fs::file_type::regular); }

void require_directory(const fs::path& path) {
    if (plain_directory(path)) return;
    if (!fs::create_directory(path) || !plain_directory(path)) throw std::runtime_error("Cannot create HD pack folder");
}

uint64_t regular_size(const fs::path& path) {
    if (!plain(path, fs::file_type::regular)) return 0;
    std::error_code error;
    const uint64_t bytes = fs::file_size(path, error);
    return error ? 0 : bytes;
}

std::string read_small(const fs::path& path, size_t limit) {
    const auto size = regular_size(path);
    if (!size || size > limit) throw std::runtime_error("Cannot read HD pack metadata");
    std::string result(static_cast<size_t>(size), '\0');
    std::ifstream input(path, std::ios::binary);
    if (!input.read(result.data(), static_cast<std::streamsize>(size))) throw std::runtime_error("Cannot read HD pack metadata");
    return result;
}

bool matches(const fs::path& path, const Asset& asset, bool verify_hash) {
    if (regular_size(path) != asset.bytes) return false;
    if (!verify_hash) return true;
    uint8_t digest[32];
    return psx_sha256_file(path, digest) == PsxFileHashResult::Ok && hex(digest) == asset.sha256;
}

std::optional<Installed> installed(const fs::path& root) {
    if (!plain_directory(root) || !plain_directory(root / "packs")) return {};
    const std::string name = active_name(root);
    if (name.empty()) return {};
    const fs::path directory = root / "packs" / name;
    if (!plain_directory(directory)) return {};
    try {
        Manifest manifest = parse_manifest(read_small(directory / "manifest.toml"));
        if (manifest.digest != name.substr(0, 64)) return {};
        const bool complete = std::ranges::all_of(manifest.assets, [&](const Asset& asset) {
            return matches(directory / asset.filename(), asset, false);
        });
        return Installed{directory, std::move(manifest), complete};
    } catch (const std::exception&) { return {}; }
}

bool has_staged_downloads(const fs::path& root) {
    const auto directory = root / "downloads";
    if (!plain_directory(root) || !plain_directory(directory)) return false;
    std::error_code error;
    for (fs::directory_iterator entry(directory, error), end; !error && entry != end; entry.increment(error))
        if (hexadecimal(entry->path().filename().string()) && plain_directory(entry->path())) return true;
    return false;
}

void write_atomic(const fs::path& file, std::string_view data) {
    std::error_code status_error;
    if (fs::symlink_status(file, status_error).type() != fs::file_type::not_found && !plain_file(file))
        throw std::runtime_error("Unsafe HD pack metadata location");
    auto temporary = file;
    temporary += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
    bool created = false;
    try {
        {
            SafeOutput output(temporary);
            created = true;
            output.write(std::span(data.data(), data.size()));
            output.finish();
        }
#ifdef _WIN32
        if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot save HD pack metadata");
#else
        const int parent = open_parent(file);
        if (parent < 0) throw std::runtime_error("Cannot open HD pack metadata folder");
        const int renamed = renameat(parent, temporary.filename().c_str(), parent, file.filename().c_str());
        if (!renamed) (void)fsync(parent);
        close(parent);
        if (renamed) throw std::runtime_error("Cannot save HD pack metadata");
#endif
    } catch (...) {
        if (created) {
            std::error_code ignored;
            fs::remove(temporary, ignored);
        }
        throw;
    }
}

bool publish(const fs::path& root, const fs::path& staged, const Manifest& manifest, const std::atomic_bool* stopped) {
    if (!plain_directory(root) || !plain_directory(root / "downloads") || staged != root / "downloads" / manifest.digest ||
        !plain_directory(staged)) throw std::runtime_error("Invalid HD pack staging folder");
    for (const Asset& asset : manifest.assets) {
        if (cancelled(stopped)) return false;
        if (!matches(staged / asset.filename(), asset, true)) throw std::runtime_error("HD pack verification failed");
    }
    if (cancelled(stopped)) return false;
    write_atomic(staged / "manifest.toml", manifest.document);
    require_directory(root / "packs");
    const std::string name = manifest.digest + "-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto destination = root / "packs" / name;
#ifdef _WIN32
    if (!MoveFileExW(staged.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH))
        throw std::runtime_error("Cannot publish the verified HD pack folder");
#else
    fs::rename(staged, destination);
    for (const auto& file : {staged, destination}) {
        const int parent = open_parent(file);
        if (parent >= 0) { (void)fsync(parent); close(parent); }
    }
#endif
    if (cancelled(stopped)) {
        std::error_code ignored;
        fs::rename(destination, staged, ignored);
        return false;
    }
    try { write_atomic(root / "active", name); }
    catch (const std::exception&) {
        std::error_code ignored;
        fs::rename(destination, staged, ignored);
        throw;
    }
    return true;
}

bool activate_verified(const fs::path& root, const Manifest& manifest, const std::atomic_bool* stopped) {
    if (!plain_directory(root / "packs")) return false;
    for (const auto& entry : fs::directory_iterator(root / "packs")) {
        if (cancelled(stopped)) return false;
        const auto name = entry.path().filename().string();
        if (!generation_name(name) || !name.starts_with(manifest.digest) || !plain_directory(entry.path())) continue;
        if (std::ranges::all_of(manifest.assets, [&](const Asset& asset) {
            return !cancelled(stopped) && matches(entry.path() / asset.filename(), asset, true);
        })) {
            if (cancelled(stopped)) return false;
            write_atomic(entry.path() / "manifest.toml", manifest.document);
            if (cancelled(stopped)) return false;
            write_atomic(root / "active", name);
            return true;
        }
    }
    return false;
}

void remove_packs(const fs::path& root, bool downloads_only) {
    if (!plain_directory(root)) return;
    PackLock writer(root / ".download.lock", true);
    if (!writer) throw std::runtime_error("Another launcher is using the HD pack");
    if (!downloads_only) {
        PackLock readers(root / ".playback.lock", true);
        if (!readers) throw std::runtime_error("Close the game before removing HD movies");
        if (regular_size(root / "active")) fs::remove(root / "active");
        discard_generations(root / "packs", false);
    }
    discard_generations(root / "downloads", true);
}

void prune_old_packs(const fs::path& root) noexcept {
    try {
        PackLock readers(root / ".playback.lock", true);
        if (!readers) return;
        const std::string keep = active_name(root);
        if (!keep.empty()) discard_generations(root / "packs", false, keep);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "disruptor: old HD pack cleanup: %s\n", error.what());
    }
}

SafeOutput::SafeOutput(const fs::path& path, std::optional<uint64_t> resume) {
#ifdef _WIN32
    const auto expected = expected_path(path);
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE | (resume ? 0 : DELETE), 0, nullptr,
        resume ? OPEN_EXISTING : CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open HD download file");
    handle_ = file;
    BY_HANDLE_FILE_INFORMATION info{};
    LARGE_INTEGER size{}, position{};
    position.QuadPart = static_cast<LONGLONG>(resume.value_or(0));
    const bool valid = GetFileInformationByHandle(file, &info) && info.nNumberOfLinks == 1 &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
        same_opened_path(file, expected) && GetFileSizeEx(file, &size) && size.QuadPart == position.QuadPart &&
        SetFilePointerEx(file, position, nullptr, FILE_BEGIN);
    if (!valid) {
        if (!resume) {
            FILE_DISPOSITION_INFO remove{TRUE};
            (void)SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof(remove));
        }
        close();
        throw std::runtime_error("Unsafe or changed HD download file");
    }
#else
    const int parent = open_parent(path);
    if (parent < 0) throw std::runtime_error("Cannot open HD download folder");
    descriptor_ = openat(parent, path.filename().c_str(), O_WRONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK |
        (resume ? 0 : O_CREAT | O_EXCL), 0600);
    ::close(parent);
    if (descriptor_ < 0) throw std::runtime_error("Cannot open HD download file");
    struct stat status{};
    const auto position = static_cast<off_t>(resume.value_or(0));
    if (fstat(descriptor_, &status) || !S_ISREG(status.st_mode) || status.st_nlink != 1 ||
        status.st_size != position || lseek(descriptor_, position, SEEK_SET) != position) {
        close();
        throw std::runtime_error("Unsafe or changed HD download file");
    }
#endif
}

SafeOutput::~SafeOutput() { close(); }

void SafeOutput::close() {
#ifdef _WIN32
    if (handle_) CloseHandle(static_cast<HANDLE>(handle_));
    handle_ = nullptr;
#else
    if (descriptor_ >= 0) ::close(descriptor_);
    descriptor_ = -1;
#endif
}

void SafeOutput::write(std::span<const char> data) {
    while (!data.empty()) {
#ifdef _WIN32
        DWORD done = 0;
        if (!WriteFile(static_cast<HANDLE>(handle_), data.data(), static_cast<DWORD>(data.size()), &done, nullptr) || !done)
            throw std::runtime_error("Cannot write HD file. Check disk space");
#else
        const auto done = ::write(descriptor_, data.data(), data.size());
        if (done < 0 && errno == EINTR) continue;
        if (done <= 0) throw std::runtime_error("Cannot write HD file. Check disk space");
#endif
        data = data.subspan(static_cast<size_t>(done));
    }
}

void SafeOutput::finish() {
#ifdef _WIN32
    if (!FlushFileBuffers(static_cast<HANDLE>(handle_))) throw std::runtime_error("Cannot flush HD download file");
#else
    if (fsync(descriptor_)) throw std::runtime_error("Cannot flush HD download file");
#endif
    close();
}

PackLock::PackLock(const fs::path& path, bool exclusive) {
#ifdef _WIN32
    const auto expected = expected_path(path);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    handle_ = file;
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(file, &info) || info.nNumberOfLinks != 1 || !same_opened_path(file, expected) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))) return;
    OVERLAPPED offset{};
    locked_ = LockFileEx(file, LOCKFILE_FAIL_IMMEDIATELY | (exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0), 0, 1, 0, &offset) != 0;
#else
    const int parent = open_parent(path);
    if (parent < 0) return;
    descriptor_ = openat(parent, path.filename().c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    close(parent);
    struct stat status{};
    locked_ = descriptor_ >= 0 && !fstat(descriptor_, &status) && S_ISREG(status.st_mode) && status.st_nlink == 1 &&
        flock(descriptor_, (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB) == 0;
#endif
}

PackLock::~PackLock() {
#ifdef _WIN32
    if (handle_) CloseHandle(static_cast<HANDLE>(handle_));
#else
    if (descriptor_ >= 0) close(descriptor_);
#endif
}

} // namespace disruptor::movies
