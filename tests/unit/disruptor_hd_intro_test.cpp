#include "game/render/hd_intro.h"
#include "game/settings/user_folder.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

namespace fs = std::filesystem;
using disruptor::hd_intro::StillScreens;

int failures = 0;
void expect(bool condition, const char *message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}

struct TemporaryPack {
    fs::path path = fs::temp_directory_path() / ("disruptor-hd-intro-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

    TemporaryPack() { fs::create_directory(path); }
    ~TemporaryPack() {
        std::error_code ignored;
        fs::remove(path / "0.png", ignored);
        fs::remove(path / "1.png", ignored);
        fs::remove(path, ignored);
    }
};

} // namespace

namespace disruptor::user_folder {
fs::path in_user_folder(const fs::path &name) { return name; }
}

int main(int argc, char **argv) {
    if (argc != 2) return 1;
    const fs::path fixtures = argv[1];
    TemporaryPack pack;
    StillScreens screens(pack.path);
    PsxHdIntroFrame image{};
    screens.note_frame(0, 0);
    expect(!screens.frame(image) && !image.pixels, "missing optional image keeps the native frame");
    screens.clear();
    fs::copy_file(fixtures / "valid.png", pack.path / "0.png");
    screens.note_frame(0, 0);
    expect(screens.frame(image) && image.width == 320 && image.height == 240, "the full external 4:3 image decodes");
    if (image.pixels) {
        expect(image.pixels[0] == 0xFFC86432u && image.pixels[1] == 0xFF643219u && image.pixels[2] == 0xFF000000u,
               "the original RGB levels and transparent pixels are composited over black");
    }
    screens.note_frame(0, 32);
    expect(screens.frame(image), "the shaded image is ready");
    if (image.pixels) {
        expect(image.pixels[0] == 0xFFA84412u && image.pixels[1] == 0xFF441200u && image.pixels[2] == 0xFF000000u,
               "all three channels fade at the supplied image resolution and clamp at black");
        const uint32_t *cached = image.pixels;
        expect(screens.frame(image) && image.pixels == cached && image.pixels[0] == 0xFFA84412u,
               "the repeated frame keeps its same pixels and stable view");
    }
    screens.note_frame(0, 255);
    expect(screens.frame(image) && image.pixels && image.pixels[0] == 0xFF000000u, "the final fade reaches black");
    screens.note_frame(0, 0);
    expect(screens.frame(image) && image.pixels && image.pixels[0] == 0xFFC86432u, "the full image remains intact");
    {
        std::ofstream file(pack.path / "1.png", std::ios::binary);
        file << "invalid PNG";
    }
    screens.note_frame(1, 0);
    expect(!screens.frame(image) && !image.pixels, "a corrupt next image cannot leave the previous still active");
    screens.note_frame(2, 0);
    expect(!screens.frame(image), "a missing second replacement also keeps the native frame");
    for (const char *name : {"too-small.png", "wrong-aspect.png", "too-large.png"}) {
        screens.clear();
        fs::copy_file(fixtures / name, pack.path / "1.png", fs::copy_options::overwrite_existing);
        screens.note_frame(1, 0);
        expect(!screens.frame(image) && !image.pixels, name);
    }
    screens.note_frame(0, 0);
    expect(screens.frame(image), "returning to a valid slot loads it again");
    screens.note_frame(3, 0);
    expect(!screens.frame(image), "the fourth slot is outside the intro path");
    screens.note_frame(0, 0);
    screens.clear();
    expect(!screens.frame(image), "leaving the intro discards the loaded image");
    if (failures) return 1;
    std::cout << "HD intro stills: PASS\n";
    return 0;
}
