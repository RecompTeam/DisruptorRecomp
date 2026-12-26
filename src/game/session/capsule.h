#ifndef DISRUPTOR_CAPSULE_H
#define DISRUPTOR_CAPSULE_H

#include <stdint.h>

#ifdef __cplusplus
#include "game/input/sticks.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace disruptor::capsule {

enum class MenuSound : uint8_t { quiet, move, accept, back };
// Bit 2 is the existing DCAPSUL7 return sound. Earlier recordings leave bit 6 clear.
enum class TitleSound : uint8_t { quiet = 0, back = 4, move = 64 };

struct PauseTick {
    uint8_t cursor = 0;
    bool states = false, pointed = false, offered = false;
    MenuSound sound = MenuSound::quiet;
};

struct SlotView {
    uint8_t selected = 0;  // 1 to 11, zero while closed
    uint8_t question = 0;
    bool yes = false, ready = false, restricted = false;
    uint16_t occupied = 0;
};

struct HostFrame {
    bool recorded = false, god_mode = false, hidden = false;
    TitleSound title = TitleSound::quiet;
    std::optional<PauseTick> pause;
    SlotView slots;
    bool options = false, terminal = false, keep_weapon = false;
};

std::optional<PauseTick> replay_pause();
MenuSound pause_sound(PauseTick tick);
const HostFrame *played_host();
HostFrame *recording_host();

inline TitleSound title_sound(TitleSound requested) {
    if (const HostFrame *frame = played_host()) requested = frame->title;
    if (HostFrame *frame = recording_host()) frame->title = requested;
    return requested;
}

bool keep_weapon_on_pickup(bool requested);
bool hide_pause(bool live);
void note_slots(SlotView view);
SlotView replay_slots();
void note_options(bool visible);
bool replay_options();

/* What went into the game at one VBlank, and what its memory was then. */
struct Frame {
    uint16_t pad[2] = {0xFFFF, 0xFFFF}; /* active low, as the game reads them */
    uint32_t byte_at = 0;               /* a byte a module wrote into the game this frame, 0 for none */
    uint8_t byte = 0;
    uint32_t byte2_at = 0;              /* a second write, e.g. weapon selection alongside mouse yaw */
    uint8_t byte2 = 0;
    float pitch = 0.0f;                 /* the vertical look at the VBlank, which lives outside the game */
    float late_pitch = 0.0f;            /* and at the renderer's entry, where the mouse is read again */
    uint8_t list = 0;                   /* the list a key showed: 1 the weapons', 2 the psionics' */
    uint64_t memory = 0;                /* 0 for a frame no recording saw: a scripted walk's */
    float residual = 0.0f;              /* the part of a game step smooth aim turned the picture by */
    uint32_t captures = 0;              /* game frames handed to the presenter since the recording began */
    sticks::Movement movement;
    HostFrame host;

    void note_byte(uint32_t address, uint8_t value) {
        if (byte_at == 0u || byte_at == address) {
            byte_at = address;
            byte = value;
        } else {
            byte2_at = address;
            byte2 = value;
        }
    }
};

/* first_cycle: the emulated clock at the first frame's VBlank, which places every later one. */
std::string encode(const std::vector<Frame> &frames, uint64_t first_cycle);
bool decode(std::string_view bytes, std::vector<Frame> &frames, uint64_t &first_cycle);

/* A picture that reached the screen while recording: its number, the later of the two game frames it is placed between,
 * named by the VBlank since the recording's first in which the game presented it, its place between them (kind 1) or a
 * game frame's own swap (kind 0), the window's size, the host's microseconds since the recording began right before its swap. */
struct Shown {
    uint32_t sequence = 0, frame = 0;
    float alpha = 1.0f;
    uint16_t width = 0, height = 0;
    uint8_t kind = 0;
    uint64_t micros = 0;
    uint32_t previous_plus_one = 0;
};
inline constexpr const char *kShownFile = "presented.csv", *kMarksFile = "marks.csv";
std::string shown_list(const std::vector<Shown> &pictures);
/* Refused unless every line is whole and the pictures come in order. A list from before the times is read with every time 0. */
bool shown_decode(std::string_view text, std::vector<Shown> &pictures);

/* Ctrl+F11 while recording: the frame it came in and the picture of the screen kept for it, -1 until that is taken. */
struct Mark {
    uint32_t frame = 0;
    int64_t picture = -1;
    uint32_t width = 0, height = 0;
};
std::string marks_list(const std::vector<Mark> &marks);
std::string mark_name(uint32_t number);

/* What a replay's memory says of it. Frames whose recording holds no memory are a script's, not compared. In step: the
 * recording's memory was seen within kInStep frames of the last compared one. */
inline constexpr size_t kInStep = 60;
struct Verdict {
    size_t compared = 0, same = 0, last_same = 0, longest_apart = 0, scripted = 0;
    bool in_step = false;
};
Verdict judge(const std::vector<Frame> &recorded, const std::vector<uint64_t> &seen);
uint64_t digest(const uint8_t *bytes, size_t size);
/* A 24-bit bottom-up BMP of `width` by `height` from rows of RGB. */
std::string bitmap(const std::vector<uint8_t> &rgb, uint32_t width, uint32_t height);

/* What an F12 press asks for. With Ctrl a recording starts or ends. Without it the newest capsule's state is loaded, or a recording that
 * runs is ended: loading would end it anyway. A held key's repeats and Shift without Ctrl, once a save state key, ask for nothing. */
enum class Press { kNothing, kRecord, kLoad };
Press press(bool repeat, bool ctrl, bool shift, bool recording);

/* A capsule kept on disk, as a list shows it. */
struct Stored {
    std::string name;    /* its folder under capsules/: the second its recording began, with "-2" and on for more in that second */
    int64_t began = 0;   /* that second of the Unix epoch */
    uint32_t frames = 0; /* its length in VBlanks, 0 when the recording was never finished */
    uint32_t pictures = 0; /* its preview pictures, numbered from 0 without a gap */
    int64_t revised = 0; /* when the last of them was written, in the file system's own count: it is replaced past the eightieth */
};
bool stored_name(std::string_view name, int64_t &began);
/* The length a capsule.toml states, 0 when it states none. */
uint32_t stored_frames(std::string_view about);
/* The display aspect a capsule.toml states its recording was shown at: false, and nothing set, when it states none whole. */
bool stored_aspect(std::string_view about, uint32_t &numerator, uint32_t &denominator);
/* No tag denotes a legacy recording; an invalid tag is present but empty. */
std::optional<std::string> stored_language(std::string_view about);
/* A length in whole seconds, rounded, at sixty VBlanks a second. */
uint32_t stored_seconds(uint32_t frames);
/* The capsules under `all`, the newest first. */
std::vector<Stored> stored(const std::filesystem::path &all);
/* The newest capsule whose recording was finished, or nothing. */
std::string newest(const std::vector<Stored> &kept);
/* The vertical look a capsule begins with: false unless its note and its input are whole and of one length. */
inline constexpr uintmax_t kInputBytes = 2u << 20;
bool begins(const std::filesystem::path &folder, float &pitch);
/* Removes one capsule's folder. A name that is no capsule's is refused, so nothing else under `all` or outside it can be named. */
bool discard(const std::filesystem::path &all, std::string_view name);
/* A recording keeps a small picture of the screen every half second from its first second on, eighty at most: past that the last is replaced. */
inline constexpr uint32_t kPreviewWidth = 240, kPreviewFirst = 60, kPreviewEvery = 30, kPreviewMost = 80;
bool preview_due(size_t frame);
uint32_t preview_slot(uint32_t taken);
std::string preview_name(uint32_t number);
/* A picture's file, a binary PPM, from rows of RGB top down, and back: refused unless it is that and whole. */
std::string preview(const uint8_t *rgb, uint32_t width, uint32_t height);
bool preview_decode(std::string_view file, uint32_t &width, uint32_t &height, std::string_view &rgb);
/* A picture's file as bytes, empty unless it is a regular file of at most kPreviewBytes. */
inline constexpr uintmax_t kPreviewBytes = 8u << 20;
std::string preview_read(const std::filesystem::path &file);
/* A folder as a file URL, for the host to open. */
std::string folder_url(const std::filesystem::path &folder);
/* Where this session keeps its capsules, and the name of the one it is recording now, or none. */
std::filesystem::path home();
std::string recording();
/* The memory of a recording's first frames by page, so a replay apart at once can say where. */
inline constexpr size_t kPageBytes = 4096, kPagedFrames = 4;
inline constexpr const char *kPagesFile = "pages.bin";
std::vector<uint64_t> page_digests(const uint8_t *bytes, size_t size);
std::string pages_encode(const std::vector<std::vector<uint64_t>> &frames);
/* Refused unless each frame holds `pages_per_frame` pages, the session's RAM: no report can name a page it does not have. */
bool pages_decode(std::string_view file, size_t pages_per_frame, std::vector<std::vector<uint64_t>> &frames);
/* The pages whose digests differ, a page only one side has included. */
std::vector<size_t> pages_apart(const std::vector<uint64_t> &recorded, const std::vector<uint64_t> &seen);
/* Asks for a capsule's state to be loaded into the running game, which then stands where the recording began: false when refused. */
bool load(std::string_view name);

}  /* namespace disruptor::capsule */

extern "C" {
#endif

/* Once per VBlank, before the pads are sampled: a recording takes what the last VBlank left in them and the game's memory now. */
void disruptor_capsule_before_input(void);
/* Once per VBlank, after the pads are sampled: a replay puts the recorded frame in their place. */
void disruptor_capsule_after_input(void);
void disruptor_capsule_note_byte(uint32_t address, uint8_t value);
void disruptor_capsule_note_list(uint8_t list);
void disruptor_capsule_note_residual(double yaw);
/* At the renderer's entry, before the mouse is read again: the look the VBlank left. */
void disruptor_capsule_note_early_pitch(double pitch);
/* In a replay: the look its recording drew this frame with, 1 when it has one. */
int disruptor_capsule_replay_late_pitch(double *pitch);
/* In a replay: the turn's remainder its recording had at this frame, 1 when it set one. */
int disruptor_capsule_replay_residual(double *yaw);
/* Ctrl+F11 while recording keeps this frame and a full picture of the screen: 1 when the key was the capsule's. */
int disruptor_capsule_mark(int repeat);
/* The frontend calls this when a save state has been loaded, before the game runs on. */
void disruptor_capsule_state_loaded(void);
/* A word to show for a second when a recording starts, ends or is refused, or null. A visible overlay holds the in-between frames off, so it is not shown longer. */
const char *disruptor_capsule_notice(void);
/* Ctrl+F12: the first press saves a state into a new folder under capsules/ and records from there, the second ends it. */
void disruptor_capsule_toggle(void);
/* F12 went down, a repeat of a held key included: it is the capsule's and never a save state key, see Press. */
void disruptor_capsule_key(int repeat, int ctrl, int shift);
/* Nonzero while the frontend's save state folder is a capsule's: its own keys would save and load there. */
int disruptor_capsule_holds_states(void);
/* Nonzero while a recording runs or starts, or a replay plays: the screen's picture is the recording's then. */
int disruptor_capsule_recording(void);
int disruptor_capsule_replaying_as_shown(void);

#ifdef __cplusplus
}  /* extern "C" */
#endif

#endif  /* DISRUPTOR_CAPSULE_H */
