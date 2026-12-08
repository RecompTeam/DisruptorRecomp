#include "game/settings/user_folder.h"
#include "path_identity.h"

#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fs = std::filesystem;
using namespace disruptor::user_folder;

namespace {

int g_failures = 0;

void expect(bool condition, const char* message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << "\n";
    ++g_failures;
}

void put(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string read(const fs::path& file) {
    std::ostringstream text;
    text << std::ifstream(file, std::ios::binary).rdbuf();
    return text.str();
}

bool throws(const auto& call) {
    try {
        call();
    } catch (const std::exception&) {
        return true;
    }
    return false;
}

void choose(const char* value) {
#ifdef _WIN32
    SetEnvironmentVariableA(kChosen, value);
#else
    if (value) setenv(kChosen, value, 1);
    else unsetenv(kChosen);
#endif
}

fs::path fresh(const char* name) {
    const fs::path folder = fs::temp_directory_path() / name;
    fs::remove_all(folder);
    fs::create_directories(folder);
    return fs::canonical(folder);
}

// Velopack's layout: Update.exe in the root, the program in current with its sq.version.
fs::path velopack(const fs::path& root, bool portable) {
    put(root / "Update.exe", "updater");
    put(root / "current" / "sq.version", "<version>0.1.0-alpha.6</version>");
    if (portable) put(root / ".portable", "");
    return root / "current";
}

void test_kinds_of_copy() {
    const fs::path root = fresh("disruptor-user-folder-test-kinds");
    expect(copy_of(root) == Copy::plain, "a folder of its own is a plain copy");
    const fs::path program = velopack(root, false);
    expect(copy_of(program) == Copy::installed, "current beside Update.exe with its sq.version is an installed copy");
    expect(copy_of(program / "") == Copy::installed, "a trailing separator changes nothing");
    put(root / ".portable", "");
    expect(copy_of(program) == Copy::portable, "and with .portable in the root a portable one");
    fs::remove(program / "sq.version");
    expect(copy_of(program) == Copy::plain, "without sq.version it is no Velopack copy");
    put(program / "sq.version", "");
    fs::remove(root / "Update.exe");
    expect(copy_of(program) == Copy::plain, "nor without Update.exe above it");
    const fs::path named = fresh("disruptor-user-folder-test-named") / "Current";
    put(named / "sq.version", "");
    put(named.parent_path() / "Update.exe", "");
    expect(copy_of(named) == Copy::installed, "the folder's name is matched whatever its case");
    const fs::path other = named.parent_path() / "unpacked";
    put(other / "sq.version", "");
    expect(copy_of(other) == Copy::plain, "a folder of another name beside Update.exe is a plain copy");
    const fs::path image = fresh("disruptor-user-folder-test-image") / "usr" / "bin";
    put(image / "sq.version", "");
    expect(copy_of(image) == Copy::plain, "an AppImage's usr/bin without UpdateNix is no Velopack copy");
    put(image / "UpdateNix", "");
    expect(copy_of(image) == Copy::installed && copy_of(image / "") == Copy::installed,
           "with UpdateNix and sq.version it is an installed copy, its files in the user's data folder");
    fs::remove(image / "sq.version");
    expect(copy_of(image) == Copy::plain, "and without sq.version it is not");
    fs::remove_all(image.parent_path().parent_path());
    fs::remove_all(root);
    fs::remove_all(named.parent_path());
}

void test_where_the_files_go() {
    const fs::path root = fresh("disruptor-user-folder-test-where");
    const fs::path local = root / "local";
    const fs::path plain = root / "unzipped";
    fs::create_directories(plain);
    expect(folder_for(plain, {}, local) == plain, "a plain copy keeps the files with the program");
#ifndef _WIN32
    put(plain / ".portable", "");
    expect(folder_for(plain, {}, local) == plain / "data", "the Linux archive keeps progress apart from its program files");
    fs::create_directories(root / "releases/v2");
    fs::create_directory_symlink(root / "releases/v2", root / "current-link");
    expect(ensure_directory(plain, root / "current-link/../data") == root / "releases/data",
           "the parent of a linked directory belongs to its target");
    fs::create_directory_symlink(root / "missing", root / "dangling");
    expect(throws([&] { ensure_directory(plain, root / "dangling/../data"); }), "a broken link cannot redirect a profile");
#endif
    const fs::path program = velopack(root / "install", false);
    expect(throws([&] { ensure_directory(program, program / "data"); }) && !fs::exists(program / "data"),
           "a profile in a replaceable program folder is refused before writing");
#ifdef _WIN32
    put(program / "Input/notes.txt", "keep");
    if (fs::exists(program / "input"))
        expect(throws([&] { require_no_installed_inputs(program); }), "the input guard follows the volume's case rules");
    fs::remove(program / "Input/notes.txt");
    fs::remove(program / "Input");
#endif
    put(program / "input/discs/SLUS-00224/disc.bin", "retained");
    expect(throws([&] { require_no_installed_inputs(program); }), "an update keeps an imported BIN even without its CUE");
#ifndef _WIN32
    fs::create_directory_symlink(plain, program / "external");
    fs::create_directory_symlink(program / "external", root / "through-install");
    expect(throws([&] { ensure_directory(program, root / "through-install/profile"); }),
           "a link inside the installation cannot be part of a profile path even when its target is outside");
    const auto pending = root / "pending-profile";
    require_update_safe_folder(program, pending);
    fs::create_directory_symlink(program, pending);
    expect(throws([&] { require_update_safe_folder(program, fs::canonical(pending)); }),
           "the final check catches an alias created after the initial profile check");
#endif
    expect(folder_for(program, {}, local) == local / kInstalledName, "an installed copy keeps them in local application data");
    expect(throws([&] { folder_for(program, {}, {}); }), "and stops when there is no such folder, never falling back into current");
    put(root / "install" / ".portable", "");
    expect(folder_for(program, {}, local) == root / "install" / "data", "a portable copy keeps them beside current");
    expect(folder_for(program / "", {}, local) == root / "install" / "data",
           "and a trailing separator does not put them inside current");
    const fs::path chosen = root / "chosen";
    expect(folder_for(plain, chosen, local) == chosen && folder_for(program, chosen, local) == chosen,
           "a chosen folder wins over the rule");
    expect(throws([&] { folder_for(plain, "relative", local); }), "a chosen folder must be a whole path");
    fs::remove_all(root);
}

void test_seeding() {
    const fs::path root = fresh("disruptor-user-folder-test-seed");
    const fs::path program = root / "program";
    const fs::path user = root / "user";
    put(program / "settings.toml", "an older release's settings");
    put(program / "keybinds.ini", "shipped keys");
    fs::create_directories(user);
    seed(program, user);
    expect(!fs::exists(user / "settings.toml") && read(user / "keybinds.ini") == "shipped keys",
           "a new folder gets the key bindings, and no settings: the game's table holds their defaults");
    put(user / "keybinds.ini", "the player's keys");
    seed(program, user);
    expect(read(user / "keybinds.ini") == "the player's keys", "the player's own file is never replaced");
    fs::remove(user / "keybinds.ini");
    seed(program, user);
    expect(read(user / "keybinds.ini") == "shipped keys", "a missing one is given again");
    seed(program, program);
    expect(read(program / "keybinds.ini") == "shipped keys", "a copy whose files are its program folder is left alone");
    fs::remove(program / "keybinds.ini");
    fs::remove(user / "keybinds.ini");
    seed(program, user);
    expect(!fs::exists(user / "keybinds.ini"), "a default the program does not ship is not made up");
    bool partial = false;
    for (const auto& entry : fs::directory_iterator(user)) partial |= entry.path().filename().string().find(".partial") != std::string::npos;
    expect(!partial, "no half-made copy is left behind");
#ifdef _WIN32
    put(program / "keybinds.ini", "shipped keys");
    HANDLE held = CreateFileW((program / "keybinds.ini").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    const bool stopped = throws([&] { seed(program, user); });
    if (held != INVALID_HANDLE_VALUE) CloseHandle(held);
    expect(held != INVALID_HANDLE_VALUE && stopped && !fs::exists(user / "keybinds.ini"),
           "a shipped default that cannot be read stops the start instead of being skipped");
#endif
    fs::remove_all(root);
}

void test_moving_out() {
    const fs::path root = fresh("disruptor-user-folder-test-move");
    const fs::path program = root / "Games" / "current";
    const fs::path sibling = root / "Games" / "current2";
    fs::create_directories(program);
    fs::create_directories(sibling);
    const fs::path user = root / "user";
    expect(moved_out(program / "saves", program, user) == user / "saves", "a folder in the program folder moves to the user's");
    expect(moved_out(program / "saves" / "German", program, user) == user / "saves" / "German", "and one deeper in it");
    expect(moved_out(program, program, user) == user && moved_out(program / "", program, user) == user,
           "the program folder itself becomes the user's");
    expect(moved_out(root / "elsewhere" / "saves", program, user) == root / "elsewhere" / "saves",
           "a folder elsewhere stays where it is");
    expect(moved_out(sibling / "saves", program, user) == sibling / "saves",
           "a folder whose name only begins like the program's is elsewhere");
    expect(moved_out(program / ".." / "current" / "saves", program, user) == user / "saves", "a roundabout spelling is seen through");
#ifdef _WIN32
    std::wstring upper = (program / "saves").wstring();
    for (wchar_t& letter : upper) letter = static_cast<wchar_t>(towupper(letter));
    expect(moved_out(upper, program, user) == user / "SAVES", "on Windows a spelling in another case is the same folder");
#endif
    fs::remove_all(root);
}

void test_prepared_folder() {
    const fs::path root = fresh("disruptor-user-folder-test-prepared");
    expect(in_user_folder("disruptor-mouse-aim.log") == "disruptor-mouse-aim.log" && own_or_shipped("mouse-aim.ini") == "mouse-aim.ini",
           "before a folder is prepared a name stays alone");
    const fs::path program = root / "program";
    put(program / "keybinds.ini", "shipped keys");
    put(program / "mouse-aim.ini", "shipped tuning");
    const fs::path user = root / "files of the player";
    choose(user.string().c_str());
    expect(prepare(program) == user && fs::is_directory(user), "PSX_USER_DIR names the folder, and it is made");
    expect(read(user / "keybinds.ini") == "shipped keys", "and given the shipped key bindings");
    expect(in_user_folder("disruptor-mouse-aim.log") == user / "disruptor-mouse-aim.log", "a log goes into it");
    expect(own_or_shipped("mouse-aim.ini") == program / "mouse-aim.ini", "the shipped tuning is read while the player has none");
    put(user / "mouse-aim.ini", "the player's tuning");
    expect(own_or_shipped("mouse-aim.ini") == user / "mouse-aim.ini", "and the player's own once there is one");
    choose("relative folder");
    expect(throws([&] { prepare(program); }), "a relative PSX_USER_DIR stops the start");
    choose(nullptr);
    fs::remove_all(root);
}

void test_moved_portable_profile() {
    const fs::path root = fresh("disruptor-user-folder-test-portable");
    const fs::path original = root / "original";
    const fs::path program = velopack(original, true);
    put(program / "keybinds.ini", "shipped keys");
    const fs::path data = original / "data";
    expect(prepare(program) == data && read(data / "keybinds.ini") == "shipped keys",
           "a fresh portable copy prepares its sibling data folder");
    put(data / "keybinds.ini", "player keys");
    put(data / "saves" / "saved", "player progress");
    const fs::path moved = root / "moved copy";
    fs::rename(original, moved);
    const fs::path moved_program = moved / "current";
    const fs::path moved_data = moved / "data";
    expect(prepare(moved_program) == moved_data && read(moved_data / "keybinds.ini") == "player keys" &&
               read(moved_data / "saves" / "saved") == "player progress",
           "moving a portable copy preserves its files and resolves the new data folder");
    expect(moved_out(moved_program / "saves" / "new", moved_program, moved_data) == moved_data / "saves" / "new",
           "new writable paths are still redirected after moving");
    expect(throws([&] { ensure_directory(moved_program, moved_program / "unsafe"); }) && !fs::exists(moved_program / "unsafe"),
           "a moved copy still refuses data inside its replaceable program folder");
    fs::create_directory(moved_program / "input");
    require_no_installed_inputs(moved_program);
    put(moved_program / "input" / "notes.txt", "keep me");
    expect(throws([&] { require_no_installed_inputs(moved_program); }) && read(moved_program / "input" / "notes.txt") == "keep me",
           "the update guard still protects existing input data");
    std::error_code failed;
    expect(psx_file_equivalent(moved_program, moved_program / ".", failed) && !failed,
           "the same directory compares equal through another spelling");
    expect(!psx_file_equivalent(moved_program, moved_data, failed) && !failed,
           "distinct existing directories are not equivalent and do not produce an error");
    const fs::path missing = moved / "missing";
    expect(!psx_file_equivalent(missing, missing, failed) && failed && throws([&] { psx_file_equivalent(missing, missing); }),
           "genuine file lookup failures are not reported as successful comparisons");
    fs::remove_all(root);
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--prepare-profile") {
        try {
            ensure_directory(fs::current_path(), {});
            return 0;
        } catch (const std::exception& error) {
            std::cerr << error.what() << '\n';
            return 1;
        }
    }
    test_kinds_of_copy();
    test_where_the_files_go();
    test_seeding();
    test_moving_out();
    test_prepared_folder();
    test_moved_portable_profile();
    if (g_failures == 0) std::cout << "User folder tests passed\n";
    return g_failures == 0 ? 0 : 1;
}
