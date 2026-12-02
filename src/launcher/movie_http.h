#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>

namespace disruptor::movies {

inline constexpr char kProjectMovieCatalog[] =
    "https://raw.githubusercontent.com/RecompTeam/DisruptorRecomp/main/hd-movies/manifest.toml";

struct HttpHeaders {
    int status = 0;
    std::string etag, content_range;
    std::optional<uint64_t> length;
    bool encoded = false;
};

struct HttpResult {
    HttpHeaders headers;
    bool complete = false;
    std::string error;
};

bool strong_etag(const std::string& value);
bool local_catalog(const std::string& url);
bool trusted_catalog(const std::string& url);
std::string asset_url(const std::string& catalog, const std::string& version, const std::string& filename);

using AcceptHeaders = std::function<bool(const HttpHeaders&)>;
using ConsumeBytes = std::function<bool(std::span<const char>)>;
HttpResult http_get(const std::string& url, uint64_t offset, const std::string& etag, const std::atomic_bool& stopped,
                    const AcceptHeaders& accept, const ConsumeBytes& consume,
                    std::chrono::milliseconds timeout = std::chrono::minutes(5));

} // namespace disruptor::movies
