#ifndef PSX_PATH_IDENTITY_H
#define PSX_PATH_IDENTITY_H

#include <filesystem>
#include <system_error>

#if defined(_WIN32) && defined(_MSC_VER)
#include <cstring>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace psx_path_detail {

inline bool file_id_unsupported(DWORD error) noexcept {
    return error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED;
}

inline std::error_code win_error(DWORD error) noexcept {
    return {static_cast<int>(error), std::system_category()};
}

struct IdentityHandle {
    explicit IdentityHandle(const std::filesystem::path& path) noexcept
        : value(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr)) {}
    ~IdentityHandle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
    IdentityHandle(const IdentityHandle&) = delete;
    IdentityHandle& operator=(const IdentityHandle&) = delete;
    HANDLE value;
};

inline bool read_identity(HANDLE handle, FILE_ID_INFO& identity, std::error_code& failed) noexcept {
    if (GetFileInformationByHandleEx(handle, FileIdInfo, &identity, sizeof(identity))) return true;
    const DWORD error = GetLastError();
    if (!file_id_unsupported(error)) {
        failed = win_error(error);
        return false;
    }
    BY_HANDLE_FILE_INFORMATION legacy{};
    if (!GetFileInformationByHandle(handle, &legacy)) {
        failed = win_error(GetLastError());
        return false;
    }
    identity = {};
    identity.VolumeSerialNumber = legacy.dwVolumeSerialNumber;
    std::memcpy(identity.FileId.Identifier, &legacy.nFileIndexHigh, sizeof(DWORD));
    std::memcpy(identity.FileId.Identifier + sizeof(DWORD), &legacy.nFileIndexLow, sizeof(DWORD));
    return true;
}

inline bool equivalent_with_legacy_ids(const std::filesystem::path& left, const std::filesystem::path& right,
                                       std::error_code& failed) noexcept {
    // Some file systems guarantee stable file identifiers only while both handles remain open.
    const IdentityHandle first(left);
    if (first.value == INVALID_HANDLE_VALUE) {
        failed = win_error(GetLastError());
        return false;
    }
    const IdentityHandle second(right);
    if (second.value == INVALID_HANDLE_VALUE) {
        failed = win_error(GetLastError());
        return false;
    }
    FILE_ID_INFO first_id{}, second_id{};
    if (!read_identity(first.value, first_id, failed) || !read_identity(second.value, second_id, failed)) return false;
    failed.clear();
    return first_id.VolumeSerialNumber == second_id.VolumeSerialNumber &&
           std::memcmp(first_id.FileId.Identifier, second_id.FileId.Identifier, sizeof(first_id.FileId.Identifier)) == 0;
}

} // namespace psx_path_detail
#endif

inline bool psx_file_equivalent(const std::filesystem::path& left, const std::filesystem::path& right,
                                std::error_code& failed) noexcept {
    const bool same = std::filesystem::equivalent(left, right, failed);
#if defined(_WIN32) && defined(_MSC_VER)
    // MSVC 14.50's equivalent() lacks the legacy file-ID fallback on FAT/exFAT (microsoft/STL#6180).
    if (failed.category() == std::system_category() && psx_path_detail::file_id_unsupported(static_cast<DWORD>(failed.value())))
        return psx_path_detail::equivalent_with_legacy_ids(left, right, failed);
#endif
    return same;
}

inline bool psx_file_equivalent(const std::filesystem::path& left, const std::filesystem::path& right) {
    std::error_code failed;
    const bool same = psx_file_equivalent(left, right, failed);
    if (failed) throw std::filesystem::filesystem_error("equivalent", left, right, failed);
    return same;
}

#endif
