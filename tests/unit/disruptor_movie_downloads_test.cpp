#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "launcher/movie_downloads.h"
#include "launcher/movie_http.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace disruptor::movies;
using namespace std::chrono_literals;

#ifdef _WIN32
using Socket = SOCKET;
constexpr Socket kInvalid = INVALID_SOCKET;
void close_socket(Socket socket) { closesocket(socket); }
#else
using Socket = int;
constexpr Socket kInvalid = -1;
void close_socket(Socket socket) { close(socket); }
#endif

int failures = 0;
void expect(bool condition, const char* message) {
    if (!condition) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}

bool send_bytes(Socket socket, std::string_view data) {
    while (!data.empty()) {
#ifdef _WIN32
        const int sent = send(socket, data.data(), static_cast<int>(data.size()), 0);
#else
        const auto sent = send(socket, data.data(), data.size(), MSG_NOSIGNAL);
#endif
        if (sent <= 0) return false;
        data.remove_prefix(static_cast<size_t>(sent));
    }
    return true;
}

enum class Rule { normal, slow, stall_headers, trickle, two_files_gap, stall_catalog, catalog_missing, late_header, drop_then_full, drop_then_416, drop_then_wrong_range, drop_then_encoded_range, corrupt };

class Server {
public:
    Server() {
#ifdef _WIN32
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data)) throw std::runtime_error("WSAStartup");
#endif
        listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener_ == kInvalid) throw std::runtime_error("socket");
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(listener_, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) || listen(listener_, 4))
            throw std::runtime_error("bind/listen");
#ifdef _WIN32
        int size = sizeof(address);
#else
        socklen_t size = sizeof(address);
#endif
        if (getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &size)) throw std::runtime_error("getsockname");
        url = "http://127.0.0.1:" + std::to_string(ntohs(address.sin_port)) + "/manifest.toml";
        worker_ = std::thread([this] {
            while (!stopped_) {
                const auto client = accept(listener_, nullptr, nullptr);
                if (client == kInvalid) break;
                serve(client);
                close_socket(client);
            }
        });
    }

    ~Server() {
        stopped_ = true;
#ifdef _WIN32
        shutdown(listener_, SD_BOTH);
#else
        shutdown(listener_, SHUT_RDWR);
#endif
        close_socket(listener_);
        worker_.join();
#ifdef _WIN32
        WSACleanup();
#endif
    }

    void offer(std::string version, char byte, Rule rule) {
        std::scoped_lock lock(mutex_);
        content_ = std::string(2 * 1024 * 1024, byte);
        tag_ = '"' + version + '"';
        manifest_ = "schema = 1\nversion = \"" + version + "\"\n[[asset]]\nkind = \"movie\"\nid = 1\n"
            "language = \"English\"\nwidth = 640\nheight = 360\nfps = 30\nframes = 24\nfirst_frame = 2\ncodec = \"av1\"\nbytes = " +
            std::to_string(content_.size()) + "\nsha256 = \"" + hash_bytes(content_) + "\"\n";
        second_.clear();
        second_headers = false;
        first_data = false;
        if (rule == Rule::two_files_gap) {
            second_ = std::string(content_.size(), static_cast<char>(byte + 1));
            manifest_ += "[[asset]]\nkind = \"movie\"\nid = 2\nlanguage = \"English\"\nwidth = 640\nheight = 360\n"
                "fps = 30\nframes = 24\nfirst_frame = 2\ncodec = \"av1\"\nbytes = " + std::to_string(second_.size()) +
                "\nsha256 = \"" + hash_bytes(second_) + "\"\n";
        }
        rule_ = rule;
        requests = ranges = validators = catalog_requests = 0;
        offsets_.clear();
    }

    std::vector<uint64_t> offsets() {
        std::scoped_lock lock(mutex_);
        return offsets_;
    }

    std::string manifest() {
        std::scoped_lock lock(mutex_);
        return manifest_;
    }

    std::string url;
    std::atomic_uint requests{0}, ranges{0}, validators{0};
    std::atomic_uint catalog_requests{0};
    std::atomic_bool second_headers{false}, first_data{false};

private:
    void serve(Socket client) {
        std::string request;
        char buffer[2048];
        while (request.find("\r\n\r\n") == request.npos && request.size() < 8192) {
            const auto count = recv(client, buffer, sizeof(buffer), 0);
            if (count <= 0) return;
            request.append(buffer, static_cast<size_t>(count));
        }
        const bool catalog = request.starts_with("GET /manifest.toml ");
        const bool second = request.starts_with("GET /movie-English-2.mp4 ");
        std::string content, etag;
        Rule rule;
        unsigned attempt = 0;
        {
            std::scoped_lock lock(mutex_);
            content = catalog ? manifest_ : second ? second_ : content_;
            etag = tag_;
            rule = catalog ? (rule_ == Rule::stall_catalog ? Rule::stall_headers :
                rule_ == Rule::catalog_missing ? Rule::catalog_missing : Rule::normal) : rule_;
            if (catalog) ++catalog_requests;
            else attempt = ++requests;
        }
        uint64_t offset = 0;
        std::string lower = request;
        std::ranges::transform(lower, lower.begin(), [](unsigned char ch) { return ch >= 'A' && ch <= 'Z' ? ch + 32 : ch; });
        const size_t range = lower.find("\r\nrange: bytes=");
        if (range != lower.npos) {
            offset = std::stoull(lower.substr(range + 15));
            ++ranges;
            if (lower.find("\r\nif-range: " + etag) != lower.npos) ++validators;
        }
        if (!catalog) {
            std::scoped_lock lock(mutex_);
            offsets_.push_back(offset);
        }
        if (rule == Rule::stall_headers) std::this_thread::sleep_for(1800ms);
        if (rule == Rule::catalog_missing && catalog) {
            send_bytes(client, "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            return;
        }
        if (rule == Rule::late_header && !catalog) std::this_thread::sleep_for(3400ms);
        if (rule == Rule::two_files_gap && second) std::this_thread::sleep_for(400ms);
        if (offset && rule == Rule::drop_then_416 && attempt == 2) {
            send_bytes(client, "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Encoding: gzip\r\nContent-Length: 11\r\nConnection: close\r\n\r\nrange error");
            return;
        }
        if (offset >= content.size()) return;
        const bool full = !offset || rule == Rule::drop_then_full;
        const bool wrong_range = offset && rule == Rule::drop_then_wrong_range && attempt == 2;
        const bool encoded_range = offset && rule == Rule::drop_then_encoded_range && attempt == 2;
        if (full) offset = 0;
        const uint64_t length = content.size() - offset;
        std::string headers = full ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 206 Partial Content\r\n";
        headers += "Content-Length: " + std::to_string(length) + "\r\nETag: " + etag + "\r\nConnection: close\r\n";
        if (!full) headers += "Content-Range: bytes " + std::to_string(wrong_range ? offset + 1 : offset) + "-" +
            std::to_string(content.size() - 1) + "/" + std::to_string(content.size()) + "\r\n";
        if (encoded_range) headers += "Content-Encoding: gzip\r\nContent-Encoding: identity\r\n";
        else if (!catalog && rule == Rule::normal) headers += "Content-Encoding: identity\r\n";
        if (!send_bytes(client, headers + "\r\n")) return;
        if (rule == Rule::two_files_gap && second) {
            second_headers = true;
            std::this_thread::sleep_for(3600ms);
        }
        if (rule == Rule::corrupt) content.front() = 'X';
        std::string_view body(content.data() + offset, static_cast<size_t>(length));
        if (rule == Rule::late_header && !catalog) {
            const auto part = body.substr(0, 64 * 1024);
            if (!send_bytes(client, part)) return;
            body.remove_prefix(part.size());
            first_data = true;
            std::this_thread::sleep_for(500ms);
        }
        if (attempt == 1 && (rule == Rule::drop_then_full || rule == Rule::drop_then_416 || rule == Rule::drop_then_wrong_range ||
                            rule == Rule::drop_then_encoded_range)) {
            send_bytes(client, body.substr(0, 64 * 1024));
            return;
        }
        while (!body.empty() && !stopped_) {
            const auto part = body.substr(0, 16 * 1024);
            if (!send_bytes(client, part)) return;
            body.remove_prefix(part.size());
            if (rule == Rule::slow || (rule == Rule::two_files_gap && !second)) std::this_thread::sleep_for(8ms);
            if (rule == Rule::trickle) std::this_thread::sleep_for(40ms);
        }
    }

    Socket listener_ = kInvalid;
    std::thread worker_;
    std::atomic_bool stopped_{false};
    std::mutex mutex_;
    std::string manifest_, content_, second_, tag_;
    std::vector<uint64_t> offsets_;
    Rule rule_ = Rule::normal;
};

bool wait_for(const std::function<bool()>& done) {
    const auto end = std::chrono::steady_clock::now() + 20s;
    while (std::chrono::steady_clock::now() < end) {
        if (done()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return false;
}

bool idle(MovieDownloads& downloads) {
    const bool ready = wait_for([&] { return !downloads.status().busy(); });
    expect(ready, "the background operation finishes");
    if (ready && downloads.status().phase == DownloadPhase::failed) std::cout << downloads.status().error << '\n';
    return ready;
}

void expect_installed(const fs::path& root, std::string_view version) {
    const auto active = installed(root);
    expect(active && active->complete && active->manifest.version == version &&
        matches(active->directory / active->manifest.assets.front().filename(), active->manifest.assets.front(), true),
        "only the complete, checksum-verified generation is activated");
}

struct Temporary {
    fs::path path = fs::temp_directory_path() / ("disruptor-download-test-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temporary() { fs::create_directory(path); }
    ~Temporary() { std::error_code error; fs::remove_all(path, error); }
};
} // namespace

int main() {
    for (auto phase : {DownloadPhase::downloading, DownloadPhase::verifying, DownloadPhase::removing}) {
        MoviePackStatus state;
        state.phase = phase;
        expect(state.blocks_play(), "active media mutations block game startup");
    }
    for (auto phase : {DownloadPhase::idle, DownloadPhase::checking, DownloadPhase::paused, DownloadPhase::failed}) {
        MoviePackStatus state;
        state.phase = phase;
        expect(!state.blocks_play(), "paused optional downloads and availability checks leave Play available");
    }
    expect(configured_movie_catalog() == kProjectMovieCatalog, "the default media catalog is independent of the game's Latest release");
    expect(trusted_catalog(kProjectMovieCatalog) &&
        asset_url(kProjectMovieCatalog, "1.2.3", "movie-English-1.mp4") ==
            "https://github.com/RecompTeam/DisruptorRecomp/releases/download/hd-movies-v1.2.3/movie-English-1.mp4",
        "the project catalog resolves immutable media release assets by version");
    expect(!trusted_catalog("https://raw.githubusercontent.com/RecompTeam/DisruptorRecomp/dev/hd-movies/manifest.toml") &&
        !trusted_catalog("https://raw.githubusercontent.com/Other/DisruptorRecomp/main/hd-movies/manifest.toml") &&
        !trusted_catalog(std::string(kProjectMovieCatalog) + "?override=1"), "only the exact project raw catalog is trusted");
    {
        const std::atomic_bool stopped{true};
        const auto accept = [](const HttpHeaders&) { return false; };
        const auto consume = [](std::span<const char>) { return false; };
        expect(http_get(kProjectMovieCatalog, 0, {}, stopped, accept, consume).error.empty() &&
            http_get("https://raw.githubusercontent.com/RecompTeam/DisruptorRecomp/dev/hd-movies/manifest.toml", 0, {}, stopped,
                accept, consume).error == "Untrusted HD pack address", "the transport uses the same narrow raw catalog allowlist");
    }
    expect(asset_url("https://github.com/RecompTeam/Media/releases/latest/download/manifest.toml", "1.2.3", "intro-all-0.png") ==
        "https://github.com/RecompTeam/Media/releases/download/hd-movies-v1.2.3/intro-all-0.png",
        "an explicitly configured release catalog retains versioned asset resolution");
    for (Rule rule : {Rule::stall_headers, Rule::trickle}) {
        Server slow;
        slow.offer("1.0.0", 'T', rule);
        const std::atomic_bool stopped{false};
        bool accepted = false;
        uint64_t received = 0;
        const auto start = std::chrono::steady_clock::now();
        const auto result = http_get(asset_url(slow.url, "1.0.0", "movie-English-1.mp4"), 0, {}, stopped,
            [&](const HttpHeaders& headers) { accepted = headers.status == 200; return accepted; },
            [&](std::span<const char> bytes) { received += bytes.size(); return true; }, 200ms);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        const bool timed_out = result.error == "Download timed out" || result.error.find("Timeout") != std::string::npos;
        std::cout << (rule == Rule::stall_headers ? "Headers" : "Trickling body") << " deadline: " <<
            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << " ms\n";
        expect(!result.complete && timed_out && elapsed >= 100ms && elapsed < 1500ms,
            "the absolute request deadline cancels a slow response promptly");
        if (rule == Rule::trickle) expect(accepted && received > 0, "a trickling body cannot evade the deadline");
    }
    {
        Server slow;
        slow.offer("1.0.0", 'T', Rule::stall_headers);
        std::atomic_bool stopped{false};
        std::thread cancel([&] { std::this_thread::sleep_for(200ms); stopped = true; });
        const auto start = std::chrono::steady_clock::now();
        const auto result = http_get(asset_url(slow.url, "1.0.0", "movie-English-1.mp4"), 0, {}, stopped,
            [](const HttpHeaders&) { return true; }, [](std::span<const char>) { return true; }, 5s);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        cancel.join();
        std::cout << "Cancellation while awaiting headers: " <<
            std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count() << " ms\n";
        expect(!result.complete && stopped && elapsed >= 100ms && elapsed < 1500ms,
            "cancellation interrupts an outstanding header request without waiting for the server");
    }
    {
        Server ordinary;
        ordinary.offer("1.0.0", 'T', Rule::normal);
        const std::atomic_bool stopped{false};
        bool completed = true;
        for (unsigned request = 0; request < 70 && completed; ++request) {
            const auto result = http_get(ordinary.url, 0, {}, stopped,
                [](const HttpHeaders& headers) { return headers.status == 200 && !headers.encoded; },
                [](std::span<const char>) { return true; }, 5s);
            completed = result.complete;
        }
        expect(completed, "closed request contexts are retired rather than exhausting the bounded registry");
    }
    {
        Temporary profile;
        Server delayed;
        delayed.offer("1.0.0", 'A', Rule::stall_catalog);
        MovieDownloads downloads(profile.path, delayed.url);
        downloads.visit();
        expect(wait_for([&] { return delayed.catalog_requests > 0; }), "the automatic catalogue check starts");
        downloads.pause();
        if (!idle(downloads)) return 1;
        delayed.offer("1.0.0", 'A', Rule::normal);
        downloads.visit();
        if (!idle(downloads)) return 1;
        expect(downloads.status().offered && delayed.catalog_requests > 0,
            "revisiting Movies retries an interrupted automatic check");
    }
    {
        Temporary profile;
        Server delayed;
        delayed.offer("1.0.0", 'A', Rule::late_header);
        MovieDownloads downloads(profile.path, delayed.url);
        downloads.check();
        if (!idle(downloads)) return 1;
        downloads.download();
        expect(wait_for([&] { return downloads.status().waiting_for_data; }), "slow response headers expose the waiting state");
        expect(wait_for([&] { return delayed.first_data.load(); }), "the server delivers the first block");
        const auto deadline = std::chrono::steady_clock::now() + 150ms;
        bool updated = false;
        do {
            const auto state = downloads.status();
            updated = !state.waiting_for_data && state.received > 0;
            if (!updated) std::this_thread::sleep_for(5ms);
        } while (!updated && std::chrono::steady_clock::now() < deadline);
        expect(updated, "the first bytes after a stall remove the waiting state immediately");
        if (!idle(downloads)) return 1;
    }
    {
        Temporary profile;
        Server pair;
        pair.offer("1.0.0", 'A', Rule::two_files_gap);
        const auto root = profile.path / "hd-movies";
        const auto manifest = parse_manifest(pair.manifest());
        constexpr uint64_t partial_bytes = 256 * 1024;
        {
            MovieDownloads seed(profile.path, pair.url);
            seed.check();
            if (!idle(seed)) return 1;
            require_directory(root / "downloads");
            const auto staged = root / "downloads" / manifest.digest;
            require_directory(staged);
            write_atomic(staged / "movie-English-2.mp4.part", std::string(partial_bytes, 'B'));
        }
        MovieDownloads downloads(profile.path, pair.url);
        expect(downloads.status().received == partial_bytes, "resume counts a partial from a later file");
        downloads.download();
        bool decreased = false;
        expect(wait_for([&] {
            const auto state = downloads.status();
            if (state.phase == DownloadPhase::downloading && state.received < partial_bytes) decreased = true;
            return pair.second_headers.load();
        }), "the downloader reaches the next file");
        std::this_thread::sleep_for(100ms);
        const auto between = downloads.status();
        const uint64_t expected = manifest.assets.front().bytes + partial_bytes;
        expect(!decreased && between.received == expected, "pack progress includes already stored files throughout resume");
        expect(between.bytes_per_second > 0.0 && !between.waiting_for_data,
            "opening the next file does not discard the most recent speed estimate");
        expect(between.blocks_play(), "a real transfer blocks game startup even between files");
        expect(wait_for([&] {
            const auto state = downloads.status();
            return state.waiting_for_data && state.bytes_per_second == 0 && state.received == expected;
        }), "a real transfer stall is reported without dropping pack progress");
        if (!idle(downloads)) return 1;
        const auto active = installed(root);
        expect(active && active->complete && active->manifest.assets.size() == 2 &&
            std::ranges::all_of(active->manifest.assets, [&](const Asset& asset) {
                return matches(active->directory / asset.filename(), asset, true);
            }), "both files are still installed and verified after the stall");
    }
    Temporary temporary;
    Server server;
    const auto root = temporary.path / "hd-movies";
    server.offer("1.0.0", 'A', Rule::slow);
    {
        MovieDownloads downloads(temporary.path, server.url);
        downloads.check();
        if (!idle(downloads)) return 1;
        expect(downloads.status().offered, "the catalog is available");
        downloads.download();
        expect(wait_for([&] { return downloads.status().received > 0; }), "a partial file is written");
        downloads.pause();
        if (!idle(downloads)) return 1;
        const auto paused = downloads.status();
        expect(paused.phase == DownloadPhase::paused && paused.received > 0 && paused.received < paused.total,
            "pause retains an incomplete file");
        expect(!paused.blocks_play(), "pausing a real download re-enables game startup");
        expect(!installed(root), "an incomplete download never becomes active");
    }
    server.offer("1.0.0", 'A', Rule::normal);
    MovieDownloads downloads(temporary.path, server.url);
    expect(downloads.status().offered && downloads.status().received > 0, "the next launcher restores download progress");
    downloads.download();
    if (!idle(downloads)) return 1;
    expect_installed(root, "1.0.0");
    expect(server.ranges > 0 && server.validators > 0, "resume sends Range and the stored strong If-Range validator");
    {
        const auto active = installed(root);
        if (!active) return 1;
        const auto& asset = active->manifest.assets.front();
        expect(downloads.status().complete, "a verified installed pack needs no repair");
        write_atomic(active->directory / asset.filename(), std::string(static_cast<size_t>(asset.bytes), 'X'));
        {
            Server unavailable;
            unavailable.offer("1.0.0", 'A', Rule::catalog_missing);
            MovieDownloads offline(temporary.path, unavailable.url);
            expect(!offline.status().offered, "the other source has no matching cached catalogue");
            offline.check();
            if (!idle(offline)) return 1;
            const auto damaged = offline.status();
            expect(damaged.installed && !damaged.complete && !damaged.offered && !damaged.has_partial && damaged.received == 0,
                "offline same-size damage needs repair rather than appearing as a paused complete download");
        }
        downloads.check();
        if (!idle(downloads)) return 1;
        expect(downloads.status().installed && !downloads.status().complete,
            "checking updates detects same-size damage and makes repair necessary");
        downloads.download();
        if (!idle(downloads)) return 1;
        expect_installed(root, "1.0.0");
        expect(downloads.status().complete, "successful repair restores the healthy state");
    }
    for (const auto& scenario : {std::pair{Rule::drop_then_full, "2.0.0"}, {Rule::drop_then_416, "3.0.0"},
                                 {Rule::drop_then_wrong_range, "4.0.0"}, {Rule::drop_then_encoded_range, "4.1.0"}}) {
        server.offer(scenario.second, scenario.first == Rule::drop_then_encoded_range ? 'R' : scenario.second[0], scenario.first);
        downloads.check();
        if (!idle(downloads)) return 1;
        expect(downloads.status().update, "the launcher offers a new pack version");
        downloads.download();
        if (!idle(downloads)) return 1;
        expect_installed(root, scenario.second);
        expect(server.ranges > 0, "an interrupted response attempts resume before a safe restart");
        const auto offsets = server.offsets();
        expect(offsets.size() >= 2 && offsets[0] == 0 && offsets[1] > 0 &&
            (scenario.first == Rule::drop_then_full || (offsets.size() >= 3 && offsets[2] == 0)),
            "416 and an inconsistent 206 explicitly discard the previous offset");
    }
    server.offer("5.0.0", 'E', Rule::corrupt);
    downloads.check();
    if (!idle(downloads)) return 1;
    downloads.download();
    if (!idle(downloads)) return 1;
    expect(downloads.status().phase == DownloadPhase::failed, "a persistent checksum mismatch is an explicit error");
    expect_installed(root, "4.1.0");
    server.offer("5.0.0", 'E', Rule::normal);
    downloads.download();
    if (!idle(downloads)) return 1;
    expect_installed(root, "5.0.0");
    server.offer("6.0.0", 'F', Rule::slow);
    downloads.check();
    if (!idle(downloads)) return 1;
    downloads.download();
    expect(wait_for([&] { return downloads.status().received > 0; }), "the staged update has bytes");
    downloads.pause();
    if (!idle(downloads)) return 1;
    MovieDownloads stale(temporary.path, server.url);
    server.offer("7.0.0", 'G', Rule::normal);
    downloads.check();
    if (!idle(downloads)) return 1;
    expect(downloads.status().has_partial && downloads.status().received == 0,
        "a partial download remains manageable after the catalog changes");
    stale.download();
    if (!idle(stale)) return 1;
    expect(stale.status().phase == DownloadPhase::failed, "a stale launcher cannot activate an older accepted catalog");
    downloads.remove(true);
    if (!idle(downloads)) return 1;
    expect(!downloads.status().has_partial, "discard removes abandoned staging generations");
    expect_installed(root, "5.0.0");
    server.offer("6.0.0", 'F', Rule::normal);
    downloads.check();
    if (!idle(downloads)) return 1;
    expect(downloads.status().phase == DownloadPhase::failed && downloads.status().available_version == "7.0.0",
        "the catalog cannot downgrade an accepted but not yet installed version");
    server.offer("7.0.0", 'H', Rule::normal);
    downloads.check();
    if (!idle(downloads)) return 1;
    expect(downloads.status().phase == DownloadPhase::failed && downloads.status().available_version == "7.0.0",
        "the catalog cannot silently replace an accepted version");
    downloads.remove(false);
    if (!idle(downloads)) return 1;
    expect(!installed(root), "the launcher removes the pack on request");
    if (!failures) std::cout << "HD movie downloads: PASS\n";
    return failures ? 1 : 0;
}
