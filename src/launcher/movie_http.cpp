#include "movie_http.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#else
#include <curl/curl.h>
#include <dlfcn.h>
#endif

namespace disruptor::movies {
namespace {

std::optional<uint64_t> number(std::string_view text) {
    uint64_t value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) return {};
    return value;
}

bool safe_url(std::string_view url) {
    return url.size() <= 2048 && std::ranges::all_of(url, [](char ch) {
        return ch > ' ' && ch <= '~' && ch != '\\' && ch != '#' && ch != '?' && ch != '@' && ch != '%';
    });
}

bool trusted_request_url(std::string_view url) {
    return safe_url(url) && (url == kProjectMovieCatalog || url.starts_with("https://github.com/RecompTeam/") ||
                            url.starts_with("http://127.0.0.1:"));
}

bool identity_encoding(std::string_view value) {
    for (;;) {
        const size_t comma = value.find(',');
        auto token = value.substr(0, comma);
        while (!token.empty() && (token.front() == ' ' || token.front() == '\t')) token.remove_prefix(1);
        while (!token.empty() && (token.back() == ' ' || token.back() == '\t')) token.remove_suffix(1);
        constexpr std::string_view identity = "identity";
        if (token.size() != identity.size() || !std::equal(token.begin(), token.end(), identity.begin(), [](char one, char two) {
            return (one >= 'A' && one <= 'Z' ? one + 32 : one) == two;
        })) return false;
        if (comma == value.npos) return true;
        value.remove_prefix(comma + 1);
    }
}

} // namespace

bool strong_etag(const std::string& value) {
    return value.size() >= 2 && value.size() <= 256 && value.front() == '"' && value.back() == '"' &&
           std::ranges::all_of(value, [](char ch) { return ch >= '!' && ch <= '~'; });
}

bool local_catalog(const std::string& url) {
    constexpr std::string_view prefix = "http://127.0.0.1:";
    if (!safe_url(url) || !url.starts_with(prefix)) return false;
    const size_t separator = url.find('/', prefix.size());
    if (separator == url.npos) return false;
    const auto port = number(std::string_view(url).substr(prefix.size(), separator - prefix.size()));
    return port && *port > 0 && *port <= 65535 && url.ends_with("/manifest.toml");
}

bool trusted_catalog(const std::string& url) {
    if (url == kProjectMovieCatalog) return true;
    if (local_catalog(url)) return true;
    return safe_url(url) && url.starts_with("https://github.com/RecompTeam/") &&
           url.find("/releases/") != url.npos && url.ends_with("/manifest.toml") && url.find("..") == url.npos;
}

std::string asset_url(const std::string& catalog, const std::string& version, const std::string& filename) {
    if (!trusted_catalog(catalog)) throw std::runtime_error("Invalid HD pack catalog address");
    if (local_catalog(catalog)) return catalog.substr(0, catalog.rfind('/') + 1) + filename;
    if (catalog == kProjectMovieCatalog)
        return "https://github.com/RecompTeam/DisruptorRecomp/releases/download/hd-movies-v" + version + "/" + filename;
    return catalog.substr(0, catalog.find("/releases/") + 10) + "download/hd-movies-v" + version + "/" + filename;
}

#ifdef _WIN32
namespace {

class InternetHandle {
public:
    explicit InternetHandle(HINTERNET opened) : value(opened) {}
    ~InternetHandle() { if (value) WinHttpCloseHandle(value); }
    InternetHandle(const InternetHandle&) = delete;
    HINTERNET value;
};

struct AsyncState {
    std::mutex mutex;
    std::condition_variable ready;
    DWORD event = 0, bytes = 0, error = 0;
    bool closed = false;
    std::array<char, 64 * 1024> buffer{};
    std::wstring headers;
};

class CompletionRegistry {
public:
    DWORD_PTR add(const std::shared_ptr<AsyncState>& state) {
        std::scoped_lock lock(mutex_);
        if (states_.size() >= 64) return 0;
        do ++next_; while (!next_ || states_.contains(next_));
        states_.emplace(next_, state);
        return next_;
    }

    std::shared_ptr<AsyncState> get(DWORD_PTR token, bool closing = false) {
        std::scoped_lock lock(mutex_);
        const auto found = states_.find(token);
        if (found == states_.end()) return {};
        auto state = found->second;
        if (closing) states_.erase(found);
        return state;
    }
private:
    std::mutex mutex_;
    std::unordered_map<DWORD_PTR, std::shared_ptr<AsyncState>> states_;
    DWORD_PTR next_ = 0;
};

CompletionRegistry& completions() {
    // WinHTTP can finish closing a request after its worker and the launcher's other objects have gone.
    static auto* registry = new CompletionRegistry;
    return *registry;
}

class AsyncRequest {
public:
    explicit AsyncRequest(HINTERNET request) : value(request) {}
    ~AsyncRequest() {
        if (const DWORD failed = close()) std::fprintf(stderr, "disruptor: WinHTTP close failed (%lu)\n", failed);
    }
    AsyncRequest(const AsyncRequest&) = delete;

    bool initialize() {
        if (!value) return false;
        state_ = std::make_shared<AsyncState>();
        token_ = completions().add(state_);
        if (!token_) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return false; }
        if (WinHttpSetOption(value, WINHTTP_OPTION_CONTEXT_VALUE, &token_, sizeof(token_)) &&
            WinHttpSetStatusCallback(value, &callback, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0)
                != WINHTTP_INVALID_STATUS_CALLBACK) return true;
        (void)completions().get(token_, true);
        token_ = 0;
        return false;
    }

    DWORD close() {
        const HINTERNET handle = std::exchange(value, nullptr);
        if (!handle || WinHttpCloseHandle(handle)) return 0;
        const DWORD failed = GetLastError();
        return failed ? failed : ERROR_WINHTTP_INTERNAL_ERROR;
    }

    template<class Call>
    bool run(DWORD expected, const std::atomic_bool& stopped, std::chrono::steady_clock::time_point deadline, Call issue) {
        auto& state = *state_;
        {
            std::scoped_lock lock(state.mutex);
            state.event = state.bytes = state.error = 0;
        }
        bytes = error = 0;
        if (stopped || std::chrono::steady_clock::now() >= deadline) {
            error = stopped ? ERROR_OPERATION_ABORTED : ERROR_WINHTTP_TIMEOUT;
            return false;
        }
        if (!issue()) { error = GetLastError(); return false; }
        std::unique_lock lock(state.mutex);
        while (!state.event && !state.closed && !stopped && std::chrono::steady_clock::now() < deadline) {
            state.ready.wait_until(lock, std::min(deadline, std::chrono::steady_clock::now() + std::chrono::milliseconds(50)));
        }
        if (stopped) { error = ERROR_OPERATION_ABORTED; return false; }
        if (std::chrono::steady_clock::now() >= deadline) { error = ERROR_WINHTTP_TIMEOUT; return false; }
        bytes = state.bytes;
        error = state.error;
        return state.event == expected;
    }

    DWORD_PTR context() const { return token_; }
    std::array<char, 64 * 1024>& buffer() { return state_->buffer; }
    std::wstring& headers() { return state_->headers; }
    HINTERNET value;
    DWORD bytes = 0, error = 0;

private:
    static void CALLBACK callback(HINTERNET, DWORD_PTR context, DWORD status, void* information, DWORD length) {
        auto state = completions().get(context, status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING);
        if (!state) return;
        std::scoped_lock lock(state->mutex);
        if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) state->closed = true;
        else if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
            state->event = status;
            state->error = length >= sizeof(WINHTTP_ASYNC_RESULT) ?
                static_cast<const WINHTTP_ASYNC_RESULT*>(information)->dwError : ERROR_WINHTTP_INTERNAL_ERROR;
        } else if (status == WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE || status == WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE ||
                   status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE) {
            state->event = status;
            state->bytes = length;
        } else return;
        state->ready.notify_all();
    }

    std::shared_ptr<AsyncState> state_;
    DWORD_PTR token_ = 0;
};

std::wstring wide(std::string_view text) { return {text.begin(), text.end()}; }

std::string header(HINTERNET request, DWORD query) {
    DWORD bytes = 0;
    WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes, WINHTTP_NO_HEADER_INDEX);
    if (!bytes || bytes > 8192) return {};
    std::wstring text(bytes / sizeof(wchar_t), L'\0');
    if (!WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, text.data(), &bytes, WINHTTP_NO_HEADER_INDEX)) return {};
    text.resize(bytes / sizeof(wchar_t));
    if (!text.empty() && text.back() == L'\0') text.pop_back();
    if (!std::ranges::all_of(text, [](wchar_t ch) { return ch >= 32 && ch <= 126; })) return {};
    std::string ascii;
    ascii.reserve(text.size());
    for (wchar_t ch : text) ascii.push_back(static_cast<char>(ch));
    return ascii;
}

bool encoded_response(HINTERNET request) {
    DWORD index = 0;
    for (unsigned count = 0; count < 32; ++count) {
        DWORD bytes = 0, queried = index;
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_ENCODING, WINHTTP_HEADER_NAME_BY_INDEX,
                nullptr, &bytes, &queried)) return true;
        const DWORD error = GetLastError();
        if (error == ERROR_WINHTTP_HEADER_NOT_FOUND) return false;
        if (error != ERROR_INSUFFICIENT_BUFFER || !bytes || bytes > 8192 || bytes % sizeof(wchar_t)) return true;
        std::wstring text(bytes / sizeof(wchar_t), L'\0');
        queried = index;
        if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_CONTENT_ENCODING, WINHTTP_HEADER_NAME_BY_INDEX,
                text.data(), &bytes, &queried) || queried <= index) return true;
        index = queried;
        text.resize(bytes / sizeof(wchar_t));
        if (!text.empty() && text.back() == L'\0') text.pop_back();
        std::string value;
        for (wchar_t ch : text) {
            if (ch != L'\t' && (ch < 32 || ch > 126)) return true;
            value.push_back(static_cast<char>(ch));
        }
        if (!identity_encoding(value)) return true;
    }
    return true;
}

HttpResult failure(HttpResult result, std::string_view reason) {
    result.error = std::string(reason) + " (WinHTTP " + std::to_string(GetLastError()) + ")";
    return result;
}

HttpResult async_failure(HttpResult result, const AsyncRequest& request, const std::atomic_bool& stopped) {
    if (!stopped) result.error = request.error == ERROR_WINHTTP_TIMEOUT ? "Download timed out" :
        "Download interrupted (WinHTTP " + std::to_string(request.error) + ")";
    return result;
}

} // namespace

HttpResult http_get(const std::string& url, uint64_t offset, const std::string& etag, const std::atomic_bool& stopped,
                    const AcceptHeaders& accept, const ConsumeBytes& consume, std::chrono::milliseconds timeout) {
    HttpResult result;
    const bool local = url.starts_with("http://127.0.0.1:");
    if (!trusted_request_url(url)) {
        result.error = "Untrusted HD pack address";
        return result;
    }
    if (stopped) return result;
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    const InternetHandle session(WinHttpOpen(L"DisruptorRecomp HD movies", local ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    if (!session.value) return failure(std::move(result), "Cannot start HTTP");
    if (!WinHttpSetTimeouts(session.value, 8000, 8000, 8000, 8000))
        return failure(std::move(result), "Cannot set HTTP timeouts");
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    if (!WinHttpSetOption(session.value, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)))
        return failure(std::move(result), "Cannot set redirect policy");
    DWORD redirects = 8;
    WinHttpSetOption(session.value, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &redirects, sizeof(redirects));
    const auto address = wide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(address.c_str(), 0, 0, &parts)) return failure(std::move(result), "Invalid HTTP address");
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    const std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    const InternetHandle connection(WinHttpConnect(session.value, host.c_str(), parts.nPort, 0));
    if (!connection.value) return failure(std::move(result), "Cannot connect");
    std::wstring headers = L"Accept-Encoding: identity\r\n";
    if (offset) {
        headers += L"Range: bytes=" + std::to_wstring(offset) + L"-\r\n";
        if (strong_etag(etag)) headers += L"If-Range: " + wide(etag) + L"\r\n";
    }
    AsyncRequest request(WinHttpOpenRequest(connection.value, L"GET", path.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, local ? 0 : WINHTTP_FLAG_SECURE));
    auto finish = [&](HttpResult answer) {
        if (const DWORD error = request.close()) {
            answer.complete = false;
            std::fprintf(stderr, "disruptor: WinHTTP close failed (%lu)\n", error);
            if (answer.error.empty()) answer.error = "Cannot close HD request (WinHTTP " + std::to_string(error) + ")";
        }
        return answer;
    };
    if (!request.initialize()) return finish(failure(std::move(result), "Cannot request HD file"));
    request.headers() = std::move(headers);
    DWORD features = WINHTTP_DISABLE_COOKIES;
    WinHttpSetOption(request.value, WINHTTP_OPTION_DISABLE_FEATURE, &features, sizeof(features));
    DWORD logon = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
    WinHttpSetOption(request.value, WINHTTP_OPTION_AUTOLOGON_POLICY, &logon, sizeof(logon));
    if (!request.run(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, stopped, deadline, [&] {
        return WinHttpSendRequest(request.value, request.headers().c_str(), static_cast<DWORD>(request.headers().size()),
            WINHTTP_NO_REQUEST_DATA, 0, 0, request.context());
    }) || !request.run(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, stopped, deadline, [&] {
        return WinHttpReceiveResponse(request.value, nullptr);
    })) return finish(async_failure(std::move(result), request, stopped));
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        return finish(failure(std::move(result), "Cannot read HTTP status"));
    result.headers.status = static_cast<int>(status);
    result.headers.etag = header(request.value, WINHTTP_QUERY_ETAG);
    result.headers.content_range = header(request.value, WINHTTP_QUERY_CONTENT_RANGE);
    result.headers.length = number(header(request.value, WINHTTP_QUERY_CONTENT_LENGTH));
    result.headers.encoded = encoded_response(request.value);
    if (stopped || !accept(result.headers)) return finish(std::move(result));
    while (!stopped) {
        if (!request.run(WINHTTP_CALLBACK_STATUS_READ_COMPLETE, stopped, deadline, [&] {
            return WinHttpReadData(request.value, request.buffer().data(), static_cast<DWORD>(request.buffer().size()), nullptr);
        })) return finish(async_failure(std::move(result), request, stopped));
        if (!request.bytes) { result.complete = true; break; }
        if (!consume(std::span(request.buffer().data(), static_cast<size_t>(request.bytes)))) break;
    }
    if (!result.complete && !stopped && std::chrono::steady_clock::now() >= deadline) result.error = "Download timed out";
    return finish(std::move(result));
}
#else
namespace {

struct Curl {
    decltype(&curl_easy_init) init;
    decltype(&curl_easy_setopt) set;
    decltype(&curl_easy_perform) perform;
    decltype(&curl_easy_cleanup) cleanup;
    decltype(&curl_global_init) global;
    decltype(&curl_easy_strerror) error;
    decltype(&curl_slist_append) append;
    decltype(&curl_slist_free_all) free_list;
};

template<class Function> bool symbol(void* module, const char* name, Function& function) {
    function = reinterpret_cast<Function>(dlsym(module, name));
    return function != nullptr;
}

const Curl* load_curl() {
    static Curl api{};
    static const bool loaded = [] {
        void* module = dlopen("libcurl.so.4", RTLD_NOW | RTLD_LOCAL);
        if (!module) module = dlopen("libcurl-gnutls.so.4", RTLD_NOW | RTLD_LOCAL);
        return module && symbol(module, "curl_easy_init", api.init) && symbol(module, "curl_easy_setopt", api.set) &&
            symbol(module, "curl_easy_perform", api.perform) && symbol(module, "curl_easy_cleanup", api.cleanup) &&
            symbol(module, "curl_global_init", api.global) && symbol(module, "curl_easy_strerror", api.error) &&
            symbol(module, "curl_slist_append", api.append) && symbol(module, "curl_slist_free_all", api.free_list) &&
            api.global(CURL_GLOBAL_DEFAULT) == CURLE_OK;
    }();
    return loaded ? &api : nullptr;
}

struct Transfer {
    const std::atomic_bool& stopped;
    const AcceptHeaders& accept;
    const ConsumeBytes& consume;
    HttpHeaders headers;
    bool accepted = false, consulted = false;
    size_t redirect_bytes = 0;
    std::exception_ptr exception;
};

std::string_view trimmed(std::string_view value) {
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
    while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' ' || value.back() == '\t'))
        value.remove_suffix(1);
    return value;
}

size_t collect_header(char* bytes, size_t size, size_t count, void* opaque) {
    auto& transfer = *static_cast<Transfer*>(opaque);
    try {
        const std::string_view line(bytes, size * count);
        if (line.starts_with("HTTP/")) {
            transfer.headers = {};
            transfer.consulted = transfer.accepted = false;
            transfer.redirect_bytes = 0;
            const size_t status = line.find(' ');
            if (status != line.npos) {
                const auto code = number(line.substr(status + 1, 3));
                transfer.headers.status = code ? static_cast<int>(*code) : 0;
            }
        } else if (const size_t colon = line.find(':'); colon != line.npos) {
            std::string name(line.substr(0, colon));
            std::ranges::transform(name, name.begin(), [](char ch) { return ch >= 'A' && ch <= 'Z' ? char(ch + 32) : ch; });
            const auto value = trimmed(line.substr(colon + 1));
            if (name == "content-length") transfer.headers.length = number(value);
            else if (name == "etag") transfer.headers.etag = value;
            else if (name == "content-range") transfer.headers.content_range = value;
            else if (name == "content-encoding") transfer.headers.encoded = transfer.headers.encoded || !identity_encoding(value);
        }
        return size * count;
    } catch (...) { transfer.exception = std::current_exception(); return 0; }
}

bool consult(Transfer& transfer) {
    if (!transfer.consulted) {
        transfer.consulted = true;
        transfer.accepted = transfer.accept(transfer.headers);
    }
    return transfer.accepted;
}

size_t collect_body(char* bytes, size_t size, size_t count, void* opaque) {
    auto& transfer = *static_cast<Transfer*>(opaque);
    try {
        if (transfer.stopped) return 0;
        if (transfer.headers.status >= 300 && transfer.headers.status < 400) {
            if (size * count > 65536 - transfer.redirect_bytes) return 0;
            transfer.redirect_bytes += size * count;
            return size * count;
        }
        return consult(transfer) && transfer.consume(std::span(bytes, size * count)) ? size * count : 0;
    } catch (...) { transfer.exception = std::current_exception(); return 0; }
}

int progress(void* opaque, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<Transfer*>(opaque)->stopped ? 1 : 0;
}

} // namespace

HttpResult http_get(const std::string& url, uint64_t offset, const std::string& etag, const std::atomic_bool& stopped,
                    const AcceptHeaders& accept, const ConsumeBytes& consume, std::chrono::milliseconds timeout) {
    HttpResult result;
    const bool local = url.starts_with("http://127.0.0.1:");
    if (!trusted_request_url(url)) {
        result.error = "Untrusted HD pack address";
        return result;
    }
    if (stopped) return result;
    const Curl* api = load_curl();
    if (!api) { result.error = "libcurl is unavailable"; return result; }
    CURL* request = api->init();
    if (!request) { result.error = "Cannot start HTTP"; return result; }
    Transfer transfer{stopped, accept, consume};
    curl_slist* headers = nullptr;
    auto add = [&](const std::string& line) {
        curl_slist* added = api->append(headers, line.c_str());
        if (!added) return false;
        headers = added;
        return true;
    };
    bool configured = add("Accept-Encoding: identity");
    if (offset) {
        configured = configured && add("Range: bytes=" + std::to_string(offset) + "-");
        if (strong_etag(etag)) configured = configured && add("If-Range: " + etag);
    }
    auto set = [&](CURLoption option, auto value) { configured = api->set(request, option, value) == CURLE_OK && configured; };
    set(CURLOPT_URL, url.c_str());
    if (local) set(CURLOPT_NOPROXY, "127.0.0.1");
    set(CURLOPT_USERAGENT, "DisruptorRecomp HD movies");
    set(CURLOPT_HTTPHEADER, headers);
    set(CURLOPT_FOLLOWLOCATION, 1L);
    set(CURLOPT_MAXREDIRS, 8L);
    // These options predate the minimum libcurl used by the supported Linux builds.
    set(CURLOPT_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS | (local ? CURLPROTO_HTTP : 0)));
    set(CURLOPT_REDIR_PROTOCOLS, static_cast<long>(local ? CURLPROTO_HTTP | CURLPROTO_HTTPS : CURLPROTO_HTTPS));
    set(CURLOPT_CONNECTTIMEOUT, 8L);
    set(CURLOPT_TIMEOUT_MS, static_cast<long>(std::clamp<int64_t>(timeout.count(), 1, 300000)));
    set(CURLOPT_LOW_SPEED_LIMIT, 1L);
    set(CURLOPT_LOW_SPEED_TIME, 8L);
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
    set(CURLOPT_HEADERFUNCTION, &collect_header);
    set(CURLOPT_HEADERDATA, &transfer);
    set(CURLOPT_WRITEFUNCTION, &collect_body);
    set(CURLOPT_WRITEDATA, &transfer);
    set(CURLOPT_NOPROGRESS, 0L);
    set(CURLOPT_XFERINFOFUNCTION, &progress);
    set(CURLOPT_XFERINFODATA, &transfer);
    const CURLcode status = configured ? api->perform(request) : CURLE_FAILED_INIT;
    api->cleanup(request);
    api->free_list(headers);
    if (transfer.exception) std::rethrow_exception(transfer.exception);
    result.headers = transfer.headers;
    const bool accepted = !stopped && consult(transfer);
    result.complete = status == CURLE_OK && accepted;
    if (status != CURLE_OK && !stopped) result.error = api->error(status);
    return result;
}
#endif

} // namespace disruptor::movies
