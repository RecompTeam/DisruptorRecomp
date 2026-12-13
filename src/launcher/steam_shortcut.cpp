#include "steam_shortcut.h"

#include "launcher_settings.h"
#include "launcher_flow.h"
#include "platform.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string_view>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include "atomic_file_write.h"
#ifdef _WIN32
#include <tlhelp32.h>
#endif

namespace fs = std::filesystem;
namespace disruptor::launcher::steam {
namespace {

using Bytes = std::string_view;
constexpr Bytes title = "Disruptor Recompiled";
constexpr Bytes marker = "--steam-shortcut";
constexpr std::uint32_t app_id = 0xa7e2c442u; // Stable across moves, CRC32 of RecompTeam/DisruptorRecomp with bit 31 set.
constexpr std::size_t limit = 16 * 1024 * 1024;

bool digits(Bytes text) {
    return !text.empty() && text.find_first_not_of("0123456789") == Bytes::npos;
}

bool running() {
#ifdef _WIN32
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return true;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool active = !Process32FirstW(snapshot, &entry);
    if (!active) {
        do {
            if (_wcsicmp(entry.szExeFile, L"steam.exe") == 0) { active = true; break; }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return active;
#else
    for (const auto& proc : fs::directory_iterator("/proc")) {
        if (!digits(proc.path().filename().string())) continue;
        std::string name;
        if (std::ifstream(proc.path() / "comm") >> name && name == "steam") return true;
    }
    return false;
#endif
}

std::string read_file(const fs::path& file) {
    if (fs::is_symlink(file)) throw std::runtime_error("The shortcuts file is a symbolic link");
    if (!fs::exists(file)) return std::string("\0shortcuts\0\x08\x08", 13);
    if (!fs::is_regular_file(file)) throw std::runtime_error("Expected a regular Steam shortcuts file");
    const auto size = fs::file_size(file);
    if (size > limit)
        throw std::runtime_error("Unexpected Steam shortcuts file");
    std::ifstream input(file, std::ios::binary);
    std::string bytes(static_cast<size_t>(size), '\0');
    if (!input.read(bytes.data(), bytes.size()) || input.peek() != EOF)
        throw std::runtime_error("Could not read the Steam shortcuts file");
    return bytes;
}

[[noreturn]] void malformed() {
    throw std::runtime_error("Unsupported or damaged Steam shortcuts file. No shortcuts changed");
}

bool same(Bytes a, Bytes b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        return x == y || (x >= 'A' && x <= 'Z' && x + 32 == y);
    });
}

// Keep unknown values and nested objects (including tags) in their original binary form.
struct Field {
    Bytes raw, key, value;
    unsigned type;
};

Bytes take(Bytes& input, size_t count) {
    if (count > input.size()) malformed();
    const auto part = input.substr(0, count);
    input.remove_prefix(count);
    return part;
}

Bytes terminated(Bytes& input) {
    const auto end = input.find('\0');
    if (end == Bytes::npos) malformed();
    return take(input, end + 1).substr(0, end);
}

Field field(Bytes& input, int depth = 0) {
    if (depth > 12) malformed();
    const Bytes start = input;
    const unsigned type = static_cast<unsigned char>(take(input, 1).front());
    const Bytes key = terminated(input);
    Bytes value;
    if (type == 0) {
        const Bytes body = input;
        while (!input.empty() && input.front() != 8) field(input, depth + 1);
        value = body.substr(0, body.size() - input.size());
        take(input, 1);
    } else if (type == 1) {
        value = terminated(input);
    } else if (type == 2 || type == 3 || type == 6) {
        value = take(input, 4);
    } else if (type == 7) {
        value = take(input, 8);
    } else malformed();
    return {start.substr(0, start.size() - input.size()), key, value, type};
}

std::string number(std::uint32_t value) {
    std::string bytes;
    for (int i = 0; i < 4; ++i) bytes += static_cast<char>(value >> (i * 8));
    return bytes;
}

std::string string_field(Bytes key, Bytes text) {
    return std::string(1, 1).append(key).append(1, 0).append(text).append(1, 0);
}

std::string int_field(Bytes key, std::uint32_t value) {
    return std::string(1, 2).append(key).append(1, 0).append(number(value));
}

struct Change {
    std::string target, folder, options;
    bool remove;
};

struct Library {
    bool installed = false, direct = true;
    std::string bytes;
};

Library shortcuts(Bytes input, const Change* edit = nullptr) {
    const auto root = field(input);
    if (root.type || !same(root.key, "shortcuts") || input != "\x08") malformed();
    Bytes entries = root.value;
    Library result;
    result.bytes.assign("\0shortcuts\0", 11);
    unsigned index = 0;
    auto append = [&](Bytes body) {
        result.bytes += '\0';
        result.bytes += std::to_string(index++);
        result.bytes += '\0';
        result.bytes.append(body);
        result.bytes += '\x08';
    };
    while (!entries.empty()) {
        const auto entry = field(entries);
        if (entry.type != 0 || !digits(entry.key)) malformed();
        Bytes fields = entry.value;
        bool ours = false, direct = false, own_id = false;
        bool seen_id = false, seen_options = false;
        std::string preserved;
        while (!fields.empty()) {
            const auto part = field(fields);
            if (same(part.key, "appid")) {
                if (seen_id || part.type != 2) malformed();
                seen_id = true;
                own_id = part.value == number(app_id);
            }
            if (same(part.key, "launchoptions")) {
                if (seen_options || part.type != 1) malformed();
                seen_options = true;
                ours = part.value.starts_with("--steam-shortcut ");
                direct = part.value.starts_with("--steam-shortcut --play ");
            }
            if (!same(part.key, "exe") && !same(part.key, "startdir") && !same(part.key, "launchoptions"))
                preserved.append(part.raw);
        }
        if (!ours || !own_id) {
            if (own_id) throw std::runtime_error("A different Steam shortcut already uses this ID");
            append(entry.value);
            continue;
        }
        if (result.installed) throw std::runtime_error("Multiple Disruptor shortcuts found. Check your Steam library");
        result.installed = true;
        result.direct = direct;
        if (edit && !edit->remove) {
            append(preserved + string_field("Exe", edit->target) + string_field("StartDir", edit->folder) +
                   string_field("LaunchOptions", edit->options));
        }
    }
    if (!result.installed && edit && !edit->remove) {
        append(int_field("appid", app_id) + string_field("AppName", title) + string_field("Exe", edit->target) +
               string_field("StartDir", edit->folder) + string_field("icon", "") + string_field("ShortcutPath", "") +
               string_field("LaunchOptions", edit->options) + int_field("IsHidden", 0) + int_field("AllowDesktopConfig", 1) +
               int_field("AllowOverlay", 1) + int_field("OpenVR", 0) + int_field("Devkit", 0) +
               string_field("DevkitGameID", "") + int_field("LastPlayTime", 0) + std::string("\0tags\0\x08", 7));
    }
    result.bytes.append("\x08\x08");
    return result;
}

std::string quoted_path(const fs::path& path) {
    const auto text = utf8(path);
#ifndef _WIN32
    if (text.find('\\') != std::string::npos) throw std::runtime_error("Steam paths cannot contain backslashes");
#endif
    if (!path.is_absolute() || text.find_first_of("\"\r\n$`%") != std::string::npos)
        throw std::runtime_error("Steam needs a full path without quotes, line breaks or shell variables");
    return "\"" + text + "\"";
}

} // namespace

fs::path launcher() {
#ifndef _WIN32
    if (const char* path = std::getenv("APPIMAGE"); path && *path) return fs::path(path);
#endif
    return platform::executable_path();
}

std::vector<Profile> profiles() {
    std::vector<std::pair<fs::path, std::string>> roots;
#ifdef _WIN32
    std::array<wchar_t, 32768> path{};
    DWORD size = static_cast<DWORD>(sizeof(path));
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ,
                     nullptr, path.data(), &size) == ERROR_SUCCESS)
        roots.emplace_back(path.data(), "Steam");
#else
    const auto home = std::getenv("HOME");
    if (!home || !*home) return {};
    roots.emplace_back(fs::path(home) / ".local/share/Steam", "Steam");
    roots.emplace_back(fs::path(home) / ".steam/steam", "Steam");
    roots.emplace_back(fs::path(home) / ".var/app/com.valvesoftware.Steam/.local/share/Steam", "Steam Flatpak");
#endif
    std::vector<Profile> found;
    for (const auto& [root, label] : roots) {
        std::error_code error;
        for (const auto& folder : fs::directory_iterator(root / "userdata", error)) {
            const std::string id = utf8(folder.path().filename());
            if (!digits(id) || id == "0" || !fs::is_directory(folder.path() / "config", error)) continue;
            const auto config = fs::canonical(folder.path() / "config", error);
            if (error) continue;
            const auto file = config / "shortcuts.vdf";
            if (std::ranges::any_of(found, [&](const Profile& item) { return item.file == file; })) continue;
            Profile profile{file, label + " / " + id, false, true, {}};
            try {
                const auto library = shortcuts(read_file(file));
                profile.installed = library.installed;
                profile.direct = library.direct;
            } catch (const std::exception& e) { profile.error = e.what(); }
            found.push_back(std::move(profile));
        }
    }
    return found;
}

void save(const Profile& profile, const fs::path& executable, const fs::path& data, bool direct, bool remove) {
    if (running()) throw std::runtime_error("Exit Steam in Desktop Mode, then try again");
    const auto& file = profile.file;
    const auto config = fs::canonical(file.parent_path());
#ifdef _WIN32
    // Sharing mode zero covers other desktop sessions using the same Steam library.
    const HANDLE lock = CreateFileW((config / L"shortcuts.vdf.disruptor.lock").c_str(), GENERIC_WRITE, 0,
                                    nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (lock == INVALID_HANDLE_VALUE) throw std::runtime_error("Could not lock this Steam profile. Please try again");
    const std::unique_ptr<void, decltype(&CloseHandle)> writer(lock, CloseHandle);
#else
    const platform::Instance writer(config);
    if (!writer.first()) throw std::runtime_error("Could not lock this Steam profile. Please try again");
#endif
    const std::string before = read_file(file);
    Change change{{}, {}, {}, remove};
    if (!remove) {
        if (!fs::is_regular_file(executable)) throw std::runtime_error("The launcher could not be located");
        change.target = quoted_path(executable);
        change.folder = quoted_path(executable.parent_path());
        const auto folder = data.lexically_normal();
        auto argument = quoted_path(folder);
#ifdef _WIN32
        argument = narrow(quote(folder.wstring()));
#endif
        change.options = std::string(marker) + (direct ? " --play" : "") + " --data-dir " + argument;
    }
    const auto library = shortcuts(before, &change);
    if (library.installed != profile.installed || (remove && !library.installed))
        throw std::runtime_error("The shortcut changed. Reopen this menu");
    if (library.bytes.size() > limit || shortcuts(library.bytes).installed == remove) malformed();
    if (library.bytes == before) return;
    if (fs::exists(file) && !psx::atomic_write_file(file.parent_path() / "shortcuts.vdf.disruptor.bak", before))
        throw std::runtime_error("Could not back up Steam shortcuts");
    if (running() || read_file(file) != before) throw std::runtime_error("Steam shortcuts changed. Try again with Steam closed");
    if (!psx::atomic_write_file(file, library.bytes)) throw std::runtime_error("Could not save Steam shortcuts");
}

} // namespace disruptor::launcher::steam
