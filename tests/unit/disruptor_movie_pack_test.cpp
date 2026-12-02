#include "game/movies/codec_library.h"
#include "game/movies/pack.h"
#include "game/movies/playback.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {
namespace fs = std::filesystem;
using namespace disruptor::movies;
int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}

struct Temporary {
    fs::path path = fs::temp_directory_path() / ("disruptor-movie-pack-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temporary() { fs::create_directory(path); }
    ~Temporary() { std::error_code error; fs::remove_all(path, error); }
};

std::string document(std::string_view version, std::string_view content, std::string_view codec = "av1") {
    return "schema = 1\nversion = \"" + std::string(version) + "\"\n[[asset]]\nkind = \"movie\"\nid = 3\n"
        "language = \"English\"\nwidth = 640\nheight = 360\nfps = 30\nframes = 24\nfirst_frame = 2\ncodec = \"" +
        std::string(codec) + "\"\nbytes = " + std::to_string(content.size()) + "\nsha256 = \"" + hash_bytes(content) + "\"\n";
}

void reject(std::string text, const char* message) {
    bool rejected = false;
    try { (void)parse_manifest(text); }
    catch (const std::exception&) { rejected = true; }
    expect(rejected, message);
}

void prepare(const fs::path& root, const Manifest& manifest, std::string_view content) {
    require_directory(root / "downloads");
    const auto stage = root / "downloads" / manifest.digest;
    require_directory(stage);
    write_atomic(stage / manifest.assets.front().filename(), content);
    publish(root, stage, manifest);
}

bool picture_matches(const Manifest& manifest, unsigned id, std::string_view language, uint32_t native,
                     std::string_view source, uint32_t frame) {
    const auto picture = manifest.movie_picture(id, language, native);
    return picture && picture->asset->language == source && picture->frame == frame;
}

void shared_timeline_test() {
    Manifest manifest = parse_manifest(document("1.0.0", "synthetic movie bytes"));
    expect(picture_matches(manifest, 3, "English", 2, "English", 2), "a partial exact-language asset still plays");
    expect(!manifest.movie_picture(3, "German", 2), "a partial US asset is not assumed to match PAL");
    auto& english = manifest.assets.front();
    english.first_frame = 1;
    english.video.frames = 3681;
    expect(picture_matches(manifest, 3, "Japanese", 3681, "English", 3681), "Japanese uses the identical US frame sequence");
    for (const char* language : {"French", "German"}) {
        expect(picture_matches(manifest, 3, language, 1, "English", 1), "PAL starts with the shared first picture");
        expect(picture_matches(manifest, 3, language, 2501, "English", 2998), "PAL uses source cadence without accumulating NTSC frame drift");
        expect(picture_matches(manifest, 3, language, 3070, "English", 3680), "PAL uses its own last native frame number");
        expect(!manifest.movie_picture(3, language, 0) && !manifest.movie_picture(3, language, 3071),
            "PAL requests outside the verified source sequence use native pictures");
    }
    expect(!manifest.movie_picture(3, "Unknown", 1), "an unknown language cannot select shared pictures");
    english.video.fps = 25;
    expect(!manifest.movie_picture(3, "German", 1), "an incompatible frame rate cannot select shared pictures");
    english.video.fps = 30;
    english.id = 0;
    english.video.frames = 361;
    expect(picture_matches(manifest, 0, "German", 361, "English", 361), "the title movie shares its native frame numbers across regions");
    english.id = 14;
    english.video.frames = 761;
    expect(picture_matches(manifest, 14, "French", 1, "English", 1) &&
        picture_matches(manifest, 14, "French", 4, "English", 3), "a PAL clip with an earlier picture phase clamps its beginning");
    english.id = 15;
    english.video.frames = 765;
    expect(picture_matches(manifest, 15, "German", 643, "English", 765), "a longer PAL fade holds the last matching US picture");
    english.id = 3;
    english.video.frames = 3681;
    Asset german = english;
    german.language = "German";
    german.video.fps = 25;
    german.video.frames = 3070;
    manifest.assets.push_back(german);
    expect(picture_matches(manifest, 3, "German", 2501, "German", 2501), "a language-specific video takes priority over the shared timeline");
    manifest.assets.back().video.frames = 10;
    expect(!manifest.movie_picture(3, "German", 20), "a partial localized video falls back to its native picture outside its interval");

    Asset intro = german;
    intro.kind = Kind::intro;
    intro.id = 0;
    intro.language = "English";
    manifest.assets.push_back(intro);
    for (const char* language : {"French", "German", "Japanese"}) {
        const auto* picture = manifest.intro_picture(0, language);
        expect(picture && picture->language == "English", "the original US intro artwork is shared by the language overlay");
    }
    expect(!manifest.intro_picture(0, "Unknown"), "unknown languages do not select a shared intro");
    intro.language = "all";
    manifest.assets.push_back(intro);
    expect(manifest.intro_picture(0, "French") == &manifest.assets.back(), "an explicitly shared intro takes priority");
    intro.language = "German";
    manifest.assets.push_back(intro);
    expect(manifest.intro_picture(0, "German") == &manifest.assets.back(), "a localized intro takes priority");
}

void pack_test() {
    Temporary temporary;
    const auto root = temporary.path;
    const std::string content = "synthetic movie bytes";
    const Manifest first = parse_manifest(document("1.0.0", content));
    expect(first.bytes == content.size() && first.assets.size() == 1, "manifest records the exact download size");
    expect(first.find(Kind::movie, 3, "English") && !first.find(Kind::movie, 3, "French"), "locale matching is exact");
    shared_timeline_test();
    reject(document("../escape", content), "version cannot select a path");
    reject(document("1.0.0", content, "unknown"), "unsupported codec is rejected");
    auto malformed = document("1.0.0", content);
    malformed.replace(malformed.find("width = 640"), 11, "width = 99999");
    reject(malformed, "excessive picture dimensions are rejected");
    malformed = first.document + first.document.substr(first.document.find("[[asset]]"));
    reject(malformed, "duplicate movie mapping is rejected");
    prepare(root, first, content);
    const auto old = installed(root);
    expect(old && old->complete && old->manifest.version == "1.0.0", "verified pack activates as a complete generation");
    if (!old) return;
    const Manifest second = parse_manifest(document("2.0.0", "different movie bytes"));
    const auto stage = root / "downloads" / second.digest;
    require_directory(stage);
    write_atomic(stage / second.assets.front().filename(), "different movie bytes");
    const std::atomic_bool paused{true};
    expect(!publish(root, stage, second, &paused) && installed(root)->manifest.version == "1.0.0",
        "a stopped verification does not activate its staging folder");
    expect(!activate_verified(root, first, &paused), "a cancelled repair cannot reactivate an existing generation");
    bool removal_refused = false;
    {
        PackLock playing(root / ".playback.lock", false);
        expect(bool(playing), "game takes a shared pack lease");
        prepare(root, second, "different movie bytes");
        prune_old_packs(root);
        expect(fs::exists(old->directory), "an update never deletes a pack a game can be reading");
        try { remove_packs(root, false); }
        catch (const std::exception&) { removal_refused = true; }
        expect(removal_refused, "removal is refused while a game holds the pack");
    }
    prune_old_packs(root);
    expect(!fs::exists(old->directory), "the unused previous pack is reclaimed");
    const auto active = installed(root);
    expect(active && active->manifest.version == "2.0.0", "new generation is active");
    if (active) {
        write_atomic(active->directory / second.assets.front().filename(), "wrong bytes");
        expect(!installed(root)->complete, "a missing or wrong-sized file marks the pack for repair");
    }
    write_atomic(root / "other-user-file", "untouched");
    remove_packs(root, false);
    expect(!installed(root) && read_small(root / "other-user-file") == "untouched", "removal only touches HD pack files");
    write_atomic(root / "active", "../other-user-file");
    expect(!installed(root), "invalid activation pointer cannot select an outside directory");
    const auto linked = root / "linked-partial";
    fs::create_hard_link(root / "other-user-file", linked);
    expect(!plain_file(linked), "a file with multiple links is not an accepted download file");
    bool refused = false;
    try { SafeOutput output(linked, 9); }
    catch (const std::exception&) { refused = true; }
    expect(refused, "the opened download descriptor rejects multiple links");
}

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::shared_ptr<const MovieFrame> wait_frame(Playback& playback, uint32_t index) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(4);
    while (std::chrono::steady_clock::now() < until) {
        if (auto frame = playback.frame(); frame && frame->index == index) return frame;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return {};
}

void codec_test(const HdDecoderApi& api, const fs::path& file, uint32_t codec, std::string_view name) {
    const HdDecoderInfo info{640, 360, 24, 30, codec};
    std::unique_ptr<HdDecoder, decltype(api.close)> decoder(api.open(utf8(file).c_str(), &info), api.close);
    expect(bool(decoder), "real video decoder accepts the matching MP4 metadata");
    if (!decoder) return;
    std::vector<uint32_t> first(640 * 360), middle(first.size()), last(first.size()), sought(first.size());
    expect(api.read(decoder.get(), 0, first.data(), first.size()) != 0, "first video frame decodes");
    expect(api.read(decoder.get(), 8, middle.data(), middle.size()) != 0, "the requested middle frame decodes");
    expect(api.read(decoder.get(), 23, last.data(), last.size()) != 0, "last frame drains correctly");
    expect(first != middle && middle != last, "the decoder follows the changing source video");
    std::ifstream reference(file.parent_path() / "reference-rgb.txt");
    std::string expected_codec;
    unsigned frame_number, x, y, red, green, blue;
    std::array<unsigned, 3> samples{};
    std::array<uint64_t, 3> differences{};
    while (reference >> expected_codec >> frame_number >> x >> y >> red >> green >> blue) {
        if (expected_codec != name) continue;
        if (x >= 640 || y >= 360 || (frame_number != 0 && frame_number != 8 && frame_number != 23)) break;
        const auto& image = frame_number == 0 ? first : frame_number == 8 ? middle : last;
        const size_t which = frame_number == 0 ? 0 : frame_number == 8 ? 1 : 2;
        const uint32_t pixel = image[y * 640 + x];
        differences[which] += std::abs(static_cast<int>((pixel >> 16) & 255) - static_cast<int>(red));
        differences[which] += std::abs(static_cast<int>((pixel >> 8) & 255) - static_cast<int>(green));
        differences[which] += std::abs(static_cast<int>(pixel & 255) - static_cast<int>(blue));
        samples[which] += 3;
    }
    for (size_t which = 0; which < samples.size(); ++which)
        expect(samples[which] == 210 && differences[which] <= uint64_t{samples[which]} * 3,
            "each decoded RGB frame agrees with its independent reference");
    expect(api.read(decoder.get(), 0, sought.data(), sought.size()) && sought == first, "backward seek returns the exact first frame");
    expect(api.read(decoder.get(), 8, sought.data(), sought.size()) && sought == middle, "seeking returns the same middle frame");
    expect(!api.read(decoder.get(), 24, sought.data(), sought.size()), "read past the last frame is refused");
    HdDecoderInfo wrong = info;
    ++wrong.frames;
    expect(!api.open(utf8(file).c_str(), &wrong), "decoder rejects incompatible frame counts");
    decoder.reset();

    Temporary temporary;
    const auto bytes = read_small(file, 1024 * 1024);
    const auto manifest = parse_manifest(document("1.0.0", bytes, name));
    const auto& asset = manifest.assets.front();
    fs::copy_file(file, temporary.path / asset.filename());
    Playback playback(api, temporary.path);
    playback.request(asset, 2);
    const auto frame = wait_frame(playback, 0);
    expect(frame && frame->width == 640 && frame->height == 480 && frame->picture_y == 60 &&
        frame->picture_height == 360, "native movie aspect ratio is preserved inside a 4:3 canvas");
    if (frame) {
        expect(frame->pixels.front() == 0xff000000u && frame->pixels.back() == 0xff000000u, "letterbox bars are black");
        expect(std::equal(first.begin(), first.end(), frame->pixels.begin() + 60 * 640), "the active picture is unchanged");
    }
    playback.request(asset, 10);
    expect(wait_frame(playback, 8) != nullptr, "the worker follows the guest frame number, not a wall clock");
    playback.request(asset, 2);
    expect(wait_frame(playback, 0) != nullptr, "a rewind seeks to the restored frame");
    playback.clear();
    expect(!playback.frame(), "skipping a movie clears its presented frame immediately");
}

void invalid_video_test(const HdDecoderApi& api, const fs::path& fixtures) {
    const HdDecoderInfo info{640, 360, 24, 30, HD_CODEC_H264};
    for (const char* name : {"anamorphic.mp4", "rotated.mp4"}) {
        std::unique_ptr<HdDecoder, decltype(api.close)> decoder(api.open(utf8(fixtures / name).c_str(), &info), api.close);
        expect(!decoder, "non-square pixels and display transforms are refused");
    }
    std::unique_ptr<HdDecoder, decltype(api.close)> decoder(api.open(utf8(fixtures / "vfr.mp4").c_str(), &info), api.close);
    expect(bool(decoder), "the VFR fixture has matching aggregate stream metadata");
    if (decoder) {
        std::vector<uint32_t> pixels(640 * 360);
        expect(api.read(decoder.get(), 0, pixels.data(), pixels.size()) != 0, "the VFR test starts with a valid timestamp");
        expect(!api.read(decoder.get(), 8, pixels.data(), pixels.size()), "a PTS between native frame times is not accepted");
    }
    decoder.reset(api.open(utf8(fixtures / "half-tick.mp4").c_str(), &info));
    expect(bool(decoder), "a canonical half-tick CFR stream opens");
    if (decoder) {
        std::vector<uint32_t> pixels(640 * 360);
        for (uint32_t index = 0; index < info.frames; ++index)
            expect(api.read(decoder.get(), index, pixels.data(), pixels.size()) != 0, "canonical half-up timestamps decode");
    }
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 1) pack_test();
    else if (argc == 3 || argc == 4) {
        CodecLibrary codec(argv[1]);
        if (!codec.api()) return argc == 4 ? 1 : 77;
        codec_test(*codec.api(), fs::path(argv[2]) / "av1.mp4", HD_CODEC_AV1, "av1");
        codec_test(*codec.api(), fs::path(argv[2]) / "h264.mp4", HD_CODEC_H264, "h264");
        invalid_video_test(*codec.api(), argv[2]);
    } else return 1;
    if (!failures) std::cout << "HD movie pack: PASS\n";
    return failures ? 1 : 0;
}
