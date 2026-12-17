#include "view.h"

#include "art.h"
#include "build_version.h"
#include "game_process.h"
#include "platform.h"
#include "icons.h"
#include "game/achievements/account.h"
#include "game/achievements/sound_clip.h"
#include "game/frame/present_rate.h"
#include "update_flow.h"

#include "game/settings/hint_text.h"
#include "game/settings/pad_layout.h"
#include "game/ui/crosshair_draw.h"

#include "imgui.h"
#include "imgui_internal.h"
#include "misc/freetype/imgui_freetype.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_dialog.h>

#include <algorithm>
#include <charconv>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <fstream>
#include <iterator>
#include <random>
#include <span>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace disruptor::launcher {

namespace {

constexpr const char* kProjectPage = "https://github.com/RecompTeam/DisruptorRecomp";
constexpr const char* kReleasesPage = "https://github.com/RecompTeam/DisruptorRecomp/releases";
constexpr const char* kIssuesPage = "https://github.com/RecompTeam/DisruptorRecomp/issues";
constexpr const char* kTeamPage = "https://github.com/RecompTeam";
constexpr const char* kDiscord = "https://discord.gg/hWbFatkXpU";
constexpr const char* kGuidePage = "https://github.com/RecompTeam/DisruptorRecomp/blob/main/docs/PLAYING.md";
constexpr Uint64 kSceneIntervalMs = 12000;
constexpr float kFontSize = 16.0f, kSmallSize = 15.0f;
constexpr const char* kCloseChoice = "Close the launcher when the game starts";
// Inter's thin stems drawn light on dark lose weight in grayscale blending: coverage of the regular face times 1.25.
constexpr float kRegularInk = 1.25f;
constexpr float kSidebarWidth = 216.0f, kCaptionHeight = 40.0f, kCaptionButton = 46.0f, kResizeEdge = 6.0f;

// The game's own colours: its menus are dark green, its logo red.
constexpr unsigned kBackground = 0x0b0f0c, kSurface = 0x121813, kRaised = 0x1a231b, kBorder = 0x263228;
// Text keeps WCAG AA contrast on every panel colour: muted 10.2:1 at worst, faint 5.1:1, red text 5.3:1.
constexpr unsigned kText = 0xe7ede7, kMuted = 0xc8cfc9, kFaint = 0x86948a, kLink = 0x9fd8a6, kRedText = 0xff5a5f;
constexpr unsigned kRed = 0xe3262b, kRedHover = 0xff3a3f, kRedPressed = 0xc41f24;
constexpr unsigned kGreen = 0x6fcf7a, kAmber = 0xe0a43a;
// A group's heading 8.1:1 on the card, a setting's description 7.1:1 below its white name. Fills for hovered and chosen: side bar
// 1.21 and 1.34 to 1, segments 1.19 and 1.86.
constexpr unsigned kHint = 0x9aa69c, kHover = 0x1e2a20, kChosen = 0x243226, kSegmentHover = 0x253128, kSegmentChosen = 0x3d5040;
constexpr int kTriggerReleased = 8000, kTriggerPressed = 16384;
constexpr float kRowWidth = 860.0f, kRowsPadding = 18.0f;

enum Resource { regular_font = 3, semibold_font = 4, extrabold_font = 5, icon_font = 6, players_guide = 8, changelog = 9 };

constexpr std::string_view kPickField = "pick.";
constexpr Page sidebar_pages[] = {Page::display, Page::graphics, Page::audio, Page::controls,
                                  Page::bindings, Page::system, Page::movies, Page::achievements, Page::troubleshooting};
constexpr const char* page_icons[] = {icon::monitor, icon::sparkles, icon::volume_2, icon::gamepad_2,
                                     icon::keyboard, icon::wrench, icon::disc_3, icon::bug, icon::trophy};
constexpr std::array<SDL_DialogFileFilter, 4> image_filters = {{
    {"Disc images (*.cue;*.bin;*.chd;*.iso;*.img)", "cue;bin;chd;iso;img"},
    {"CUE sheets (*.cue)", "cue"},
    {"CHD images (*.chd)", "chd"},
    {"Raw images (*.bin;*.iso;*.img)", "bin;iso;img"},
}};
constexpr std::array<SDL_DialogFileFilter, 1> sound_filters = {{{"WAV sounds (*.wav)", "wav"}}};

ImVec4 rgb(unsigned hex, float alpha = 1.0f) {
    return {static_cast<float>((hex >> 16) & 0xff) / 255.0f, static_cast<float>((hex >> 8) & 0xff) / 255.0f,
            static_cast<float>(hex & 0xff) / 255.0f, alpha};
}

ImU32 colour(unsigned hex, float alpha = 1.0f) { return ImGui::GetColorU32(rgb(hex, alpha)); }

ImVec2 operator+(ImVec2 a, ImVec2 b) { return {a.x + b.x, a.y + b.y}; }
ImVec2 operator-(ImVec2 a, ImVec2 b) { return {a.x - b.x, a.y - b.y}; }

std::string text_of(std::wstring_view text) { return utf8(fs::path(text)); }

// The first line of a message, for a place with room for one.
std::string first_line(std::string_view text) { return std::string(text.substr(0, text.find('\n'))); }

ImTextureID texture_id(SDL_Texture* texture) { return static_cast<ImTextureID>(reinterpret_cast<intptr_t>(texture)); }

ImFont* font_from_resource(int id, const ImFontConfig& config, const ImWchar* ranges = nullptr) {
    const auto bytes = resource_bytes(id);
    if (bytes.empty()) return nullptr;
    return ImGui::GetIO().Fonts->AddFontFromMemoryTTF(const_cast<std::byte*>(bytes.data()), static_cast<int>(bytes.size()),
                                                      kFontSize, &config, ranges);
}

// The system font for the CJK letters of `text`, or none: Korean has its own, kana and Han share Yu Gothic.
const char* far_east_font(std::wstring_view text) {
    bool han = false;
    for (const wchar_t letter : text) {
        const auto code = static_cast<unsigned>(letter);
        if ((code >= 0x1100 && code <= 0x11FF) || (code >= 0x3130 && code <= 0x318F) || (code >= 0xAC00 && code <= 0xD7AF))
            return "malgun.ttf";
        if ((code >= 0x3040 && code <= 0x30FF) || (code >= 0x3400 && code <= 0x9FFF) || (code >= 0xF900 && code <= 0xFAFF)) han = true;
    }
    return han ? "YuGothM.ttc" : nullptr;
}

// A font of the launcher's own, with the icons and then a system font merged in for letters it has none of.
ImFont* load_font(int id, const char* system_file, float ink = 1.0f, std::vector<char>* far_east = nullptr) {
    ImFontConfig own;
    own.FontDataOwnedByAtlas = false;
    own.RasterizerMultiply = ink;
    ImFont* font = font_from_resource(id, own);
    if (!font) return nullptr;
    ImFontConfig merged;
    merged.MergeMode = true;
    merged.FontDataOwnedByAtlas = false;
    merged.GlyphMinAdvanceX = kFontSize;
    merged.GlyphOffset = ImVec2(0.0f, 2.0f);
    static const ImWchar icon_ranges[] = {static_cast<ImWchar>(icon::first), static_cast<ImWchar>(icon::last), 0};
    font_from_resource(icon_font, merged, icon_ranges);
    const char* windows = SDL_getenv("WINDIR");
    const fs::path fallback = fs::path(windows ? windows : "C:\\Windows") / "Fonts" / system_file;
    std::error_code missing;
    if (fs::is_regular_file(fallback, missing)) {
        ImFontConfig system;
        system.MergeMode = true;
        system.RasterizerMultiply = ink;
        const std::u8string name = fallback.u8string();
        ImGui::GetIO().Fonts->AddFontFromFileTTF(reinterpret_cast<const char*>(name.c_str()), kFontSize, &system);
    }
    if (far_east && !far_east->empty()) {
        ImFontConfig letters;
        letters.MergeMode = true;
        letters.FontDataOwnedByAtlas = false;
        letters.RasterizerMultiply = ink;
        ImGui::GetIO().Fonts->AddFontFromMemoryTTF(far_east->data(), static_cast<int>(far_east->size()), kFontSize, &letters);
    }
    return font;
}

void wrapped(std::string_view text) {
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text.data(), text.data() + text.size());
    ImGui::PopTextWrapPos();
}

void muted(std::string_view text, unsigned hex = kMuted) {
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(hex));
    wrapped(text);
    ImGui::PopStyleColor();
}

void tooltip(const char* text) {
    if (text && *text && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", text);
}

const char* state_text(UpdateState state) {
    switch (state) {
    case UpdateState::unavailable: return "Off";
    case UpdateState::idle: return "Not checked yet";
    case UpdateState::checking: return "Checking...";
    case UpdateState::current: return "Up to date";
    case UpdateState::available: return "An update is available";
    case UpdateState::downloading: return "Downloading...";
    case UpdateState::ready: return "Downloaded: press Restart and update";
    case UpdateState::failed: return "Failed";
    }
    return "";
}

std::string version_text(const std::string& version) { return version.empty() ? std::string("-") : "v" + version; }

struct UpdateLook {
    const char* glyph;
    unsigned tint;
    std::string title;
    std::string line;
};

// The home page's update card and the Updates window say the same of a state.
UpdateLook update_look(const UpdateView& update) {
    switch (update.state) {
    case UpdateState::unavailable:
        return {icon::info, kMuted, "This copy updates by hand",
                "It was unzipped rather than installed by the updater\nNew releases are on the Releases page"};
    case UpdateState::idle:
        return {icon::refresh_cw, kMuted, "Updates not checked yet", "Check now, or let the launcher check when it starts"};
    case UpdateState::checking: return {icon::loader_circle, kAmber, "Checking for updates...", "Asking GitHub for the newest release"};
    case UpdateState::current: return {icon::circle_check, kGreen, "You have the newest version", version_text(update.installed)};
    case UpdateState::available:
        return {icon::download, kGreen, "Version " + update.latest + " is available",
                "About " + size_text(update.download_bytes) + " to download" +
                    (update.delta ? ", only what changed\nIf that cannot be applied, the whole release: " + size_text(update.full_bytes)
                                  : "")};
    case UpdateState::downloading: return {icon::download, kAmber, "Downloading version " + update.latest, ""};
    case UpdateState::ready:
        return {icon::circle_check, kGreen, "Version " + update.latest + " is ready to install",
                "Downloaded, each package checked\nThe launcher closes, installs it and opens again"};
    case UpdateState::failed:
        return {icon::circle_alert, kRedText, "The update could not be completed",
                update.error.empty() ? std::string("The launcher's activity, under Details, says why") : "Why: " + first_line(update.error)};
    }
    return {icon::info, kMuted, "", ""};
}

// A slider's format string: the shown value with ImGui's own percent signs doubled.
std::string slider_format(const Option& option, int value) {
    std::string format;
    for (const char letter : text_of(value_text(option, value))) format += letter == '%' ? "%%" : std::string(1, letter);
    return format;
}

void slider_reference_tick(int position, int reference, int low, int high, float scale) {
    if (high <= low || !ImGui::IsItemVisible() || ImGui::TempInputIsActive(ImGui::GetItemID())) return;
    const ImVec2 left = ImGui::GetItemRectMin(), right = ImGui::GetItemRectMax();
    // SliderBehavior insets the grab at both ends and gives an integer position up to one step of width.
    constexpr float grab_padding = 2.0f;
    const float track = right.x - left.x - 2.0f * grab_padding;
    if (track <= 0.0f) return;
    const float half_grab = 0.5f * std::min(track, std::max(track / (high - low + 1), ImGui::GetStyle().GrabMinSize));
    const auto centre = [&](int value) {
        const float ratio = static_cast<float>(std::clamp(value, low, high) - low) / static_cast<float>(high - low);
        return std::lerp(left.x + grab_padding + half_grab, right.x - grab_padding - half_grab, ratio);
    };
    const float width = std::max(1.0f, std::round(scale));
    const float x = std::round(centre(reference) - width * 0.5f), grab = centre(position);
    if (x < grab + half_grab && x + width > grab - half_grab) return;
    const float border = ImGui::GetStyle().FrameBorderSize;
    ImGui::GetWindowDrawList()->AddRectFilled({x, left.y + border}, {x + width, right.y - border}, colour(kFaint));
}

// A bordered panel of the raised colour, as tall as its contents when `height` is 0.
void card_begin(const char* id, float width, float height = 0.0f, float vertical_padding = -1.0f) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, rgb(kSurface));
    const float padding_y = vertical_padding >= 0.0f ? vertical_padding : ImGui::GetFontSize() * 0.9f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ImGui::GetFontSize(), padding_y));
    const ImGuiChildFlags fit = height > 0.0f ? ImGuiChildFlags_None : ImGuiChildFlags_AutoResizeY;
    ImGui::BeginChild(id, ImVec2(width, height),
                      ImGuiChildFlags_Borders | fit | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
}

float toggle_width() { return ImGui::GetFrameHeight() * 0.78f * 1.8f; }

float settings_column(float scale) { return (kRowWidth + 2.0f * kRowsPadding) * scale + ImGui::GetStyle().ScrollbarSize; }

void card_end() {
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void card_label(const char* glyph, const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kMuted));
    ImGui::PushFont(nullptr, kFontSize * 0.8f);
    ImGui::Text("%s  %s", glyph, text);
    ImGui::PopFont();
    ImGui::PopStyleColor();
}

// Three quarters of a circle turning every 0.7 s, for work under way.
void spinner(ImDrawList* draw, ImVec2 centre, float radius, ImU32 tint, float thickness) {
    const float start = static_cast<float>(ImGui::GetTime()) * 6.2831853f / 0.7f;
    draw->PathArcTo(centre, radius, start, start + 4.712389f, 24);
    draw->PathStroke(tint, ImDrawFlags_None, thickness);
}

unsigned mix(unsigned from, unsigned to, float share) {
    const auto part = [&](int shift) {
        const float a = static_cast<float>((from >> shift) & 0xffu), b = static_cast<float>((to >> shift) & 0xffu);
        return static_cast<unsigned>(std::lround(a + (b - a) * share)) << shift;
    };
    return part(16) | part(8) | part(0);
}

// A path too long for `width` with its middle given up for "...": the drive, the user and the last folders stay.
std::string middle_cut(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    std::vector<std::size_t> starts;
    for (std::size_t at = 0; at < text.size(); ++at)
        if ((static_cast<unsigned char>(text[at]) & 0xC0u) != 0x80u) starts.push_back(at);
    const auto cut = [&](std::size_t keep) {
        const std::size_t head = (keep + 1) / 2, tail = keep / 2;
        return text.substr(0, starts[head]) + "..." + (tail ? text.substr(starts[starts.size() - tail]) : std::string());
    };
    std::size_t low = 0, high = starts.size() - 1;
    while (low < high) {
        const std::size_t keep = (low + high + 1) / 2;
        if (ImGui::CalcTextSize(cut(keep).c_str()).x <= width) low = keep;
        else high = keep - 1;
    }
    return cut(low);
}

// The opacity of a modal, held from before its Begin to after its End.
class Opacity {
public:
    explicit Opacity(float alpha) { ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha); }
    ~Opacity() { ImGui::PopStyleVar(); }
    Opacity(const Opacity&) = delete;
    Opacity& operator=(const Opacity&) = delete;
};

// A modal's safe way out: its button, where the keyboard and gamepad cursor starts, Escape or a gamepad's B.
bool gamepad_held() {
    for (int key = ImGuiKey_GamepadStart; key <= ImGuiKey_GamepadRStickDown; ++key)
        if (ImGui::IsKeyDown(static_cast<ImGuiKey>(key))) return true;
    return false;
}

bool way_out(const char* label) {
    const bool pressed = ImGui::Button(label);
    ImGui::SetItemDefaultFocus();
    return pressed || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);
}

void hand_when_hovered() {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride)) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
}

// A text pane's scroll asked by the keys this frame, in pages: PageUp, PageDown and a gamepad's triggers, Home and End.
struct Reading {
    float pages = 0.0f;
    bool top = false, end = false;
};

Reading reading_keys() {
    Reading asked;
    if (ImGui::IsAnyItemActive() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) return asked;
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown) || ImGui::IsKeyPressed(ImGuiKey_GamepadR2)) asked.pages += 1.0f;
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp) || ImGui::IsKeyPressed(ImGuiKey_GamepadL2)) asked.pages -= 1.0f;
    asked.top = ImGui::IsKeyPressed(ImGuiKey_Home, false);
    asked.end = ImGui::IsKeyPressed(ImGuiKey_End, false);
    return asked;
}

// Inside the pane, between its Begin and End.
void scroll_pane(const Reading& asked) {
    if (asked.pages != 0.0f) ImGui::SetScrollY(ImGui::GetScrollY() + asked.pages * ImGui::GetWindowHeight() * 0.85f);
    if (asked.top) ImGui::SetScrollY(0.0f);
    if (asked.end) ImGui::SetScrollY(ImGui::GetScrollMaxY());
}

// A drawn control's area: the keyboard and the gamepad reach it, which they do not an InvisibleButton by default.
bool control(const char* id, ImVec2 size) { return ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav); }

void request_exit() {
    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&quit);
}

// The keyboard and gamepad cursor around `min` to `max` while item `id` has it, as ImGui draws its own.
void focus_ring(ImGuiID id, ImVec2 min, ImVec2 max, float rounding) {
    const ImGuiContext& g = *GImGui;
    if (!g.NavCursorVisible || id == 0 || g.NavId != id || g.CurrentWindow->DC.NavHideHighlightOneFrame) return;
    constexpr float thickness = 2.0f, distance = 3.0f + thickness * 0.5f;
    const ImVec2 out(distance, distance), edge(distance + thickness, distance + thickness);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(min - edge, max + edge, false);
    draw->AddRect(min - out, max + out, ImGui::GetColorU32(ImGuiCol_NavCursor), rounding + distance, thickness,
                  ImDrawFlags_StrokeCenter);
    draw->PopClipRect();
}

void nav_cursor(float rounding) { focus_ring(ImGui::GetItemID(), ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), rounding); }

void play_glow(ImDrawList* draw, ImVec2 min, ImVec2 max, float scale) {
    for (int layer = 9; layer > 0; --layer) {
        const float spread = layer * scale;
        const float falloff = 1.0f - layer / 10.0f;
        draw->AddRectFilled(min - ImVec2(spread, spread), max + ImVec2(0, spread),
                            colour(kRedHover, 0.19f * falloff * falloff), 10.0f * scale + spread, ImDrawFlags_RoundCornersLeft);
    }
}

bool steam_button(bool installed, float scale) {
    ImGui::PushStyleColor(ImGuiCol_Border, rgb(kGreen, 0.72f));
    const bool pressed = ImGui::Button(installed ? "Manage Steam shortcut..." : "Add to Steam...",
                                       ImVec2(-FLT_MIN, ImGui::GetFrameHeight() + 6.0f * scale));
    ImGui::PopStyleColor();
    hand_when_hovered();

    const auto at = ImGui::GetItemRectMin();
    const float radius = 9.0f * scale;
    const ImVec2 centre(at.x + 19.0f * scale, at.y + ImGui::GetItemRectSize().y * 0.5f);
    const ImVec2 crank = centre + ImVec2(0.35f * radius, -0.31f * radius);
    const ImVec2 joint = centre + ImVec2(-0.25f * radius, 0.41f * radius);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 ink = colour(kGreen), cutout = colour(kSurface);
    draw->AddCircleFilled(centre, radius, ink);
    draw->AddLine(joint, crank, cutout, 0.48f * radius);
    draw->AddCircleFilled(crank, 0.43f * radius, cutout);
    draw->AddCircleFilled(crank, 0.29f * radius, ink);
    draw->AddCircleFilled(crank, 0.20f * radius, cutout);
    draw->AddCircleFilled(joint, 0.32f * radius, cutout);
    draw->AddCircleFilled(joint, 0.21f * radius, ink);
    draw->AddLine(centre - ImVec2(radius, 0.0f), joint, cutout, 0.3f * radius);
    return pressed;
}

// ImGui 1.93's SDL renderer samples every texture linearly unless a callback asks for the texture's own scale mode.
void sampled_as_made(ImDrawList* draw) {
    if (const ImDrawCallback keep = ImGui::GetPlatformIO().DrawCallback_SetSamplerFromTex) draw->AddCallback(keep, nullptr);
}

void dashed_rect(ImDrawList* draw, ImVec2 min, ImVec2 max, ImU32 tint, float dash, float thickness) {
    const auto line = [&](ImVec2 from, ImVec2 to) {
        const float length = std::hypot(to.x - from.x, to.y - from.y);
        const ImVec2 step((to.x - from.x) / length, (to.y - from.y) / length);
        for (float at = 0.0f; at < length; at += dash * 2.0f) {
            const float end = std::min(at + dash, length);
            const ImVec2 a(from.x + step.x * at, from.y + step.y * at), b(from.x + step.x * end, from.y + step.y * end);
            if (a.y == b.y) draw->AddLineH(std::min(a.x, b.x), std::max(a.x, b.x), a.y, tint, thickness);
            else draw->AddLineV(a.x, std::min(a.y, b.y), std::max(a.y, b.y), tint, thickness);
        }
    };
    line(min, ImVec2(max.x, min.y));
    line(ImVec2(max.x, min.y), max);
    line(max, ImVec2(min.x, max.y));
    line(ImVec2(min.x, max.y), min);
}

// The dialog may answer after the window is gone, so its answer lives as long as the program.
View::Picked g_picked;

void SDLCALL picked_image(void*, const char* const* files, int) {
    std::scoped_lock lock(g_picked.mutex);
    g_picked.open = false;
    if (files && files[0]) g_picked.path = files[0];
}

bool dialog_is_open() {
    std::scoped_lock lock(g_picked.mutex);
    return g_picked.open;
}

} // namespace

View::View(Session& session, Updater& updater, Activity& activity, fs::path choices_file)
    : session_(session), updater_(updater), activity_(activity), choices_file_(std::move(choices_file)),
      choices_(read_choices(choices_file_)) {
    const auto guide = resource_bytes(players_guide);
    guide_ = guide_of(std::string_view(reinterpret_cast<const char*>(guide.data()), guide.size()));
    const auto changes = resource_bytes(changelog);
    this_notes_ = release_notes(std::string_view(reinterpret_cast<const char*>(changes.data()), changes.size()), DISRUPTOR_BUILD_VERSION);
}

View::~View() {
    for (SDL_Texture* texture : scenes_) SDL_DestroyTexture(texture);
    if (first_run_) SDL_DestroyTexture(first_run_);
    if (app_icon_) SDL_DestroyTexture(app_icon_);
}

std::string View::describe() const {
    constexpr const char* screens[] = {"home", "settings", "help", "about"};
    std::string said = screens[static_cast<int>(screen_)];
    if (screen_ == Screen::settings) said += " page " + std::to_string(page_) + " tab " + std::to_string(page_ == static_cast<int>(Page::bindings) ? binding_tab_ : controls_tab_) + " scroll " + std::to_string(static_cast<int>(rows_at_));
    if (screen_ == Screen::help) said += " section " + std::to_string(section_);
    if (!listening_.empty()) said += " key " + listening_;
    if (!listening_pad_.empty()) said += " button " + listening_pad_;
    if (!held_off_.empty()) said += " held " + held_off_;
    return said;
}

bool View::held_off(const char* action) {
    if (hands_off_) held_off_ = action;
    return hands_off_;
}

void View::open_url(const char* address) {
    if (!held_off("page")) SDL_OpenURL(address);
}

void View::open_folder(const fs::path& folder) {
    if (!held_off("folder")) platform::open_folder(folder);
}

void View::attach(SDL_Window* window, SDL_Renderer* renderer) {
    window_ = window;
    renderer_ = renderer;
    first_run_ = first_run_texture(renderer);
    app_icon_ = app_icon_texture(renderer);
}

void View::style(float scale) {
    scale_ = scale;
    ImGuiStyle& style = ImGui::GetStyle();
    style = ImGuiStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowPadding = {0.0f, 0.0f};
    style.FramePadding = {12.0f, 7.0f};
    style.ItemSpacing = {10.0f, 9.0f};
    style.ItemInnerSpacing = {8.0f, 6.0f};
    style.CellPadding = {8.0f, 7.0f};
    style.WindowRounding = 8.0f;
    style.ChildRounding = 10.0f;
    style.FrameRounding = 7.0f;
    style.PopupRounding = 8.0f;
    style.GrabRounding = 6.0f;
    style.ScrollbarRounding = 6.0f;
    style.ScrollbarSize = 10.0f;
    style.GrabMinSize = 14.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.PopupBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.SelectableTextAlign = {0.0f, 0.5f};
    auto& colors = style.Colors;
    colors[ImGuiCol_Text] = rgb(kText);
    colors[ImGuiCol_TextDisabled] = rgb(kMuted);
    colors[ImGuiCol_WindowBg] = rgb(kBackground);
    colors[ImGuiCol_ChildBg] = rgb(0, 0.0f);
    colors[ImGuiCol_PopupBg] = rgb(kSurface);
    colors[ImGuiCol_ModalWindowDimBg] = rgb(0x000000, 0.6f);
    colors[ImGuiCol_Border] = rgb(kBorder);
    colors[ImGuiCol_FrameBg] = rgb(kRaised);
    colors[ImGuiCol_CheckboxSelectedBg] = rgb(kRaised);
    colors[ImGuiCol_FrameBgHovered] = rgb(0x222d23);
    colors[ImGuiCol_FrameBgActive] = rgb(0x29362a);
    colors[ImGuiCol_Button] = rgb(kRaised);
    colors[ImGuiCol_ButtonHovered] = rgb(0x243026);
    colors[ImGuiCol_ButtonActive] = rgb(0x2c3a2e);
    colors[ImGuiCol_Header] = rgb(kRaised);
    colors[ImGuiCol_HeaderHovered] = rgb(0x1f2a20);
    colors[ImGuiCol_HeaderActive] = rgb(0x243026);
    colors[ImGuiCol_CheckMark] = rgb(kRed);
    colors[ImGuiCol_SliderGrab] = rgb(kRed);
    colors[ImGuiCol_SliderGrabActive] = rgb(kRedHover);
    colors[ImGuiCol_PlotHistogram] = rgb(kRed);
    colors[ImGuiCol_Separator] = rgb(kBorder);
    colors[ImGuiCol_ScrollbarBg] = rgb(0, 0.0f);
    colors[ImGuiCol_ScrollbarGrab] = rgb(0x2a362c);
    colors[ImGuiCol_ScrollbarGrabHovered] = rgb(0x354437);
    colors[ImGuiCol_TextLink] = rgb(kLink);
    // Light, not red: the cursor must show around a red toggle or PLAY as well.
    colors[ImGuiCol_NavCursor] = rgb(0xf2f5f2);
    colors[ImGuiCol_TableBorderLight] = rgb(kBorder);
    colors[ImGuiCol_TableRowBgAlt] = rgb(0xffffff, 0.02f);
    colors[ImGuiCol_TitleBg] = rgb(kSurface);
    colors[ImGuiCol_TitleBgActive] = rgb(kRaised);
    colors[ImGuiCol_TitleBgCollapsed] = rgb(kSurface);
    colors[ImGuiCol_ResizeGrip] = rgb(kBorder);
    colors[ImGuiCol_ResizeGripHovered] = rgb(0x354437);
    colors[ImGuiCol_ResizeGripActive] = rgb(kRed);
    style.DisabledAlpha = 0.7f;
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
    style.FontSizeBase = kFontSize;
    if (body_) return;
    // Snapped to the pixel grid vertically only, as ClearType does: crisp small text that keeps its spacing.
    ImGui::GetIO().Fonts->FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
    animate_ = platform::animations_enabled();
    // Read only for a path that shows such letters: the file is 13 MB.
    if (const char* file = far_east_font(session_.data().wstring() + session_.program().wstring())) {
        const char* windows = SDL_getenv("WINDIR");
        std::ifstream source(fs::path(windows ? windows : "C:\\Windows") / "Fonts" / file, std::ios::binary);
        far_east_.assign(std::istreambuf_iterator<char>(source), std::istreambuf_iterator<char>());
    }
    body_ = load_font(regular_font, "segoeui.ttf", kRegularInk, &far_east_);
    if (!body_) body_ = ImGui::GetIO().Fonts->AddFontDefault();
    bold_ = load_font(semibold_font, "segoeuib.ttf", 1.0f, &far_east_);
    if (!bold_) bold_ = body_;
    ImFontConfig heavy;
    heavy.FontDataOwnedByAtlas = false;
    heavy_ = font_from_resource(extrabold_font, heavy);
    if (!heavy_) heavy_ = bold_;
}

bool View::redraw() {
    if (std::exchange(redraw_, false) || ImGui::IsAnyItemActive() || ImGui::IsAnyMouseDown() || gamepad_held()) return true;
    for (ImGuiKey key : {ImGuiKey_Tab, ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow, ImGuiKey_DownArrow,
                         ImGuiKey_PageUp, ImGuiKey_PageDown, ImGuiKey_Home, ImGuiKey_End})
        if (ImGui::IsKeyDown(key)) return true;
    if (screen_ == Screen::home && !scenes_.empty() && SDL_GetTicks() >= next_scene_at_) return true;
    return ImGui::GetIO().WantTextInput || (!copied_.empty() && ImGui::GetTime() - copied_at_ < 1.6);
}

void View::load_art() {
    const fs::path disc = session_.verified().data;
    if (disc.empty() || disc == art_disc_) return;
    art_disc_ = disc;
    for (SDL_Texture* texture : scenes_) SDL_DestroyTexture(texture);
    scenes_.clear();
    for (const Picture& scene : menu_scenes(disc))
        if (SDL_Texture* texture = picture_texture(renderer_, scene)) scenes_.push_back(texture);
    next_scene_at_ = SDL_GetTicks() + kSceneIntervalMs;
    std::random_device seed;
    scene_ = scenes_.empty() ? 0 : std::uniform_int_distribution<std::size_t>(0, scenes_.size() - 1)(seed);
}

bool View::draw() {
    take_picked();
    load_art();
    const UpdateView update = updater_.view();
    if (screen_ != Screen::settings || page_ != static_cast<int>(Page::bindings)) {
        listening_.clear();
        keys_read_ = false;
        offer_.reset();
        pad_offer_.reset();
        stop_pad_capture();
        pad_map_read_ = false;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("launcher", nullptr, flags);
    // A key a modal took this frame, Escape closing Details for one, must not also cancel the task behind it.
    const bool modal_before = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);
    const auto& io = ImGui::GetIO();
    if (io.MouseDelta.x || io.MouseDelta.y || io.MouseWheel || io.MouseWheelH || ImGui::IsAnyMouseDown()) {
        show_play_focus_ = false;
    } else if (ImGui::IsKeyPressed(ImGuiKey_Tab) || ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ||
               ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow) ||
               ImGui::IsKeyPressed(ImGuiKey_DownArrow)) {
        show_play_focus_ = true;
    } else if (!pad_blocked() && (io.BackendFlags & ImGuiBackendFlags_HasGamepad)) {
        for (int key = ImGuiKey_GamepadStart; key <= ImGuiKey_GamepadRStickDown && !show_play_focus_; ++key)
            show_play_focus_ = ImGui::IsKeyPressed(static_cast<ImGuiKey>(key), false);
    }
    if (screen_ != Screen::home || ImGui::IsMouseClicked(0) || ImGui::IsKeyPressed(ImGuiKey_Tab) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadUp) ||
        ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight))
        startup_focus_pending_ = false;
    // The button a capture took is still held: until every button is let go it neither moves nor presses.
    if (pad_quiet_ && !gamepad_held()) pad_quiet_ = false;
    const bool back = ImGui::IsKeyPressed(ImGuiKey_Escape, false) || (!pad_blocked() && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false));
    if (back && !listening_.empty()) listening_.clear();
    else if (back && cursor_in_page_ && !popup_last_frame_ && !active_last_frame_ && listening_pad_.empty()) focus_sidebar_ = true;
    caption();
    sidebar(update);
    ImGui::SameLine(0.0f, 0.0f);
    // The settings column stands in the middle of a wider page: pressed to the left it left the right half empty.
    const float room = ImGui::GetContentRegionAvail().x;
    const float gutter = screen_ == Screen::settings ? std::max(24.0f * scale_, std::floor((room - settings_column(scale_)) * 0.5f)) : 24.0f * scale_;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(gutter, 14.0f * scale_));
    ImGui::BeginChild("page", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened);
    if (std::exchange(enter_page_, false)) ImGui::SetKeyboardFocusHere();
    bool leave = false;
    switch (screen_) {
    case Screen::home: leave = home(update); break;
    case Screen::settings: settings(); break;
    case Screen::help: help(); break;
    case Screen::about: about(); break;
    }
    earlier_popup();
    details_popup();
    if (updates_popup(update)) leave = true;
    ImGui::EndChild();
    ImGui::PopStyleVar();
    if (!modal_before && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && listening_.empty() &&
        !pad_blocked()) {
        // A keyboard or gamepad cursor on a control takes Enter and Escape for that control: with one shown they start nothing.
        const bool cursor = ImGui::GetIO().NavVisible;
        const bool start = (!cursor && ImGui::IsKeyPressed(ImGuiKey_Enter, false)) || ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false);
        if (screen_ == Screen::home && start && session_.playable() && !dialog_is_open() && !held_off("play")) session_.play();
        if (!cursor && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && session_.cancellable()) session_.cancel();
        if (ImGui::IsKeyPressed(ImGuiKey_F1, false)) screen_ = Screen::help;
        // A slider's own bumpers tweak it slower and faster: they step the pages only off a slider.
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Tab) || (!slider_focused_ && ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false)))
            step_page(1);
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Tab) ||
            (!slider_focused_ && ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false)))
            step_page(-1);
    }
    slider_focused_ = false;
    // Without the system's frame a line sets the window off from what is behind it.
    if (!window_ || !(SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED))
        ImGui::GetForegroundDrawList()->AddRect(viewport->Pos, viewport->Pos + viewport->Size, colour(kBorder));
    const ImGuiContext& g = *GImGui;
    const int frame = ImGui::GetFrameCount();
    if (screen_ != Screen::settings) {
        info_page_ = -1;
        info_hover_ = {};
        info_click_ = info_suppressed_ = 0;
    } else {
        if (info_hover_.frame != frame) info_hover_ = {};
        if (info_click_frame_ != frame) info_click_ = 0;
        if (info_suppressed_frame_ != frame) info_suppressed_ = 0;
    }
    cursor_in_page_ = g.NavId != 0 && g.NavWindow && g.NavWindow->ID != sidebar_window_ && g.NavWindow != ImGui::GetCurrentWindow();
    popup_last_frame_ = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);
    active_last_frame_ = ImGui::IsAnyItemActive();
    ImGui::End();
    return leave;
}

void View::step_page(int step) {
    std::vector<std::pair<Screen, int>> order{{Screen::home, 0}};
    for (const Page page : sidebar_pages) order.emplace_back(Screen::settings, static_cast<int>(page));
    order.emplace_back(Screen::help, 0);
    order.emplace_back(Screen::about, 0);
    const auto here = std::ranges::find_if(order, [&](const std::pair<Screen, int>& entry) {
        return entry.first == screen_ && (screen_ != Screen::settings || entry.second == page_);
    });
    const int count = static_cast<int>(order.size());
    const int at = here == order.end() ? 0 : static_cast<int>(here - order.begin());
    const auto& [screen, page] = order[static_cast<std::size_t>(((at + step) % count + count) % count)];
    screen_ = screen;
    if (screen == Screen::settings) page_ = page;
    focus_sidebar_ = true;
}

void View::caption() {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 top = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = kCaptionHeight * scale_, side = kSidebarWidth * scale_, button = kCaptionButton * scale_;
    draw->AddRectFilled(top, top + ImVec2(side, height), colour(kSurface));
    draw->AddLineV(top.x + side - 1.0f, top.y, top.y + height, colour(kBorder));
    float x = top.x + 16.0f * scale_;
    if (app_icon_) {
        const float icon_size = 20.0f * scale_;
        const ImVec2 at(x, top.y + (height - icon_size) * 0.5f);
        sampled_as_made(draw);
        draw->AddImageRounded(texture_id(app_icon_), at, at + ImVec2(icon_size, icon_size), ImVec2(0, 0), ImVec2(1, 1),
                              IM_COL32_WHITE, 5.0f * scale_);
        x += icon_size + 10.0f * scale_;
    }
    draw->AddText(bold_, ImGui::GetFontSize(), ImVec2(x, top.y + (height - ImGui::GetFontSize()) * 0.5f), colour(kText),
                  "Disruptor Recompiled");

    const bool maximized = window_ && (SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED);
    const float left = top.x + width - button * 3.0f;
    bar_ = TitleBar{height, left - ImGui::GetMainViewport()->Pos.x, kResizeEdge * scale_};
    constexpr const char* names[] = {"Minimize", "Maximize", "Close"};
    const float line = std::max(1.0f, std::floor(scale_));
    const float half = std::floor(5.0f * scale_);
    for (int index = 0; index < 3; ++index) {
        const ImVec2 at(left + button * static_cast<float>(index), top.y);
        const ImVec2 end = at + ImVec2(button, height);
        const bool hovered = ImGui::IsMouseHoveringRect(at, end, false);
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) caption_pressed_ = index;
        const bool held = hovered && caption_pressed_ == index && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (hovered && caption_pressed_ == index && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && window_) {
            if (index == 0) SDL_MinimizeWindow(window_);
            else if (index == 1 && maximized) SDL_RestoreWindow(window_);
            else if (index == 1) SDL_MaximizeWindow(window_);
            else request_exit();
        }
        const bool closing = index == 2;
        if (hovered || held)
            draw->AddRectFilled(at, end, colour(closing ? (held ? kRedPressed : kRed) : (held ? 0x29362a : 0x1f2a20)));
        const ImU32 ink = colour(closing && hovered ? 0xffffff : hovered ? kText : kMuted);
        const ImVec2 centre(std::floor(at.x + button * 0.5f) + 0.5f, std::floor(at.y + height * 0.5f) + 0.5f);
        if (index == 0) {
            draw->AddLineH(centre.x - half, centre.x + half, centre.y, ink, line);
        } else if (index == 1 && !maximized) {
            draw->AddRect(centre + ImVec2(-half, -half), centre + ImVec2(half, half), ink, 0.0f, line);
        } else if (index == 1) {
            const float step = std::floor(2.0f * scale_);
            draw->AddRect(centre + ImVec2(-half, -half + step), centre + ImVec2(half - step, half), ink, 0.0f, line);
            draw->AddLineV(centre.x - half + step, centre.y - half, centre.y - half + step, ink, line);
            draw->AddLineH(centre.x - half + step, centre.x + half, centre.y - half, ink, line);
            draw->AddLineV(centre.x + half, centre.y - half, centre.y + half - step, ink, line);
            draw->AddLineH(centre.x + half - step, centre.x + half, centre.y + half - step, ink, line);
        } else {
            const ImVec2 pixel(0.5f, 0.5f);
            draw->AddLine(centre + ImVec2(-half, -half) + pixel, centre + ImVec2(half, half) + pixel, ink, line);
            draw->AddLine(centre + ImVec2(-half, half) + pixel, centre + ImVec2(half, -half) + pixel, ink, line);
        }
        if (hovered && caption_hovered_ != index) {
            caption_hovered_ = index;
            caption_hovered_since_ = ImGui::GetTime();
        } else if (!hovered && caption_hovered_ == index) {
            caption_hovered_ = -1;
        }
        if (hovered && !ImGui::IsAnyMouseDown() && ImGui::GetTime() - caption_hovered_since_ > 0.6)
            ImGui::SetTooltip("%s", index == 1 && maximized ? "Restore down" : names[index]);
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) caption_pressed_ = -1;
    ImGui::SetCursorScreenPos(top + ImVec2(0.0f, height));
}

void View::sidebar(const UpdateView& update) {
    const float width = kSidebarWidth * scale_;
    // A short window draws the rows closer so the foot stays in view: 125% on a 1366 by 768 screen leaves 582 rows.
    const bool tight = ImGui::GetMainViewport()->Size.y < 700.0f * scale_;
    const float row_spacing = (tight ? 1.0f : 6.0f) * scale_;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, rgb(kSurface));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale_, 6.0f * scale_));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, row_spacing));
    // Not flattened: arrows and Tab stay in the side bar, Right or Space goes into the page, Escape comes back.
    ImGui::BeginChild("sidebar", ImVec2(width, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    sidebar_window_ = ImGui::GetCurrentWindow()->ID;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 corner = ImGui::GetWindowPos();
    draw->AddLineV(corner.x + width - 1.0f, corner.y, corner.y + ImGui::GetWindowHeight(), colour(kBorder));

    const auto item = [&](const char* glyph, const char* label, bool selected, const char* badge = nullptr, bool page = false) {
        ImGui::PushID(label);
        const float row = (page ? (tight ? 25.0f : 31.0f) : (tight ? 36.0f : 40.0f)) * scale_;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float wide = ImGui::GetContentRegionAvail().x;
        if (selected && std::exchange(focus_sidebar_, false)) ImGui::SetKeyboardFocusHere();
        const bool clicked = control("##item", ImVec2(wide, row));
        // Pressed by a key or a button, or Right on it: the page opens and the cursor goes on into it, as a click leaves it here.
        const bool keyed = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
        const bool onward = keyed && (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false));
        if (keyed && (clicked || onward)) enter_page_ = true;
        const bool hovered = ImGui::IsItemHovered();
        hand_when_hovered();
        if (selected || hovered)
            draw->AddRectFilled(at, at + ImVec2(wide, row), colour(selected ? kChosen : kHover), 8.0f * scale_);
        if (selected)
            draw->AddRectFilled(at + ImVec2(0.0f, 9.0f * scale_), at + ImVec2(3.0f * scale_, row - 9.0f * scale_), colour(kRed),
                                2.0f * scale_);
        const ImU32 tint = colour(selected ? 0xffffff : 0xc5cfc6);
        const float middle = at.y + (row - ImGui::GetFontSize()) * 0.5f;
        ImFont* font = selected ? bold_ : body_;
        draw->AddText(font, ImGui::GetFontSize(), ImVec2(at.x + 14.0f * scale_, middle), tint, glyph);
        draw->AddText(font, ImGui::GetFontSize(), ImVec2(at.x + 44.0f * scale_, middle), tint, label);
        if (badge) {
            const ImVec2 size = ImGui::CalcTextSize(badge);
            const float right = at.x + wide - 10.0f * scale_;
            const ImVec2 top(right - size.x * 0.8f - 14.0f * scale_, at.y + row * 0.5f - 9.0f * scale_);
            draw->AddRectFilled(top, ImVec2(right, top.y + 18.0f * scale_), colour(kRed), 9.0f * scale_);
            draw->AddText(bold_, ImGui::GetFontSize() * 0.75f, ImVec2(top.x + 7.0f * scale_, top.y + 2.0f * scale_), IM_COL32_WHITE,
                          badge);
        }
        nav_cursor(8.0f * scale_);
        ImGui::PopID();
        return clicked || onward;
    };
    const float divider_margin = (tight ? 4.0f : 6.0f) * scale_;
    const float divider_advance = 2.0f * divider_margin - row_spacing;
    const auto rule = [&] {
        const ImVec2 line = ImGui::GetCursorScreenPos() + ImVec2(14.0f * scale_, divider_margin - row_spacing);
        draw->AddLineH(line.x, line.x + ImGui::GetContentRegionAvail().x - 28.0f * scale_, line.y, colour(kBorder), scale_);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + divider_advance);
    };
    if (item(icon::play, "Play", screen_ == Screen::home)) screen_ = Screen::home;
    rule();
    for (const Page page : sidebar_pages) {
        const int index = static_cast<int>(page);
        if (page == Page::movies || page == Page::troubleshooting) rule();
        const std::string text = text_of(page_labels()[index]);
        ImGui::PushID(index);
        if (item(page_icons[index], text.c_str(), screen_ == Screen::settings && page_ == index, nullptr, true)) {
            screen_ = Screen::settings;
            page_ = index;
        }
        ImGui::PopID();
    }
    const bool waiting = update.state == UpdateState::available || update.state == UpdateState::ready;

    const bool free = !session_.busy() && !session_.game_running();
    const bool dialog_open = dialog_is_open();
    const float utility = (tight ? 27.0f : 32.0f) * scale_;
    const float bottom = utility * 5.0f + divider_advance + ImGui::GetTextLineHeightWithSpacing() * (waiting ? 2.0f : 1.0f) +
                         row_spacing * 6.0f;
    const float gap = 8.0f * scale_;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(gap, ImGui::GetContentRegionAvail().y - bottom));
    const auto small = [&](const char* glyph, const char* label, bool enabled, const char* hint, bool current = false,
                           const char* shortcut = nullptr, bool page = false) {
        ImGui::PushID(label);
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float wide = ImGui::GetContentRegionAvail().x;
        ImGui::BeginDisabled(!enabled);
        if (current && std::exchange(focus_sidebar_, false)) ImGui::SetKeyboardFocusHere();
        const bool clicked = control("##utility", ImVec2(wide, utility));
        // Right on Help or About opens it as on the entries above, an action takes no Right.
        const bool onward = page && ImGui::IsItemFocused() && ImGui::GetIO().NavVisible &&
                            (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false));
        const bool hovered = ImGui::IsItemHovered();
        if (enabled) hand_when_hovered();
        ImGui::EndDisabled();
        nav_cursor(6.0f * scale_);
        tooltip(hint);
        const ImU32 tint = colour(!enabled ? kFaint : hovered || current ? kText : kMuted);
        const float size = ImGui::GetFontSize() * 0.9f;
        const float middle = at.y + (utility - size) * 0.5f;
        draw->AddText(body_, size, ImVec2(at.x + 14.0f * scale_, middle), tint, glyph);
        draw->AddText(body_, size, ImVec2(at.x + 42.0f * scale_, middle), tint, label);
        if (shortcut) {
            const float keys = body_->CalcTextSizeA(size * 0.9f, FLT_MAX, 0.0f, shortcut).x;
            draw->AddText(body_, size * 0.9f, ImVec2(at.x + wide - 10.0f * scale_ - keys, middle + size * 0.05f), colour(kFaint), shortcut);
        }
        ImGui::PopID();
        return (clicked && enabled) || onward;
    };
    if (small(icon::folder_open, "Saves folder", true, ("Your saves and settings are in " + utf8(session_.data())).c_str()))
        if (!held_off("saves")) session_.open_saves();
    if (small(icon::folder_input, "Bring saves...", free && !dialog_open,
              "Brings the saves, settings, key bindings and disc of an earlier copy here, such as an unzipped release"))
        pick(Wanted::earlier);
    // The actions above open something outside, the pages below are pages of this window.
    rule();
    if (small(icon::circle_help, "Help", true, "The guide to setting up and playing", screen_ == Screen::help, "F1", true)) {
        screen_ = Screen::help;
        enter_page_ = ImGui::GetIO().NavVisible;
    }
    if (small(icon::info, "About", true, nullptr, screen_ == Screen::about, nullptr, true)) {
        screen_ = Screen::about;
        enter_page_ = ImGui::GetIO().NavVisible;
    }
    if (small(icon::x, "Exit", !dialog_open, "Close the launcher") && !held_off("exit")) request_exit();
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kFaint));
    ImGui::PushFont(nullptr, kFontSize * 0.8f);
    ImGui::PushStyleColor(ImGuiCol_TextLink, rgb(kFaint));
    if (!version_hidden_) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 14.0f * scale_);
        if (ImGui::TextLink(shown_version(DISRUPTOR_BUILD_VERSION).c_str())) updates_open_ = true;
        hand_when_hovered();
        tooltip("Updates: this version, the newest one and the release notes");
    }
    ImGui::PopStyleColor(2);
    // Another page hides the home page's update card: the foot of the side bar says one is waiting.
    if (waiting) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 14.0f * scale_);
        ImGui::PushStyleColor(ImGuiCol_TextLink, rgb(kGreen));
        if (ImGui::TextLink(update.state == UpdateState::ready ? "Update ready to install" : "Update available")) screen_ = Screen::home;
        hand_when_hovered();
        ImGui::PopStyleColor();
    }
    ImGui::PopFont();
    ImGui::EndChild();
    // Tab, an arrow or Escape that lands on the side bar's frame goes on to the entry of the page shown, not a frame to enter.
    if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) focus_sidebar_ = true;
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
}

void View::focus_startup_action(bool enabled) {
    if (!startup_focus_pending_ || !enabled || !(ImGui::GetIO().BackendFlags & ImGuiBackendFlags_HasGamepad) ||
        ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) || ImGui::IsAnyItemActive()) return;
    ImGui::SetKeyboardFocusHere();
    ImGui::SetNavCursorVisible(true);
    startup_focus_pending_ = false;
}

bool View::home(const UpdateView& update) {
    const bool dialog_open = dialog_is_open();
    const bool known = session_.verified().profile || !scenes_.empty();
    const float room = ImGui::GetContentRegionAvail().y;
    banner(std::clamp(room * (known ? 0.4f : 0.48f), 220.0f * scale_, 360.0f * scale_), dialog_open);
    if (std::exchange(status_below_, false)) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float line = ImGui::GetTextLineHeight();
        last_activity(at.x, at.x + ImGui::GetContentRegionAvail().x, at.y + line * 0.5f + 2.0f * scale_);
        ImGui::SetCursorScreenPos(at);
        ImGui::Dummy(ImVec2(0.0f, line + 4.0f * scale_));
    }
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
    if (!known) {
        first_run(dialog_open);
        // Before a disc the drop zone needs the room: only an update that waits for the player is shown.
        const bool waiting = update.state == UpdateState::available || update.state == UpdateState::downloading ||
                             update.state == UpdateState::ready;
        return waiting && update_strip(update);
    }
    disc_panel(dialog_open);
    // The update card stays while there is something to do about an update. Otherwise the notes take its place.
    const bool acting = update.state == UpdateState::available || update.state == UpdateState::downloading ||
                        update.state == UpdateState::ready || update.state == UpdateState::failed ||
                        update.state == UpdateState::checking;
    if (!acting && this_notes_ && news(update)) return false;
    const bool leave = update_strip(update);
    news(update);
    return leave;
}

// What's new: a newer release's notes while one waits, this version's from the embedded CHANGELOG.md otherwise.
bool View::news(const UpdateView& update) {
    const bool newer = !update.notes.empty() && (update.state == UpdateState::available || update.state == UpdateState::downloading ||
                                                 update.state == UpdateState::ready);
    if (!newer && !this_notes_) return false;
    const std::string& markdown = newer ? update.notes : this_notes_->markdown;
    const std::string version = newer ? "v" + update.latest : this_notes_->version;
    const float height = ImGui::GetContentRegionAvail().y - ImGui::GetStyle().ItemSpacing.y - 2.0f * scale_;
    if (height < 100.0f * scale_ || markdown.empty()) return false;
    ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
    if (markdown != news_source_) {
        news_source_ = markdown;
        news_blocks_ = parse_markdown(news_source_);
    }
    card_begin("news", 0.0f, height);
    const float right_edge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    ImGui::BeginGroup();
    card_label(icon::sparkles, newer ? "WHAT'S NEW IN THE NEXT VERSION" : "WHAT'S NEW IN THIS VERSION");
    ImGui::PushFont(bold_, 0.0f);
    ImGui::TextUnformatted(version.c_str());
    ImGui::PopFont();
    ImGui::EndGroup();
    if (!newer) {
        const char* more = "Update options";
        ImGui::SameLine(right_edge - bold_->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, more).x);
        if (link(more)) updates_open_ = true;
    }
    const Reading asked = reading_keys();
    ImGui::BeginChild("news text", ImVec2(0.0f, 0.0f));
    scroll_pane(asked);
    blocks(news_blocks_, ImGui::GetContentRegionAvail().x - 14.0f * scale_, true);
    // More below: the last lines fade out instead of ending on a cut row.
    if (ImGui::GetScrollY() < ImGui::GetScrollMaxY() - 1.0f) {
        const float fade = 32.0f * scale_;
        const ImVec2 low = ImGui::GetWindowPos() + ImVec2(0.0f, ImGui::GetWindowHeight());
        const ImVec2 corner = low + ImVec2(ImGui::GetWindowWidth() - ImGui::GetStyle().ScrollbarSize - 4.0f * scale_, 0.0f);
        ImGui::GetWindowDrawList()->AddRectFilledMultiColor(low - ImVec2(0.0f, fade), corner, colour(kSurface, 0.0f), colour(kSurface, 0.0f),
                                                            colour(kSurface), colour(kSurface));
    }
    ImGui::EndChild();
    card_end();
    return true;
}

void View::banner(float height, bool dialog_open) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 top = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 bottom = top + ImVec2(width, height);
    const float rounding = 12.0f * scale_;
    const bool game_art = !scenes_.empty();
    if (game_art && SDL_GetTicks() >= next_scene_at_) {
        scene_ = (scene_ + 1) % scenes_.size();
        next_scene_at_ = SDL_GetTicks() + kSceneIntervalMs;
    }
    SDL_Texture* art = game_art ? scenes_[scene_ % scenes_.size()] : first_run_;
    const float pixel = std::max(width / 320.0f, height / 240.0f);
    if (art) {
        const float shown_x = width / pixel / 320.0f, shown_y = height / pixel / 240.0f;
        const float left = (1.0f - shown_x) * 0.5f;
        const float upper = game_art ? 0.0f : (1.0f - shown_y) * 0.5f;
        sampled_as_made(draw);
        draw->AddImageRounded(texture_id(art), top, bottom, ImVec2(left, upper), ImVec2(left + shown_x, upper + shown_y),
                              IM_COL32_WHITE, rounding);
    } else {
        draw->AddRectFilled(top, bottom, colour(kSurface), rounding);
    }
    draw->AddRectFilledMultiColor(ImVec2(top.x, top.y + height * 0.38f), bottom, colour(kBackground, 0.0f),
                                  colour(kBackground, 0.0f), colour(kBackground, 0.94f), colour(kBackground, 0.94f));
    draw->AddRect(top, bottom, colour(kBorder), rounding);
    const float pad = 24.0f * scale_;
    if (!game_art) {
        draw->AddText(heavy_, 34.0f * scale_, top + ImVec2(28.0f * scale_, 26.0f * scale_), colour(0xf2f5f2), "DISRUPTOR");
        std::string spaced;
        for (const char letter : std::string_view("RECOMPILED")) (spaced += letter) += ' ';
        draw->AddText(bold_, 13.0f * scale_, top + ImVec2(30.0f * scale_, 64.0f * scale_), colour(kRed), spaced.c_str());
    }

    const bool busy = session_.busy(), running = session_.game_running(), playable = session_.playable();
    const auto media = session_.movie_downloads().status();
    const bool media_busy = media.blocks_play();
    const float floor_y = bottom.y - pad;
    const float menu_width = 40.0f * scale_;
    const ImVec2 play_size(170.0f * scale_, 56.0f * scale_);
    const ImVec2 play_at(bottom.x - pad - menu_width - play_size.x, floor_y - play_size.y);
    if (busy || media_busy || running) {
        const ImVec2 at(top.x + pad, play_at.y + play_size.y * 0.5f);
        if (busy || media_busy) spinner(draw, at + ImVec2(6.0f * scale_, 0), 5.0f * scale_, colour(kAmber), 2.0f * scale_);
        const char* media_message = media.phase == movies::DownloadPhase::verifying ? "Verifying HD movies" :
            media.phase == movies::DownloadPhase::removing ? "Removing HD movies" : "Downloading HD movies";
        const std::string message = running ? "Game running" : busy ? first_line(text_of(session_.status())) : media_message;
        draw->PushClipRect(at - ImVec2(0, ImGui::GetFontSize()), ImVec2(play_at.x - pad, floor_y), true);
        draw->AddText(ImVec2(at.x + ((busy || media_busy) ? 20.0f * scale_ : 0.0f), at.y - ImGui::GetFontSize() * 0.5f), colour(kText), message.c_str());
        draw->PopClipRect();
    } else if (!last_activity(top.x + pad, play_at.x - pad, play_at.y + play_size.y * 0.5f)) {
        status_below_ = true;
    }
    if (busy && session_.cancellable()) {
        ImGui::SetCursorScreenPos(ImVec2(play_at.x + play_size.x - ImGui::GetStyle().ItemSpacing.x - ImGui::CalcTextSize("Cancel").x - ImGui::GetStyle().FramePadding.x * 2.0f,
                                         floor_y - ImGui::GetFrameHeight()));
        if (ImGui::Button("Cancel")) session_.cancel();
    } else {
        ImGui::SetCursorScreenPos(play_at);
        focus_startup_action(playable && !dialog_open);
        ImGui::BeginDisabled(!playable || dialog_open);
        ImGui::PushStyleColor(ImGuiCol_NavCursor, 0u);
        const bool pressed = control("play", play_size) ||
                             (ImGui::IsItemFocused() && !dialog_open && !pad_blocked() &&
                              ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false));
        ImGui::PopStyleColor();
        const bool focused = show_play_focus_ && ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride), held = ImGui::IsItemActive();
        const float press = eased(ImGui::GetItemID(), held && playable ? 1.0f : 0.0f, 0.1f);
        if (playable) hand_when_hovered();
        ImGui::EndDisabled();
        tooltip(!playable ? (running ? "The game is running" : busy ? "Wait for the task to finish" : "Add your game disc first")
                          : "Enter starts it too");
        if (playable && focused) play_glow(draw, play_at, play_at + play_size, scale_);
        const unsigned fill = !playable ? 0x232b24 : held ? kRedPressed : (hovered || focused) ? kRedHover : kRed;
        const ImU32 ink = colour(playable ? 0xffffff : 0x66736a);
        // A press sinks the button by 3 percent, so it answers before the game window comes.
        const float sink = 1.0f - 0.03f * press;
        const ImVec2 shrunk((play_size.x * (1.0f - sink)) * 0.5f, (play_size.y * (1.0f - sink)) * 0.5f);
        draw->AddRectFilled(play_at + shrunk, play_at + play_size - shrunk, colour(fill), 10.0f * scale_, ImDrawFlags_RoundCornersLeft);
        const float letters = 20.0f * scale_ * sink;
        const float spacing = 2.5f * scale_ * sink;
        float label_width = 0.0f;
        for (const char letter : std::string_view("PLAY")) label_width += heavy_->CalcTextSizeA(letters, FLT_MAX, 0.0f, &letter, &letter + 1).x + spacing;
        const float glyph_width = body_->CalcTextSizeA(letters, FLT_MAX, 0.0f, icon::play).x;
        float x = play_at.x + (play_size.x - label_width - glyph_width - 12.0f * scale_ * sink) * 0.5f;
        const float y = play_at.y + (play_size.y - letters) * 0.5f;
        draw->AddText(body_, letters, ImVec2(x, y + 1.0f * scale_), ink, icon::play);
        x += glyph_width + 12.0f * scale_ * sink;
        for (const char letter : std::string_view("PLAY")) {
            draw->AddText(heavy_, letters, ImVec2(x, y), ink, &letter, &letter + 1);
            x += heavy_->CalcTextSizeA(letters, FLT_MAX, 0.0f, &letter, &letter + 1).x + spacing;
        }
        if (media_busy) tooltip(media.phase == movies::DownloadPhase::downloading ? "Pause the HD movie download to play" :
                                "Wait for the HD movie pack operation to finish");
        if (pressed && playable && !held_off("play")) session_.play();
    }
    const ImVec2 menu_at(play_at.x + play_size.x, play_at.y);
    const ImVec2 menu_end(bottom.x - pad, floor_y);
    ImGui::SetCursorScreenPos(menu_at);
    ImGui::BeginDisabled(dialog_open);
    if (control("Play options", menu_end - menu_at)) ImGui::OpenPopup("Play options");
    const bool highlighted = ImGui::IsItemHovered() || ImGui::IsItemActive();
    const unsigned menu_fill = playable ? (highlighted ? kRedHover : kRed) : (highlighted ? kHover : kRaised);
    draw->AddRectFilled(menu_at, menu_end, colour(menu_fill), 10.0f * scale_, ImDrawFlags_RoundCornersRight);
    draw->AddLine(menu_at, ImVec2(menu_at.x, menu_end.y), colour(kText, 0.28f));
    const ImVec2 glyph = ImGui::CalcTextSize(icon::chevron_down);
    draw->AddText(menu_at + ImVec2((menu_width - glyph.x) * 0.5f, (play_size.y - glyph.y) * 0.5f), colour(kText), icon::chevron_down);
    focus_ring(ImGui::GetItemID(), menu_at, menu_end, 8.0f * scale_);
    hand_when_hovered();
    ImGui::EndDisabled();
    tooltip("Play options");
    ImGui::SetNextWindowPos(menu_end + ImVec2(0, 4.0f * scale_), ImGuiCond_Appearing, ImVec2(1.0f, 0.0f));
    bool show_steam = false;
    if (ImGui::BeginPopup("Play options")) {
        if (ImGui::IsWindowAppearing()) {
            steam_profiles_.clear();
            steam_message_.clear();
            try {
                steam_profiles_ = steam::profiles();
            } catch (const std::exception& e) { steam_message_ = e.what(); }
            steam_profile_ = steam_profiles_.size() == 1 ? 0 : -1;
            steam_direct_ = steam_profile_ < 0 || steam_profiles_.front().direct;
        }
        const bool installed = std::ranges::any_of(steam_profiles_, [](const auto& p) { return p.installed; });
        if (steam_button(installed, scale_)) {
            ImGui::CloseCurrentPopup();
            show_steam = true;
        }
        ImGui::Spacing();
        ImGui::Separator();
        close_choice();
        const Option& intro = *find_option("disruptor.skip_intro");
        bool skip_intro = session_.settings().shown(intro) != 0;
        ImGui::BeginDisabled(!session_.editable());
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(kMuted));
        const bool changed_intro = ImGui::Checkbox(intro.label, &skip_intro);
        ImGui::PopStyleColor();
        hand_when_hovered();
        tooltip(intro.hint);
        ImGui::EndDisabled();
        if (changed_intro) session_.set(intro, skip_intro ? 1 : 0);
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        if (ImGui::Button("View activity log", ImVec2(-FLT_MIN, ImGui::GetFrameHeight() + 6.0f * scale_))) {
            ImGui::CloseCurrentPopup();
            details_ = true;
        }
        hand_when_hovered();
        ImGui::EndPopup();
    }
    if (show_steam) ImGui::OpenPopup("Steam shortcut");
    steam_popup();
    if (busy) {
        const float done = std::clamp(static_cast<float>(session_.progress()) / 100.0f, 0.0f, 1.0f);
        const float inset = rounding;
        draw->AddRectFilled(ImVec2(top.x + inset, bottom.y - 3.0f * scale_),
                            ImVec2(top.x + inset + (width - 2.0f * inset) * done, bottom.y), colour(kRed), 1.5f * scale_);
    }
    ImGui::SetCursorScreenPos(top);
    ImGui::Dummy(ImVec2(width, height));
}

void View::steam_popup() {
    if (!ImGui::IsPopupOpen("Steam shortcut")) return;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(460.f * scale_, 0.f));
    if (!ImGui::BeginPopupModal("Steam shortcut", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) return;
    if (steam_profiles_.empty() && steam_message_.empty()) {
        wrapped("No Steam profile found. Sign in to Steam once, then reopen this menu");
    }
    if (steam_profiles_.size() > 1 && ImGui::BeginCombo("Account", steam_profile_ < 0 ? "Choose an account" :
                                                       steam_profiles_[steam_profile_].label.c_str())) {
        for (int i = 0; i < static_cast<int>(steam_profiles_.size()); ++i) {
            const auto& profile = steam_profiles_[i];
            if (ImGui::Selectable(profile.label.c_str(), steam_profile_ == i)) {
                steam_profile_ = i;
                steam_direct_ = profile.direct;
                steam_message_.clear();
            }
        }
        ImGui::EndCombo();
    }
    if (steam_profile_ >= 0) {
        auto& profile = steam_profiles_[steam_profile_];
        if (!profile.error.empty()) wrapped(profile.error);
        else {
            wrapped("Exit Steam before saving. On Steam Deck, use Desktop Mode");
            ImGui::Checkbox("Skip launcher when starting from Steam", &steam_direct_);
            if (steam_direct_) {
                muted("To change this later, open the launcher outside Steam");
            } else if (profile.installed) {
                muted(profile.direct ? "Choose Update shortcut to show the launcher again"
                                     : "Update to use this copy of the game");
            }
            ImGui::Spacing();
            const bool update = ImGui::Button(profile.installed ? "Update shortcut" : "Add to Steam");
            ImGui::SameLine();
            const bool remove = profile.installed && ImGui::Button("Remove from Steam");
            if (profile.installed) ImGui::SameLine();
            if ((update || remove) && !held_off("steam")) {
                try {
                    steam::save(profile, steam::launcher(), session_.data(), steam_direct_, remove);
                    profile.installed = !remove;
                    profile.direct = steam_direct_;
                    steam_message_ = remove ? "Shortcut removed. Game files and saves are unchanged" :
                                              "Shortcut saved. Open Steam to play Disruptor Recompiled";
                } catch (const std::exception& e) { steam_message_ = e.what(); }
            }
        }
    }
    if (way_out("Close")) ImGui::CloseCurrentPopup();
    if (!steam_message_.empty()) wrapped(steam_message_);
    ImGui::EndPopup();
}

void View::close_choice() {
    bool chosen = choices_.close_after_start;
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kMuted));
    const bool changed = ImGui::Checkbox(kCloseChoice, &chosen);
    ImGui::PopStyleColor();
    hand_when_hovered();
    tooltip("The launcher closes as soon as the game is on the screen\nIt comes back if the game ends with an error");
    if (!changed) return;
    choices_.close_after_start = chosen;
    if (!write_choices(choices_file_, choices_))
        activity_.add("launcher.ini cannot be written, so the choice holds until the launcher closes");
}

void View::first_run(bool dialog_open) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 top = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = 208.0f * scale_;
    const ImVec2 bottom = top + ImVec2(width, height);
    const bool free = !session_.busy() && !session_.game_running();
    draw->AddRectFilled(top, bottom, colour(kSurface, 0.9f), 12.0f * scale_);
    dashed_rect(draw, top + ImVec2(6.0f * scale_, 6.0f * scale_), bottom + ImVec2(-6.0f * scale_, -6.0f * scale_),
                colour(dragging_ ? kRed : 0x3a4a3c), 7.0f * scale_, 2.0f * scale_);
    const auto centred = [&](ImFont* font, float size, unsigned hex, const char* text, float y) {
        const ImVec2 measured = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
        draw->AddText(font, size, ImVec2(top.x + (width - measured.x) * 0.5f, top.y + y), colour(hex), text);
    };
    centred(body_, 30.0f * scale_, dragging_ ? kRed : 0x9fb39f, icon::disc_3, 22.0f * scale_);
    centred(bold_, 17.0f * scale_, kText, dragging_ ? "Drop it to import" : "Drop your Disruptor (USA) disc image here", 66.0f * scale_);
    // Each line on the middle of its own: as one block the shorter first line stood off it.
    centred(body_, kSmallSize * scale_, kMuted, "BIN/CUE, ISO or IMG", 92.0f * scale_);
    centred(body_, kSmallSize * scale_, kMuted, "It is copied and checked, your file stays where it is", 110.0f * scale_);
    const std::string choose = std::string(icon::upload) + "  Choose file...";
    const char* earlier = "Played an earlier copy? Bring its saves";
    const char* start = "Start the game after importing";
    const ImGuiStyle& style = ImGui::GetStyle();
    const float choose_width = ImGui::CalcTextSize(choose.c_str()).x + style.FramePadding.x * 2.0f;
    const float start_width = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(start).x;
    const float earlier_width = ImGui::CalcTextSize(earlier).x;
    const float gap = 18.0f * scale_;
    const bool one_row = choose_width + gap + start_width + gap + earlier_width + 2.0f * gap <= width;
    const float row = choose_width + gap + start_width + (one_row ? gap + earlier_width : 0.0f);
    ImGui::SetCursorScreenPos(ImVec2(top.x + std::max(gap, (width - row) * 0.5f), top.y + 140.0f * scale_));
    ImGui::BeginDisabled(!free || dialog_open);
    ImGui::PushStyleColor(ImGuiCol_Button, rgb(kRed));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, rgb(kRedHover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, rgb(kRedPressed));
    ImGui::PushStyleColor(ImGuiCol_Border, rgb(kRed));
    ImGui::PushFont(bold_, 0.0f);
    focus_startup_action(free && !dialog_open);
    if (ImGui::Button(choose.c_str())) pick(Wanted::image);
    ImGui::PopFont();
    ImGui::PopStyleColor(4);
    ImGui::SameLine(0.0f, gap);
    ImGui::Checkbox(start, &session_.auto_play);
    if (one_row) {
        ImGui::SameLine(0.0f, gap);
        ImGui::AlignTextToFramePadding();
    } else {
        ImGui::SetCursorScreenPos(ImVec2(top.x + (width - earlier_width) * 0.5f, top.y + 176.0f * scale_));
    }
    if (link(earlier)) pick(Wanted::earlier);
    ImGui::EndDisabled();
    ImGui::SetCursorScreenPos(top);
    ImGui::Dummy(ImVec2(width, height + 6.0f * scale_));
}

float View::disclosure_button(const char* title, bool& open, float height) {
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(16.0f * scale_, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, rgb(kSegmentHover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, rgb(kSegmentChosen));
    const std::string heading_label = std::string(open ? icon::chevron_down : icon::chevron_right) + "   " + title;
    if (ImGui::Button((heading_label + "###" + title).c_str(), ImVec2(-FLT_MIN, height * scale_))) open = !open;
    if (ImGui::IsItemFocused()) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft)) open = false;
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight)) open = true;
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    hand_when_hovered();
    return ImGui::CalcTextSize(heading_label.c_str()).x;
}

void View::disc_panel(bool dialog_open) {
    const VerifiedDisc& disc = session_.verified();
    const LanguageList languages = session_.languages();
    const float inset = 16.0f * scale_;
    ImGui::PushStyleColor(ImGuiCol_Button, rgb(kSurface));
    ImGui::PushFont(bold_, kFontSize * 1.1f);
    const float title_width = disclosure_button("Disc & language", disc_panel_open_, 52.0f);
    ImGui::PopFont();
    ImGui::PopStyleColor();
    if (!disc_panel_open_) {
        const float right = ImGui::GetItemRectMax().x - inset;
        const float room = right - ImGui::GetItemRectMin().x - 2.0f * inset - title_width;
        const std::string summary = disc.profile ? text_of(disc.profile->label) + "  ·  " + text_of(languages.selected_language)
                                                 : session_.busy() ? "Checking disc..." : "Choose a disc";
        if (room >= ImGui::CalcTextSize("...").x) {
            const std::string shown = middle_cut(summary, room);
            const float y = ImGui::GetItemRectMin().y + (ImGui::GetItemRectSize().y - ImGui::GetTextLineHeight()) * 0.5f;
            ImGui::GetWindowDrawList()->AddText(ImVec2(right - ImGui::CalcTextSize(shown.c_str()).x, y), colour(kMuted), shown.c_str());
        }
        return;
    }
    card_begin("disc", 0.0f, 0.0f, ImGui::GetFontSize());
    const float row_padding = std::round(5.0f * scale_);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - row_padding);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(8.0f * scale_, row_padding));
    if (!ImGui::BeginTable("disc and language", 3, ImGuiTableFlags_BordersInnerH)) {
        ImGui::PopStyleVar();
        card_end();
        return;
    }
    const auto& style = ImGui::GetStyle();
    const float action_width = ImGui::CalcTextSize("Change disc...").x + 2.0f * style.FramePadding.x;
    ImGui::TableSetupColumn("Setting", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("Game disc").x + style.ItemSpacing.x);
    ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthFixed, action_width);
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Game disc");
    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    if (disc.profile) {
        ImGui::PushFont(bold_, 0.0f);
        wrapped(text_of(disc.profile->label));
        ImGui::PopFont();
    } else {
        muted(session_.busy() ? "Checking..." : "Choose your disc image again");
    }
    ImGui::TableNextColumn();
    ImGui::BeginDisabled(session_.busy() || session_.game_running() || dialog_open);
    if (ImGui::Button("Change disc...", ImVec2(action_width, 0.0f))) pick(Wanted::image);
    ImGui::EndDisabled();

    ImGui::TableNextColumn();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Language");
    ImGui::TableNextColumn();
    ImGui::BeginDisabled(!session_.editable());
    const float remove_width = languages.selected > 0 ? ImGui::CalcTextSize(icon::x).x + 2.0f * style.FramePadding.x + style.ItemSpacing.x : 0.0f;
    ImGui::SetNextItemWidth(std::clamp(ImGui::GetContentRegionAvail().x - remove_width, 1.0f, 280.0f * scale_));
    const std::string chosen = languages.selected >= 0 && languages.selected < static_cast<int>(languages.labels.size())
                                   ? text_of(languages.labels[static_cast<std::size_t>(languages.selected)]) : std::string();
    if (ImGui::BeginCombo("##language", chosen.c_str())) {
        for (std::size_t index = 0; index < languages.labels.size(); ++index) {
            const std::string label = text_of(languages.labels[index]);
            if (ImGui::Selectable(label.c_str(), static_cast<int>(index) == languages.selected) &&
                static_cast<int>(index) != languages.selected)
                session_.choose_language(index);
        }
        ImGui::EndCombo();
    }
    if (languages.selected > 0) {
        ImGui::SameLine();
        if (ImGui::Button(icon::x)) session_.remove_language(static_cast<std::size_t>(languages.selected));
        tooltip("Takes this disc off the list\nIts file is left as it is");
    }
    if (languages.selected > 0 && !languages.note.empty()) {
        ImGui::PushFont(nullptr, kFontSize * 0.85f);
        muted(text_of(languages.note), kFaint);
        ImGui::PopFont();
    }
    ImGui::TableNextColumn();
    ImGui::BeginDisabled(dialog_open);
    if (ImGui::Button("Add disc...", ImVec2(action_width, 0.0f))) pick(Wanted::language);
    tooltip("Add a French, German or Japanese disc to play in that language");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, row_padding));
    ImGui::EndTable();
    ImGui::PopStyleVar(2);
    if (disc.profile) {
        ImGui::PushFont(bold_, 0.0f);
        disclosure_button("Disc details", disc_details_open_, 44.0f);
        ImGui::PopFont();
        if (disc_details_open_) {
            ImGui::TextColored(rgb(kGreen), "%s Verified · %s", icon::circle_check, disc.profile->id);
            muted(utf8(disc.mount));
            if (link("Open folder")) open_folder(disc.mount.parent_path());
        }
    }
    card_end();
    ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
}

// The launcher's last message and its Details link in the banner, ending at `right` on the line through `middle`,
// cut so that it starts no farther left than `left`.
bool View::last_activity(float left, float right, float middle) {
    std::string status = first_line(text_of(session_.status()));
    if (status.empty()) return true;
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    const float link_width = bold_->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, "Details").x;
    const float icon_width = ImGui::CalcTextSize(icon::history).x;
    const float room = right - left - link_width - icon_width - 3.0f * gap;
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize(), line = ImGui::GetTextLineHeight();
    // Narrower than this a word of the line would break in two.
    if (room < std::min(font->CalcTextSizeA(size, FLT_MAX, 0.0f, status.c_str()).x, 200.0f * scale_)) return false;
    // Two lines at most, the words that do not fit cut off at the end.
    const auto block = [&](const std::string& text) { return font->CalcTextSizeA(size, FLT_MAX, room, text.c_str()); };
    for (std::size_t cut = status.size(); block(status).y > 2.0f * line + 1.0f && cut > 0;) {
        cut = status.rfind(' ', cut - 1);
        if (cut == std::string::npos) cut = 0;
        status = status.substr(0, cut) + "...";
    }
    const ImVec2 shown = block(status);
    const float y = middle - shown.y * 0.5f;
    float x = right - link_width - gap - shown.x - gap - icon_width;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddText(ImVec2(x, middle - line * 0.5f), colour(kMuted), icon::history);
    x += icon_width + gap;
    draw->AddText(font, size, ImVec2(x, y), colour(kMuted), status.c_str(), nullptr, room);
    ImGui::SetCursorScreenPos(ImVec2(right - link_width, middle - line * 0.5f));
    if (link("Details")) details_ = true;
    return true;
}

bool View::update_strip(const UpdateView& update) {
    ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
    card_begin("update", 0.0f);
    const float right_edge = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    const UpdateLook look = update_look(update);
    const float side = ImGui::GetFontSize() * 1.3f;
    if (update.state == UpdateState::checking) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        spinner(ImGui::GetWindowDrawList(), at + ImVec2(side * 0.5f, side * 0.6f), side * 0.34f, colour(look.tint), 2.0f * scale_);
        ImGui::Dummy(ImVec2(side, side));
    } else {
        ImGui::PushFont(body_, side);
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(look.tint));
        ImGui::TextUnformatted(look.glyph);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }
    ImGui::SameLine(0.0f, 12.0f * scale_);
    const std::string action = update_action_label(update);
    const char* more = update.notes.empty() ? "Update options" : "What's new";
    const ImGuiStyle& style = ImGui::GetStyle();
    const float tools = bold_->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, more).x +
                        (action.empty() ? 0.0f : ImGui::CalcTextSize(action.c_str()).x + style.FramePadding.x * 2.0f + style.ItemSpacing.x);
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(std::max(ImGui::GetCursorPosX() + 80.0f * scale_, right_edge - tools - style.ItemSpacing.x * 2.0f));
    ImGui::PushFont(bold_, 0.0f);
    ImGui::TextUnformatted(look.title.c_str());
    ImGui::PopFont();
    if (update.state == UpdateState::downloading) {
        ImGui::ProgressBar(static_cast<float>(update.progress) / 100.0f, ImVec2(ImGui::GetContentRegionAvail().x * 0.5f, 6.0f * scale_), "");
    } else if (!look.line.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(kMuted));
        ImGui::TextUnformatted(look.line.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), right_edge - tools));
    ImGui::AlignTextToFramePadding();
    if (link(more)) updates_open_ = true;
    bool leave = false;
    if (!action.empty()) {
        ImGui::SameLine();
        leave = update_action(update);
    }
    card_end();
    return leave;
}

std::string View::update_action_label(const UpdateView& update) const {
    switch (update.state) {
    case UpdateState::unavailable: return std::string(icon::external_link) + "  Releases";
    case UpdateState::available: return std::string(icon::download) + "  Download";
    case UpdateState::ready: return std::string(icon::refresh_cw) + "  Restart and update";
    case UpdateState::checking:
    case UpdateState::downloading: return {};
    case UpdateState::failed: return std::string(icon::refresh_cw) + "  Try again";
    case UpdateState::idle:
    case UpdateState::current: return std::string(icon::refresh_cw) + "  Check for updates";
    }
    return {};
}

bool View::update_action(const UpdateView& update) {
    const std::string label = update_action_label(update);
    if (label.empty()) return false;
    const bool primary = update.state == UpdateState::available || update.state == UpdateState::ready;
    const bool blocked = update.state == UpdateState::ready && (session_.game_running() || session_.busy());
    ImGui::BeginDisabled(updater_.busy() || blocked);
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, rgb(kRed));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, rgb(kRedHover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, rgb(kRedPressed));
        ImGui::PushStyleColor(ImGuiCol_Border, rgb(kRed));
    }
    const bool pressed = ImGui::Button((label + "###action").c_str());
    if (primary) ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    if (blocked) tooltip("Close the game and wait for the task to finish first");
    if (!pressed) return false;
    switch (update.state) {
    case UpdateState::unavailable: open_url(kReleasesPage); break;
    case UpdateState::available: updater_.download(); break;
    case UpdateState::ready: return !held_off("update") && apply_update(updater_, session_.program(), session_.data(), activity_, false, true);
    default: updater_.check(); break;
    }
    return false;
}

void View::details_popup() {
    if (details_) {
        ImGui::OpenPopup("Activity log");
        details_ = false;
    }
    const Opacity opacity(fade_in("Activity log"));
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.72f, viewport->WorkSize.y * 0.72f), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale_, 16.0f * scale_));
    const bool open = ImGui::BeginPopupModal("Activity log", nullptr, ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();
    if (!open) return;
    if (!session_.status().empty()) {
        heading("Status");
        wrapped(text_of(session_.status()));
        ImGui::Spacing();
        heading("Activity");
    }
    const auto lines = activity_.lines();
    ImGui::BeginChild("lines", ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing() - 6.0f * scale_), ImGuiChildFlags_Borders);
    for (const auto& line : lines) {
        const auto split = line.find("  ");
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(kFaint));
        ImGui::TextUnformatted(line.substr(0, split).c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine();
        wrapped(split == std::string::npos ? line : line.substr(split + 2));
    }
    if (lines.size() != seen_lines_) {
        ImGui::SetScrollHereY(1.0f);
        seen_lines_ = lines.size();
    }
    ImGui::EndChild();
    if (ImGui::Button("Copy")) {
        std::string all = text_of(session_.status()) + "\n\n";
        for (const auto& line : lines) all += line + "\n";
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::SameLine();
    if (way_out("Close")) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void View::pick(Wanted wanted) {
    if (!window_ || held_off("dialog")) return;
    {
        std::scoped_lock lock(g_picked.mutex);
        if (g_picked.open) return;
        g_picked.open = true;
        g_picked.wanted = wanted;
        g_picked.path.reset();
    }
    SDL_PropertiesID properties = SDL_CreateProperties();
    if (wanted == Wanted::sound) {
        SDL_SetPointerProperty(properties, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, const_cast<SDL_DialogFileFilter*>(sound_filters.data()));
        SDL_SetNumberProperty(properties, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, static_cast<Sint64>(sound_filters.size()));
    } else if (wanted != Wanted::earlier) {
        SDL_SetPointerProperty(properties, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, const_cast<SDL_DialogFileFilter*>(image_filters.data()));
        SDL_SetNumberProperty(properties, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, static_cast<Sint64>(image_filters.size()));
    }
    SDL_SetPointerProperty(properties, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, window_);
    SDL_SetStringProperty(properties, SDL_PROP_FILE_DIALOG_TITLE_STRING,
                          wanted == Wanted::earlier    ? "Select the folder of your earlier copy of Disruptor Recompiled"
                          : wanted == Wanted::language ? "Select a French, German or Japanese Disruptor disc image"
                          : wanted == Wanted::sound    ? "Select a WAV sound for unlocks"
                                                       : "Select your Disruptor disc image");
    SDL_ShowFileDialogWithProperties(wanted == Wanted::earlier ? SDL_FILEDIALOG_OPENFOLDER : SDL_FILEDIALOG_OPENFILE,
                                     picked_image, nullptr, properties);
    SDL_DestroyProperties(properties);
}

void View::take_picked() {
    std::optional<std::string> path;
    Wanted wanted = Wanted::image;
    {
        std::scoped_lock lock(g_picked.mutex);
        path = std::exchange(g_picked.path, std::nullopt);
        wanted = g_picked.wanted;
    }
    if (!path) return;
    if (wanted == Wanted::language) session_.add_language_disc(from_utf8(*path));
    else if (wanted == Wanted::earlier) session_.look_at_earlier(from_utf8(*path));
    else if (wanted == Wanted::sound) take_unlock_sound(from_utf8(*path));
    else session_.take_image(from_utf8(*path));
}

void View::earlier_popup() {
    if (session_.earlier() && !ImGui::IsPopupOpen("Bring these files here?")) ImGui::OpenPopup("Bring these files here?");
    const Opacity opacity(fade_in("Bring these files here?"));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale_, 16.0f * scale_));
    const bool open = ImGui::BeginPopupModal("Bring these files here?", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleVar();
    if (!open) return;
    if (const auto& copy = session_.earlier()) {
        ImGui::TextUnformatted(("From " + utf8(copy->folder) + ", " + size_text(copy->bytes) + ":").c_str());
        for (const fs::path& entry : copy->entries) ImGui::BulletText("%s", utf8(entry).c_str());
        ImGui::Spacing();
        ImGui::TextUnformatted("They are copied, and the earlier copy stays as it is");
        ImGui::TextUnformatted("A file here that one of them replaces is kept in the backups folder first");
        ImGui::Spacing();
        if (button(icon::check, "Bring them", true)) {
            session_.bring_earlier();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (way_out("Not now")) {
            session_.keep_earlier();
            ImGui::CloseCurrentPopup();
        }
    } else {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void View::heading(const char* text) {
    ImGui::PushFont(bold_, 0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

bool View::button(const char* glyph, const char* label, bool primary) {
    const std::string text = glyph ? std::string(glyph) + "  " + label : std::string(label);
    if (primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, rgb(kRed));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, rgb(kRedHover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, rgb(kRedPressed));
        ImGui::PushStyleColor(ImGuiCol_Border, rgb(kRed));
    }
    const bool pressed = ImGui::Button(text.c_str());
    if (primary) ImGui::PopStyleColor(4);
    return pressed;
}

bool View::link(const char* label) {
    ImGui::PushFont(bold_, 0.0f);
    const bool pressed = ImGui::TextLink(label);
    ImGui::PopFont();
    return pressed;
}

void View::settings() {
    const auto labels = page_labels();
    if (page_ < 0 || page_ >= static_cast<int>(labels.size())) page_ = 0;
    const bool editable = session_.editable();
    page_title(text_of(labels[static_cast<std::size_t>(page_)]).c_str());
    if (page_ == static_cast<int>(Page::movies)) session_.visit_movies();
    const bool unreadable = !session_.settings().readable();
    if (session_.game_running()) muted("The game is running: change settings in its menu, or close it first", kAmber);
    if (!unreadable && !session_.write_failure().empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(kRedText));
        ImGui::TextUnformatted(icon::circle_alert);
        ImGui::SameLine();
        ImGui::BeginGroup();
        wrapped(text_of(session_.write_failure()));
        ImGui::EndGroup();
        ImGui::PopStyleColor();
    }
    ImGui::Spacing();
    const float padding = kRowsPadding * scale_;
    const float card = std::min(ImGui::GetContentRegionAvail().x, settings_column(scale_));
    // Rows of a file that cannot be read would show defaults as if they were the player's: the way out stands instead.
    if (unreadable) {
        unreadable_settings(card);
        // A report helps most when the file cannot be read: its steps stay on Troubleshooting.
        if (page_ == static_cast<int>(Page::troubleshooting)) {
            ImGui::Spacing();
            card_begin("report", card);
            report_steps(true);
            card_end();
        }
        return;
    }
    const bool controls = page_ == static_cast<int>(Page::controls);
    const bool bindings = page_ == static_cast<int>(Page::bindings);
    auto& active_tab = bindings ? binding_tab_ : controls_tab_;
    if (controls || bindings) {
        const auto tabs = bindings ? std::span<const char* const>(kBindingTabs) : std::span<const char* const>(kControlsTabs);
        active_tab = std::clamp(active_tab, 0, static_cast<int>(tabs.size()) - 1);
        const float gap = 12.0f * scale_;
        const float profile_width = 116.0f * scale_;
        const float available = bindings ? card - gap - profile_width : card;
        const bool tab_changed = segmented("controls tabs", &active_tab, tabs, std::min(available, 560.0f * scale_));
        if (bindings) {
            ImGui::SameLine(0.0f, gap);
            ImGui::BeginDisabled(!editable);
            if (ImGui::Button((std::string(icon::folder_open) + "  Profiles").c_str(), ImVec2(profile_width, 0))) {
                listening_.clear();
                offer_.reset();
                pad_offer_.reset();
                stop_pad_capture();
                key_note_.clear();
                pick_note_.clear();
                ImGui::OpenPopup("Profiles");
            }
            ImGui::EndDisabled();
        }
        if (tab_changed) {
            listening_.clear();
            key_note_.clear();
            pick_note_.clear();
            offer_.reset();
            pad_offer_.reset();
            pad_note_.clear();
            held_.clear();
            stop_pad_capture();
        }
        // Down from a tab with no control right under it went to the side bar's frame, nearer by ImGui's measure.
        if (segment_focused_ && (ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadDown) ||
                                 ImGui::IsKeyPressed(ImGuiKey_GamepadLStickDown)))
            enter_rows_ = true;
        ImGui::Spacing();
    }
    ImGui::PushStyleColor(ImGuiCol_ChildBg, rgb(kSurface));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, 14.0f * scale_));
    if (rows_scroll_ > 0.0f) ImGui::SetNextWindowScroll(ImVec2(0.0f, rows_scroll_));
    // Each page and each tab of Controls keeps its own place: another's scroll would open it half way down.
    ImGui::PushID(page_ * 8 + (controls || bindings ? active_tab : 0));
    // The bar's room is kept on a page too short to scroll, so the controls stand in one column on every page.
    const bool hidden_bar = !rows_scroll_bar_;
    if (hidden_bar) {
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, rgb(0, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, rgb(0, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, rgb(0, 0.0f));
    }
    // The card ends at its last row on a short page and scrolls at the page's foot on a long one.
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f),
                                        ImVec2(FLT_MAX, std::max(0.0f, ImGui::GetContentRegionAvail().y)));
    ImGui::BeginChild("rows", ImVec2(card, 0.0f),
                      ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AutoResizeY,
                      ImGuiWindowFlags_AlwaysVerticalScrollbar);
    ImGuiWindow* const rows_window = ImGui::GetCurrentWindow();
    if (hidden_bar) ImGui::PopStyleColor(3);
    if (std::exchange(enter_rows_, false)) ImGui::SetKeyboardFocusHere();
    if (page_ == static_cast<int>(Page::achievements)) achievements_account();
    if (page_ == static_cast<int>(Page::system)) disc_panel(dialog_is_open());
    rows();
    if (bindings) {
        const bool weapons = session_.settings().shown(*find_option("disruptor.number_keys")) == 1;
        if (!weapons && listening_.starts_with(kPickField)) listening_.clear();
        if (offer_ && !offer_holds()) {
            offer_.reset();
            key_note_.clear();
            pick_note_.clear();
        }
        // The game may change the keys while it runs: they are read again once the page can be edited.
        if (!editable) {
            listening_.clear();
            keys_read_ = false;
        }
        if (!keys_read_) {
            session_.load_keys();
            keys_read_ = true;
        }
        if (binding_tab_ == 0) {
            key_table();
            key_help();
        } else if (binding_tab_ == 1) {
            pad_status();
            pad_buttons();
        } else {
            if (!weapons) muted("Enable Quick Select Keys in Controls / Gameplay to use these shortcuts", kAmber);
            ImGui::BeginDisabled(!weapons);
            pick_section();
            ImGui::EndDisabled();
        }
    }
    const Page page = static_cast<Page>(page_);
    bool reset_asked = false;
    if (page == Page::troubleshooting) {
        report_steps();
    } else if (!bindings) {
        ImGui::Dummy(ImVec2(0.0f, 10.0f * scale_));
        ImGui::BeginDisabled(!editable);
        ImGui::PushStyleColor(ImGuiCol_TextLink, rgb(kMuted));
        reset_asked = ImGui::TextLink((std::string(icon::rotate_ccw) + (controls ? "  Reset this tab..." : "  Reset this page...")).c_str());
        if (editable) hand_when_hovered();
        ImGui::PopStyleColor();
        ImGui::EndDisabled();
    }
    if (!session_.game_running()) {
        ImGui::Spacing();
        muted("Changes are saved at once and apply the next time the game starts");
    }
    ImGui::Dummy(ImVec2(0.0f, 6.0f * scale_));
    rows_scroll_bar_ = ImGui::GetScrollMaxY() > 0.0f;
    rows_at_ = ImGui::GetScrollY();
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    // The wheel over the page's margins scrolls the card, as it did when the card spanned the page.
    const float wheel = ImGui::GetIO().MouseWheel;
    if (wheel != 0.0f && ImGui::IsWindowHovered() && !GImGui->WheelingWindow)
        ImGui::SetScrollY(rows_window, rows_window->Scroll.y - wheel * std::min(5.0f * ImGui::GetFontSize(), rows_window->InnerRect.GetHeight() * 0.67f));
    if (bindings) {
        const Opacity opacity(fade_in("Profiles"));
        ImGui::SetNextWindowSize(ImVec2(376.0f * scale_, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale_, 16.0f * scale_));
        const bool open = ImGui::BeginPopupModal("Profiles", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        ImGui::PopStyleVar();
        if (open) {
            ImGui::BeginDisabled(!editable);
            profiles();
            ImGui::EndDisabled();
            if (!key_note_.empty()) muted(key_note_, key_note_good_ ? kGreen : kAmber);
            ImGui::Spacing();
            if (way_out("Close") && !replacing_) ImGui::CloseCurrentPopup();
            replace_popup();
            ImGui::EndPopup();
        } else {
            replace_popup();
        }
        return;
    }
    if (reset_asked) ImGui::OpenPopup("Reset settings?");

    const Opacity opacity(fade_in("Reset settings?"));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale_, 16.0f * scale_));
    const bool open = ImGui::BeginPopupModal("Reset settings?", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleVar();
    if (open) {
        ImGui::TextUnformatted(controls ? "Restore the defaults for this tab?" : "Restore the defaults for this page?");
        ImGui::TextUnformatted("Other pages, the language, the key bindings and your saves stay as they are");
        ImGui::Spacing();
        ImGui::BeginDisabled(!session_.editable());
        if (button(icon::rotate_ccw, "Reset", true)) {
            session_.reset_page(page, controls ? controls_tab_ : -1);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (way_out("Keep")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void View::unreadable_settings(float width) {
    card_begin("unreadable", width);
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kRedText));
    ImGui::PushFont(bold_, kFontSize * 1.0625f);
    ImGui::Text("%s  settings.toml cannot be read", icon::circle_alert);
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::PushFont(nullptr, kSmallSize);
    hint_lines("It is not valid TOML, so the launcher shows no settings and writes none\n"
               "The game starts with the default settings until the file reads again\n"
               "Mend it in a text editor, or start over with the defaults\n"
               "Starting over keeps the file beside it as settings.unreadable.toml",
               ImGui::GetContentRegionAvail().x);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
    ImGui::BeginDisabled(session_.busy() || session_.game_running());
    if (button(icon::rotate_ccw, "Start over with defaults", true)) session_.start_settings_over();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (button(icon::folder_open, "Open its folder")) open_folder(session_.data());
    tooltip(utf8(session_.data() / "settings.toml").c_str());
    card_end();
}

void View::achievements_account() {
    using State = AchievementsAccount::State;
    AchievementsAccount& account = session_.achievements();
    const AchievementsAccount::Shown shown = account.shown();
    group_heading("RetroAchievements account", true);
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
    const float gap = 12.0f * scale_;
    const float room = ImGui::GetContentRegionAvail().x;
    const auto note = [&](const std::string& text, unsigned hex) {
        ImGui::PushFont(nullptr, kSmallSize);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + room);
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(hex));
        ImGui::TextUnformatted(text.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
    };
    if (shown.state == State::signed_in) {
        ImGui::AlignTextToFramePadding();
        ImGui::PushFont(bold_, kFontSize * 1.0625f);
        ImGui::TextUnformatted(("Signed in as " + shown.name).c_str());
        ImGui::PopFont();
        ImGui::SameLine(0.0f, gap);
        const std::string profile = achievements::profile_address(shown.name);
        ImGui::AlignTextToFramePadding();
        ImGui::TextLinkOpenURL((std::string(icon::external_link) + "  Profile").c_str(), profile.c_str());
        ImGui::SameLine(0.0f, gap);
        ImGui::TextLinkOpenURL((std::string(icon::external_link) + "  Disruptor's achievements").c_str(), achievements::kGamePage);
        ImGui::SameLine(0.0f, gap);
        if (button(icon::x, "Sign out")) account.sign_out();
        hand_when_hovered();
        note("The game signs in with this account", kMuted);
        note("Unlocks count as casual until RetroAchievements approves our client", kMuted);
        if (!shown.message.empty()) note(shown.message, kRedText);
        ImGui::Dummy(ImVec2(0.0f, 6.0f * scale_));
        return;
    }
    const bool waiting = shown.state == State::signing_in;
    const float sign_in = ImGui::CalcTextSize("Sign in").x + 2.0f * ImGui::GetStyle().FramePadding.x;
    const float field = std::clamp((room - sign_in - 2.0f * gap) / 2.0f, 120.0f * scale_, 220.0f * scale_);
    ImGui::BeginDisabled(waiting);
    ImGui::SetNextItemWidth(field);
    ImGui::InputTextWithHint("##account name", "Name", account_name_.data(), account_name_.size());
    ImGui::SameLine(0.0f, gap);
    ImGui::SetNextItemWidth(field);
    const bool entered = ImGui::InputTextWithHint("##account password", "Password", account_password_.data(),
                                                  account_password_.size(),
                                                  ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine(0.0f, gap);
    const bool ready = account_name_[0] != '\0' && account_password_[0] != '\0';
    ImGui::BeginDisabled(!ready);
    const bool pressed = button(nullptr, "Sign in", true);
    if (ready) hand_when_hovered();
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (ready && !waiting && (pressed || entered) && !held_off("sign in")) {
        account.sign_in(account_name_.data(), account_password_.data());
        account_password_.fill('\0');
    }
    if (waiting) note("Signing in...", kMuted);
    else if (!shown.message.empty()) note(shown.message, kRedText);
    note("The password goes to retroachievements.org and is not kept", kMuted);
    ImGui::PushFont(nullptr, kSmallSize);
    ImGui::TextLinkOpenURL((std::string(icon::external_link) + "  Make an account at retroachievements.org").c_str(),
                           "https://retroachievements.org");
    ImGui::SameLine(0.0f, gap);
    ImGui::TextLinkOpenURL((std::string(icon::external_link) + "  Disruptor's achievements").c_str(), achievements::kGamePage);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 6.0f * scale_));
}
// The unlock sound's file, a child row of Unlock sound: a WAV of the player's own, kept with their files, or the chime.
/* The crosshair over a stand-in of the game's picture, as the game draws it on this screen. */
void View::crosshair_preview() {
    const SettingsFile& file = session_.settings();
    const auto value = [&file](const char* key) { return file.shown(*find_option(key)); };
    const bool on = session_.editable() && file.applies(*find_option("disruptor.crosshair_shape"));
    const disruptor::crosshair::Style style{value("disruptor.crosshair_shape"), value("disruptor.crosshair_size"),
                                            value("disruptor.crosshair_colour"), value("disruptor.crosshair_opacity")};
    const disruptor::crosshair::ImpactStyle marker{value("disruptor.impact_size"), value("disruptor.impact_colour"),
                                                  value("disruptor.impact_opacity")};
    int height = 1080;
    if (const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay())) height = mode->h;
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 52.0f * scale_);
    const ImVec2 at = ImGui::GetCursorScreenPos(), size(192.0f * scale_, 108.0f * scale_);
    const float horizon = at.y + size.y * 0.55f, fade = on ? 1.0f : 0.35f;
    const auto shade = [fade](int r, int g, int b) { return IM_COL32(r, g, b, static_cast<int>(255 * fade)); };
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilledMultiColor(at, ImVec2(at.x + size.x, horizon), shade(34, 42, 36), shade(34, 42, 36), shade(56, 66, 56),
                                  shade(56, 66, 56));
    draw->AddRectFilledMultiColor(ImVec2(at.x, horizon), ImVec2(at.x + size.x, at.y + size.y), shade(84, 86, 96), shade(84, 86, 96),
                                  shade(126, 128, 138), shade(126, 128, 138));
    draw->AddRect(at, ImVec2(at.x + size.x, at.y + size.y), colour(kBorder));
    disruptor::crosshair::draw(draw, ImVec2(at.x + size.x * 0.5f, at.y + size.y * 0.5f), height, style, fade);
    if (value("disruptor.impact_indicator")) {
        const ImVec2 impact(at.x + size.x * 0.77f, at.y + size.y * 0.74f);
        disruptor::crosshair::draw_impact_ring(draw, impact, disruptor::crosshair::radius(height, marker.size), marker, fade);
    }
    ImGui::Dummy(size);
}

void View::unlock_sound_row() {
    const SettingsFile& file = session_.settings();
    const bool on = session_.editable() && file.shown(*find_option("disruptor.achievements_sound")) == 1;
    std::error_code error;
    const bool own = fs::is_regular_file(session_.data() / achievements::kUnlockSoundFile, error);
    const float indent = 26.0f * scale_, gap = 8.0f * scale_;
    const float row = std::min(ImGui::GetContentRegionAvail().x, kRowWidth * scale_);
    const float choose = ImGui::CalcTextSize("Choose file...").x + 2.0f * ImGui::GetStyle().FramePadding.x;
    const float plain = ImGui::CalcTextSize("Default").x + 2.0f * ImGui::GetStyle().FramePadding.x;
    ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float middle = ImGui::GetTextLineHeight() * 0.5f, left = ImGui::GetCursorPosX(), top = ImGui::GetCursorPosY();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddLineV(at.x + 9.0f * scale_, at.y - 8.0f * scale_, at.y + middle, colour(kBorder), scale_);
    draw->AddLineH(at.x + 9.0f * scale_, at.x + 19.0f * scale_, at.y + middle, colour(kBorder), scale_);
    ImGui::SetCursorPosX(left + indent);
    ImGui::BeginDisabled(!on);
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 3.0f * scale_));
    ImGui::PushFont(bold_, kFontSize * 1.125f);
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(0xffffff));
    ImGui::TextUnformatted("Sound file");
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 1.0f * scale_));
    const float text_width = row - indent - choose - plain - gap - 24.0f * scale_;
    ImGui::PushFont(nullptr, kSmallSize);
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kHint));
    hint_lines(own ? "A WAV of your own rings at each unlock" : "The chime, or a WAV of your own up to 10 seconds", text_width);
    ImGui::PopStyleColor();
    if (!sound_note_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(sound_note_good_ ? kGreen : kAmber));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + text_width);
        ImGui::TextWrapped("%s", sound_note_.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
    ImGui::PopFont();
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    const float bottom = ImGui::GetCursorPosY();
    ImGui::SetCursorPos(ImVec2(left + row - choose - gap - plain, top + 2.0f * scale_));
    if (ImGui::Button("Choose file...")) pick(Wanted::sound);
    if (on) hand_when_hovered();
    ImGui::SameLine(0.0f, gap);
    ImGui::BeginDisabled(!own);
    if (ImGui::Button("Default")) default_unlock_sound();
    if (on && own) hand_when_hovered();
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::SetCursorPos(ImVec2(left, std::max(bottom, ImGui::GetCursorPosY())));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

void View::take_unlock_sound(const fs::path& chosen) {
    const std::string refused = achievements::keep_unlock_sound(chosen, session_.data());
    sound_note_good_ = refused.empty();
    sound_note_ = utf8(chosen.filename()) + (refused.empty() ? std::string(" rings at each unlock") : ": " + refused);
}

void View::default_unlock_sound() {
    sound_note_good_ = achievements::drop_unlock_sound(session_.data());
    sound_note_ = sound_note_good_ ? "The chime rings at each unlock again" : "The sound could not be taken away";
}

void View::report_steps(bool first) {
    group_heading("Report a problem", first);
    ImGui::Dummy(ImVec2(0.0f, 6.0f * scale_));
    const bool logging = session_.settings().shown(*find_option("disruptor.detailed_logging")) != 0;
    static constexpr const char* steps[] = {"Switch on Detailed logging", "Play until the problem shows", "Close the game",
                                            "Press Report a problem below"};
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float radius = 11.0f * scale_;
    for (std::size_t index = 0; index < std::size(steps); ++index) {
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const ImVec2 centre = at + ImVec2(radius, ImGui::GetFrameHeight() * 0.5f);
        const bool done = index == 0 && logging;
        draw->AddCircleFilled(centre, radius, colour(done ? kRed : kRaised));
        draw->AddCircle(centre, radius, colour(done ? kRed : kBorder), 0, scale_);
        const std::string mark = done ? std::string(icon::check) : std::to_string(index + 1);
        ImFont* font = bold_;
        const float size = ImGui::GetFontSize() * 0.9f;
        const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, mark.c_str());
        draw->AddText(font, size, centre - ImVec2(extent.x * 0.5f, extent.y * 0.5f), colour(0xffffff), mark.c_str());
        ImGui::SetCursorScreenPos(at + ImVec2(2.0f * radius + 12.0f * scale_, 0.0f));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(steps[index]);
        if (done) {
            ImGui::SameLine(0.0f, 10.0f * scale_);
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, rgb(kGreen));
            ImGui::TextUnformatted("On");
            ImGui::PopStyleColor();
        }
        ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
    }
    ImGui::Dummy(ImVec2(0.0f, 6.0f * scale_));
    ImGui::PushFont(nullptr, kSmallSize);
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kMuted));
    ImGui::TextUnformatted("The report holds the game's logs, your settings and a note of the system");
    ImGui::TextUnformatted("User names are cut out of the paths in it");
    ImGui::TextUnformatted("Your disc image, BIOS and saves are never included");
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 8.0f * scale_));
    if (button(icon::bug, "Report a problem", true) && !held_off("report")) session_.make_problem_report();
    hand_when_hovered();
    tooltip("Saves the report and shows it in its folder");
    ImGui::SameLine(0.0f, 18.0f * scale_);
    ImGui::AlignTextToFramePadding();
    ImGui::TextLinkOpenURL((std::string(icon::external_link) + "  Open the bug tracker").c_str(),
                           kIssuesPage);
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
}

void View::page_title(const char* text) {
    ImGui::PushFont(bold_, kFontSize * 1.45f);
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kRed));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void View::group_heading(const char* name, bool first) {
    if (!first) ImGui::Dummy(ImVec2(0.0f, 9.0f * scale_));
    std::string heading(name);
    for (char& letter : heading) letter = static_cast<char>(std::toupper(static_cast<unsigned char>(letter)));
    ImGui::PushFont(bold_, kFontSize);
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kRed));
    ImGui::TextUnformatted(heading.c_str());
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

namespace {

constexpr std::string_view kSecondField = "second.";

// What the page listens on for a field's first or second key, and back.
std::string slot_name(const KeySlot& slot) { return (slot.which ? std::string(kSecondField) : std::string()) + slot.field; }
KeySlot slot_of(std::string_view name) {
    if (name.starts_with(kSecondField)) return {std::string(name.substr(kSecondField.size())), 1};
    return {std::string(name), 0};
}

std::string pick_field(std::size_t row, std::size_t which) {
    return std::string(kPickField) + std::to_string(row) + "." + std::to_string(which);
}

bool parse_pick_field(std::string_view field, std::size_t& row, std::size_t& which) {
    if (!field.starts_with(kPickField)) return false;
    const char* end = field.data() + field.size();
    const auto parsed = std::from_chars(field.data() + kPickField.size(), end, row);
    if (parsed.ec != std::errc() || parsed.ptr == end || *parsed.ptr != '.') return false;
    return std::from_chars(parsed.ptr + 1, end, which).ec == std::errc() && row < settings::pick_count && which < 2;
}
// The fields of the Controls page's actions, which name a key's owner before the fields it does not show.
std::vector<std::size_t> shown_fields() {
    std::vector<std::size_t> fields;
    for (const KeyAction& action : key_actions())
        fields.push_back(static_cast<std::size_t>(
            std::find(settings::key_fields.begin(), settings::key_fields.end(), std::string_view(action.field)) -
            settings::key_fields.begin()));
    return fields;
}

std::string field_label(std::size_t field) {
    const std::string_view name = settings::key_fields[field];
    for (const KeyAction& action : key_actions())
        if (name == action.field) return action.label;
    constexpr std::pair<std::string_view, const char*> unshown[] = {
        {"l3", "L3"}, {"r3", "R3"}, {"ls_up", "Left stick up"}, {"ls_down", "Left stick down"}, {"ls_left", "Left stick left"},
        {"ls_right", "Left stick right"}, {"rs_up", "Right stick up"}, {"rs_down", "Right stick down"},
        {"rs_left", "Right stick left"}, {"rs_right", "Right stick right"}};
    for (const auto& [unshown_field, label] : unshown)
        if (name == unshown_field) return label;
    return std::string(name);
}

std::string field_label(std::string_view field) {
    const auto index = settings::key_field(field);
    return index ? field_label(*index) : std::string(field);
}

bool shown_on_page(std::size_t field) {
    const std::vector<std::size_t> fields = shown_fields();
    return std::find(fields.begin(), fields.end(), field) != fields.end();
}

} // namespace

settings::PickKeys View::pick_keys() const {
    return settings::pick_keys_from(session_.settings().pick_lists(), [](std::string_view name) {
        return SDL_GetScancodeFromName(std::string(name).c_str()) != SDL_SCANCODE_UNKNOWN;
    });
}

KeyBindings View::played_keys() const {
    KeyBindings played = session_.keys();
    played.use(settings::layout_for_scheme(played.layout(), session_.settings().shown(*find_option("disruptor.modern_controls")) == 1));
    return played;
}

void View::pick_table(const char* heading, std::size_t first, std::size_t count, const KeyBindings& held) {
    const settings::PickKeys keys = pick_keys();
    // The names' column is as wide in both tables, so the weapons' and the powers' keys stand in one line.
    float label_width = 0.0f;
    for (const char* name : settings::pick_names) label_width = std::max(label_width, ImGui::CalcTextSize(name).x);
    // A key's column is as wide as its longest text needs. Both halves side by side only where they fit.
    const float padding = 2.0f * ImGui::GetStyle().FramePadding.x + 4.0f * scale_;
    float key_width = ImGui::CalcTextSize("Press a key").x + padding;
    for (const auto& pair : keys)
        for (const std::string& name : pair) key_width = std::max(key_width, ImGui::CalcTextSize(name.c_str()).x + padding);
    // Rows of keys 36 px apart: a key button stays a full 30 px target.
    const ImVec2 cells(4.0f * scale_, 3.0f * scale_);
    const float gap = 8.0f * scale_, between = 16.0f * scale_;
    const float side_width = label_width + gap + 2.0f * key_width + 6.0f * cells.x;
    const bool two_sides = 2.0f * side_width + between + 4.0f * cells.x <= ImGui::GetContentRegionAvail().x;
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX;
    ImGui::PushID(heading);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, cells);
    const bool table = ImGui::BeginTable("picks", two_sides ? 7 : 3, flags);
    if (!table) {
        ImGui::PopStyleVar();
        ImGui::PopID();
        return;
    }
    for (int side = 0; side < (two_sides ? 2 : 1); ++side) {
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, label_width + gap);
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, key_width);
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, key_width);
        if (side == 0 && two_sides) ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, between);
    }
    const std::size_t rows = two_sides ? (count + 1) / 2 : count;
    for (std::size_t line = 0; line < rows; ++line) {
        ImGui::TableNextRow();
        for (const std::size_t at : {line, line + rows}) {
            if (at >= count) continue;
            const std::size_t row = first + at;
            const int base = at == line ? 0 : 4;
            ImGui::TableSetColumnIndex(base);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(settings::pick_names[row]);
            for (std::size_t which = 0; which < 2; ++which) {
                ImGui::TableSetColumnIndex(base + 1 + static_cast<int>(which));
                const std::string field = pick_field(row, which);
                const std::string& name = keys[row][which];
                const bool waiting = listening_ == field;
                const auto owner = waiting ? std::nullopt : held.holder(name);
                const std::string label = waiting ? std::string("Press a key") : settings::no_key(name) ? std::string("-") : name;
                ImGui::PushID(field.c_str());
                if (waiting) ImGui::PushStyleColor(ImGuiCol_Border, rgb(kRed));
                if (owner) ImGui::PushStyleColor(ImGuiCol_Text, rgb(kFaint));
                if (ImGui::Button((label + "###key").c_str(), ImVec2(-FLT_MIN, 0.0f))) {
                    listening_ = waiting ? std::string() : field;
                    stop_pad_capture();
                    key_note_.clear();
                    pick_note_.clear();
                    offer_.reset();
                }
                if (owner) ImGui::PopStyleColor();
                if (waiting) ImGui::PopStyleColor();
                hand_when_hovered();
                if (owner) tooltip((name + " is on " + field_label(owner->field) + "\nOnly that action takes it").c_str());
                ImGui::PopID();
            }
        }
    }
    ImGui::EndTable();
    ImGui::PopStyleVar();
    ImGui::PopID();
}

void View::pick_section() {
    const KeyBindings held = played_keys();
    ImGui::BeginDisabled(!session_.editable());
    group_heading("Weapons", true);
    pick_table("Weapons", 0, settings::weapon_count, held);
    group_heading("Psionics", false);
    pick_table("Psionics", settings::weapon_count, settings::psionic_count, held);
    ImGui::PushFont(nullptr, kSmallSize);
    if (!pick_note_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(kAmber));
        wrapped(pick_note_);
        ImGui::PopStyleColor();
        if (offer_ && offer_->target.starts_with(kPickField)) offer_actions();
    }
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
    const bool default_picks = pick_keys() == settings::default_pick_keys();
    ImGui::BeginDisabled(default_picks);
    if (button(icon::rotate_ccw, "Default weapon and psionic keys")) ask_to_replace(Replacing::picks);
    ImGui::EndDisabled();
    if (default_picks) tooltip("These are the default keys already");
    ImGui::EndDisabled();
    ImGui::Dummy(ImVec2(0.0f, 6.0f * scale_));
}

bool View::offer_holds() const {
    const SettingsFile& file = session_.settings();
    if (!offer_) return false;
    if ((offer_->owner.starts_with(kPickField) || offer_->target.starts_with(kPickField)) &&
        !file.shown(*find_option("disruptor.number_keys"))) return false;
    const auto holder = played_keys().holder(offer_->key);
    if (!offer_->owner.starts_with(kPickField)) return holder && slot_name(*holder) == offer_->owner;
    const auto pick = settings::pick_with(pick_keys(), offer_->key);
    return !holder && pick && pick_field(pick->row, pick->which) == offer_->owner;
}

void View::take_offer() {
    const bool holds = offer_holds();
    const Offer offer = *std::exchange(offer_, std::nullopt);
    key_note_.clear();
    pick_note_.clear();
    if (!holds) return;
    KeyBindings& keys = session_.keys();
    const KeyLayout before = played_keys().layout(), before_second = keys.second();
    keys.use(before);
    settings::PickKeys picks = pick_keys();
    std::size_t row = 0, which = 0;
    if (parse_pick_field(offer.target, row, which)) {
        if (offer.owner.starts_with(kPickField)) {
            settings::change_pick_key(picks, row, which, offer.key, keys.layout(), shown_fields(), keys.second());
        } else {
            const KeySlot owner = slot_of(offer.owner);
            give_to_pick(keys, picks, row, which, owner.field, owner.which);
        }
    } else {
        const KeySlot target = slot_of(offer.target);
        if (offer.owner.starts_with(kPickField)) give_to_action(keys, picks, target.field, offer.key, target.which);
        else {
            keys.assign(target.field, target.which, offer.key);
            session_.save_keys();
            return;
        }
    }
    session_.store_keys(before, picks, before_second);
}

void View::offer_actions() {
    if (ImGui::Button("Reassign")) {
        if (pad_offer_) {
            auto change = *std::exchange(pad_offer_, std::nullopt);
            if (session_.pads().source(change.owner) == change.key) {
                session_.pads().assign(change.target, change.key);
                session_.save_pads();
            }
            pad_note_.clear();
        } else if (offer_) take_offer();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) {
        offer_.reset();
        pad_offer_.reset();
        key_note_.clear();
        pad_note_.clear();
        pick_note_.clear();
    }
}

void View::profiles() {
    const auto file = [this](int slot) { return session_.data() / ("keys-" + std::to_string(slot) + ".ini"); };
    muted("Keyboard, mouse buttons and Quick Select");
    muted("Controller bindings stay unchanged");
    ImGui::Spacing();
    for (int slot = 1; slot <= 2; ++slot) {
        ImGui::PushID(slot);
        const std::string number = std::to_string(slot);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Profile %d", slot);
        ImGui::SameLine(96.0f * scale_);
        std::error_code missing;
        const bool there = std::filesystem::exists(file(slot), missing);
        if (ImGui::Button("Save", ImVec2(116.0f * scale_, 0))) {
            if (there) ask_to_replace(slot == 1 ? Replacing::profile_1 : Replacing::profile_2);
            else store_profile(slot);
        }
        hand_when_hovered();
        tooltip(there ? "Replace this profile with the current bindings" : "Save the current bindings to this slot");
        ImGui::SameLine(0.0f, 6.0f * scale_);
        ImGui::BeginDisabled(!there);
        if (ImGui::Button("Load", ImVec2(116.0f * scale_, 0))) {
            const auto profile = load_profile(file(slot), [](std::string_view name) {
                return SDL_GetScancodeFromName(std::string(name).c_str()) != SDL_SCANCODE_UNKNOWN;
            });
            bool used = false;
            if (profile) {
                const KeyLayout undo = session_.keys().layout(), undo_second = session_.keys().second();
                session_.keys().use(profile->layout);
                if (profile->second) session_.keys().use_second(*profile->second);
                used = session_.store_keys(undo, profile->picks, undo_second);
            }
            key_note_good_ = used;
            key_note_ = "Profile " + number + (used ? " is in use" : profile ? " could not be used" : " could not be read");
            if (used) pick_note_.clear();
            offer_.reset();
        }
        if (there) hand_when_hovered();
        ImGui::EndDisabled();
        ImGui::PopID();
    }
}

void View::store_profile(int slot) {
    const std::string number = std::to_string(slot);
    const KeyProfile profile{played_keys().layout(), pick_keys(), session_.keys().second()};
    const bool saved = save_profile(session_.data() / ("keys-" + number + ".ini"), profile);
    key_note_ = saved ? "The keys are in profile " + number : "Profile " + number + " could not be written";
    key_note_good_ = saved;
    offer_.reset();
}

void View::ask_to_replace(Replacing what) {
    replacing_ = what;
    replace_asked_ = true;
}

void View::replace_popup() {
    if (std::exchange(replace_asked_, false)) ImGui::OpenPopup("###replace");
    if (!replacing_) return;
    const Replacing what = *replacing_;
    const bool modern = session_.settings().shown(*find_option("disruptor.modern_controls")) == 1;
    const bool profile = what == Replacing::profile_1 || what == Replacing::profile_2;
    const std::string slot = what == Replacing::profile_1 ? "1" : "2";
    const std::string title = what == Replacing::keys      ? "Use the default keys?"
                              : what == Replacing::picks   ? "Use the default weapon and power keys?"
                              : what == Replacing::buttons ? "Use the default gamepad buttons?"
                                                           : "Replace profile " + slot + "?";
    const std::string lines =
        what == Replacing::keys      ? std::string("Keyboard & Mouse goes back to the ") + (modern ? "Modern" : "Classic") +
                                           " scheme's own keys\nKeys you set yourself there are replaced\n"
                                           "The weapon and power keys and both profiles stay as they are"
        : what == Replacing::picks   ? "Weapons go back to 1 to 9 and 0, on the keypad too\nPowers go back to no keys\n"
                                       "Keys you set yourself for them are replaced"
        : what == Replacing::buttons ? "Every action on the Controller tab goes back to its own button\n"
                                       "Buttons you set yourself are replaced\nThe stick dead zone stays as it is"
                                     : "Profile " + slot + " holds keys saved earlier\nYour current keyboard, mouse and Quick Select bindings will replace them";
    const Opacity opacity(fade_in("###replace"));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * scale_, 16.0f * scale_));
    const bool open = ImGui::BeginPopupModal((title + "###replace").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleVar();
    if (!open) return;
    ImGui::TextUnformatted(lines.c_str());
    ImGui::Spacing();
    ImGui::BeginDisabled(!session_.editable());
    if (button(icon::rotate_ccw, profile ? "Replace" : "Use the defaults", true)) {
        switch (what) {
        case Replacing::keys:
            session_.keys().use(settings::layout_of(modern ? settings::modern_keys : settings::classic_keys));
            session_.keys().use_second(settings::default_second_keys(modern));
            session_.save_keys();
            key_note_.clear();
            break;
        case Replacing::picks:
            session_.set_pick_keys(settings::default_pick_keys());
            pick_note_.clear();
            break;
        case Replacing::buttons:
            stop_pad_capture();
            session_.pads().use_defaults();
            session_.save_pads();
            pad_note_.clear();
            break;
        case Replacing::profile_1:
        case Replacing::profile_2: store_profile(what == Replacing::profile_1 ? 1 : 2); break;
        }
        replacing_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (way_out("Keep")) {
        replacing_.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void View::take_pick_key(const std::string& field, const std::string& name) {
    using Kind = settings::PickKeyChange::Kind;
    std::size_t row = 0, which = 0;
    if (!parse_pick_field(field, row, which)) return;
    const KeyBindings held = played_keys();
    settings::PickKeys keys = pick_keys();
    const settings::PickKeyChange change =
        settings::change_pick_key(keys, row, which, name, held.layout(), shown_fields(), held.second());
    switch (change.kind) {
    case Kind::fixed: pick_note_ = name + " is one of the fixed keys under Keys"; return;
    case Kind::modifier: pick_note_ = "Shift, Ctrl, Alt and the system key pick nothing"; return;
    case Kind::taken:
        pick_note_ = name + " is on " + field_label(change.field);
        offer_ = Offer{name, field, slot_name({settings::key_fields[change.field], change.column})};
        return;
    case Kind::unchanged: return;
    case Kind::cleared:
    case Kind::assigned: break;
    }
    if (change.swapped) {
        pick_note_ = name + " is assigned to " + settings::pick_names[change.swapped->row];
        offer_ = Offer{name, field, pick_field(change.swapped->row, change.swapped->which)};
        return;
    }
    session_.set_pick_keys(keys);
}

void View::key_table() {
    const SettingsFile& file = session_.settings();
    const bool modern = file.shown(*find_option("disruptor.modern_controls")) == 1;
    const bool editable = session_.editable();
    const KeyBindings played = played_keys();
    ImGui::BeginDisabled(!editable);
    const auto actions = key_actions();
    float label_width = 0.0f;
    for (const KeyAction& action : actions) label_width = std::max(label_width, ImGui::CalcTextSize(action.label).x);
    constexpr int columns = 3;
    const float padding = 2.0f * ImGui::GetStyle().FramePadding.x + 4.0f * scale_;
    float key_width = ImGui::CalcTextSize("Press a key").x + padding;
    for (const KeyLayout* column : {&played.layout(), &played.second()})
        for (const std::string& name : *column) key_width = std::max(key_width, ImGui::CalcTextSize(name.c_str()).x + padding);
    for (const auto& [name, number] : settings::mouse_buttons) key_width = std::max(key_width, ImGui::CalcTextSize(name).x + padding);
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX;
    // The two halves stand side by side where they fit, one under the other in a narrow window.
    const ImVec2 cells(4.0f * scale_, 3.0f * scale_);
    const float half_width = label_width + 12.0f * scale_ + 2.0f * key_width + 2.0f * cells.x * static_cast<float>(columns);
    const bool side_by_side = 2.0f * half_width + 28.0f * scale_ + 2.0f * cells.x <= ImGui::GetContentRegionAvail().x;
    const int pairs = side_by_side ? 2 : 1;
    // A key button: a click waits for a key, and a second key that waits takes the mouse button that clicks it.
    const auto key_button = [&](const KeyAction& action, std::size_t which) {
        const std::string listen = slot_name({action.field, which});
        const bool waiting = listening_ == listen;
        const std::string name = played.key(action.field, which);
        const std::string label = waiting ? std::string("Press a key") : settings::no_key(name) ? std::string("-") : name;
        ImGui::PushID(listen.c_str());
        if (waiting) ImGui::PushStyleColor(ImGuiCol_Border, rgb(kRed));
        if (ImGui::Button((label + "###key").c_str(), ImVec2(-FLT_MIN, 0.0f))) {
            if (waiting && which == 1 && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                take_key("Left click");
            } else {
                listening_ = waiting ? std::string() : listen;
                stop_pad_capture();
                key_note_.clear();
                pick_note_.clear();
                offer_.reset();
            }
        }
        if (waiting && ImGui::IsItemHovered())
            for (const auto [button, mouse] : {std::pair{static_cast<int>(ImGuiMouseButton_Right), "Right click"},
                                               std::pair{3, "Mouse 4"}, std::pair{4, "Mouse 5"}})
                if (ImGui::IsMouseClicked(button)) take_key(mouse);
        if (waiting) ImGui::PopStyleColor();
        hand_when_hovered();
        ImGui::PopID();
    };
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, cells);
    if (ImGui::BeginTable("keys", columns * pairs + (side_by_side ? 1 : 0), flags)) {
        for (int pair = 0; pair < pairs; ++pair) {
            ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, label_width + 12.0f * scale_);
            ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, key_width);
            ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, key_width);
            if (pair == 0 && side_by_side) ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, 28.0f * scale_);
        }
        const std::size_t half = side_by_side ? (actions.size() + 1) / 2 : actions.size();
        for (std::size_t row = 0; row < half; ++row) {
            ImGui::TableNextRow();
            for (const std::size_t index : {row, row + half}) {
                if (index >= actions.size()) continue;
                const int base = index == row ? 0 : columns + 1;
                const KeyAction& action = actions[index];
                ImGui::TableSetColumnIndex(base);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(action.label);
                for (const std::size_t which : {0u, 1u}) {
                    ImGui::TableSetColumnIndex(base + 1 + static_cast<int>(which));
                    key_button(action, which);
                }
            }
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    if (!key_note_.empty()) {
        ImGui::PushFont(nullptr, kSmallSize);
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(key_note_good_ ? kGreen : kAmber));
        wrapped(key_note_);
        ImGui::PopStyleColor();
        if (offer_ && !offer_->target.starts_with(kPickField)) offer_actions();
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
    const bool default_keys = played.layout() == settings::layout_of(modern ? settings::modern_keys : settings::classic_keys) &&
                              played.second() == settings::default_second_keys(modern);
    ImGui::BeginDisabled(default_keys);
    if (button(icon::rotate_ccw, "Default keys")) ask_to_replace(Replacing::keys);
    ImGui::EndDisabled();
    if (default_keys) tooltip("These are the scheme's own keys already");
    ImGui::EndDisabled();
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
}

void View::key_help() {
    const SettingsFile& file = session_.settings();
    const bool modern = file.shown(*find_option("disruptor.modern_controls")) == 1;
    const bool weapons = file.shown(*find_option("disruptor.number_keys")) == 1;
    ImGui::BeginDisabled(!session_.editable());
    ImGui::PushFont(nullptr, kSmallSize);
    ImGui::Dummy(ImVec2(0.0f, 8.0f * scale_));
    const float width = ImGui::GetContentRegionAvail().x;
    std::string fixed = "Fixed keys: ";
    for (const FixedKey& key : fixed_keys()) fixed += std::string(fixed.ends_with(": ") ? "" : ", ") + key.keys;
    std::string info = "Change a key: Click it and press a new one\nEscape: Cancel\nDelete: Remove the key\n"
                       "Mouse: Use the second column\n" + fixed;
    if (modern) info += weapons ? "\nUnbound arrows also move unless assigned to a shortcut" : "\nUnbound arrows also move";
    setting_info("key-help", "Choose a slot and press a key", info, width, session_.editable(), nullptr);
    ImGui::PopFont();
    ImGui::EndDisabled();
}

void View::pad_status() {
    if (!pads_tried_) {
        pads_tried_ = true;
        pads_ = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    }
    std::string names;
    if (pads_dirty_) {
        pads_dirty_ = false;
        pad_count_ = 0;
        pad_family_ = settings::PadFamily::xbox;
        if (pads_) {
            SDL_JoystickID* pads = SDL_GetGamepads(&pad_count_);
            for (int index = 0; pads && index < pad_count_; ++index) {
                const char* name = SDL_GetGamepadNameForID(pads[index]);
                names += std::string(index ? ", " : "") + (name ? name : "Gamepad");
                if (!index || pads[index] == pad_in_use_.id())
                    pad_family_ = settings::family_of(SDL_GetGamepadTypeForID(pads[index]));
            }
            SDL_free(pads);
        }
        if (pretend_pad_ && !pad_count_) {
            pad_count_ = 1;
            names = "Virtual gamepad";
        }
        pad_names_ = std::move(names);
    }
    const int count = pad_count_;
    std::string device = session_.settings().player_device();
    for (char& letter : device) letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
    const bool beside = device.empty() || device == "keyboard+gamepad";
    std::string status = count ? "Connected: " + pad_names_ : std::string("No gamepad connected");
    if (!beside) status += "\nsettings.toml gives Player 1 the device \"" + session_.settings().player_device() + "\"";
    ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(count && beside ? kGreen : kMuted));
    wrapped(status);
    ImGui::PopStyleColor();
}

void View::pad_buttons() {
    const bool editable = session_.editable();
    if (!editable) {
        stop_pad_capture();
        pad_map_read_ = false;
    }
    if (!pad_map_read_) {
        session_.pads().load();
        pad_map_read_ = true;
    }
    int count = pad_count_;
    if (count == 0) stop_pad_capture();
    const auto& actions = settings::pad_actions;
    float label_width = 0.0f;
    for (const settings::PadAction& action : actions) label_width = std::max(label_width, ImGui::CalcTextSize(action.action).x);
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
    ImGui::BeginDisabled(!editable);
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX;
    const float key_width = std::max(110.0f * scale_, ImGui::CalcTextSize("Press a button").x + 2.0f * ImGui::GetStyle().FramePadding.x + 10.0f * scale_);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(ImGui::GetStyle().CellPadding.x, 3.0f * scale_));
    if (ImGui::BeginTable("pad buttons", 5, flags)) {
        for (int pair = 0; pair < 2; ++pair) {
            ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, label_width + 12.0f * scale_);
            ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, key_width);
            if (pair == 0) ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, 28.0f * scale_);
        }
        const std::size_t half = (actions.size() + 1) / 2;
        for (std::size_t row = 0; row < half; ++row) {
            ImGui::TableNextRow();
            for (const std::size_t index : {row, row + half}) {
                if (index >= actions.size()) continue;
                const int base = index == row ? 0 : 3;
                const settings::PadAction& action = actions[index];
                ImGui::TableSetColumnIndex(base);
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(action.action);
                ImGui::TableSetColumnIndex(base + 1);
                const bool waiting = listening_pad_ == action.field;
                const std::string label = waiting ? std::string("Press a button") : pad_name(session_.pads().source(action.field));
                ImGui::PushID(action.field);
                ImGui::BeginDisabled(count == 0);
                if (waiting) ImGui::PushStyleColor(ImGuiCol_Border, rgb(kRed));
                if (ImGui::Button((label + "###key").c_str(), ImVec2(-FLT_MIN, 0.0f))) {
                    stop_pad_capture();
                    if (!waiting) {
                        listening_.clear();
                        listening_pad_ = action.field;
                        SDL_JoystickID* pads = SDL_GetGamepads(&count);
                        for (int at = 0; pads && at < count; ++at)
                            if (SDL_Gamepad* pad = SDL_OpenGamepad(pads[at])) capture_pads_.push_back(pad);
                        SDL_free(pads);
                        // A trigger held as the wait begins counts only once it has been let go.
                        SDL_UpdateGamepads();
                        trigger_armed_.clear();
                        for (SDL_Gamepad* pad : capture_pads_)
                            trigger_armed_[SDL_GetGamepadID(pad)] = {
                                SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) < kTriggerReleased,
                                SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) < kTriggerReleased};
                    }
                    pad_note_.clear();
                    pad_offer_.reset();
                }
                if (waiting) ImGui::PopStyleColor();
                hand_when_hovered();
                ImGui::EndDisabled();
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar();
    ImGui::PushFont(nullptr, kSmallSize);
    if (!pad_note_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(kAmber));
        wrapped(pad_note_);
        ImGui::PopStyleColor();
        if (pad_offer_) offer_actions();
    }
    ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
    const float width = ImGui::GetContentRegionAvail().x;
    std::string lines;
    for (const settings::StickUse& stick : settings::stick_uses(session_.settings().shown(*find_option("disruptor.stick_layout"))))
        lines += std::string(stick.use) + ": " + stick.where + "\n";
    hint_lines(lines + (count ? "Change a button: Click it, then press the new one on the gamepad\n  Escape cancels"
                              : "Change a button: Connect a gamepad first\n  Then click the button and press the new one"),
               width);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
    const bool default_buttons = session_.pads().uses_defaults();
    ImGui::BeginDisabled(default_buttons);
    if (button(icon::rotate_ccw, "Default buttons")) ask_to_replace(Replacing::buttons);
    ImGui::EndDisabled();
    if (default_buttons) tooltip("These are the default buttons already");
    ImGui::EndDisabled();
    ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
}

void View::stop_pad_capture() {
    listening_pad_.clear();
    trigger_armed_.clear();
    for (SDL_Gamepad* pad : capture_pads_) SDL_CloseGamepad(pad);
    capture_pads_.clear();
}

void View::take_pad_button(int button) {
    pad_quiet_ = true;
    switch (button) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return finish_pad("a");
    case SDL_GAMEPAD_BUTTON_EAST: return finish_pad("b");
    case SDL_GAMEPAD_BUTTON_WEST: return finish_pad("x");
    case SDL_GAMEPAD_BUTTON_NORTH: return finish_pad("y");
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return finish_pad("leftshoulder");
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return finish_pad("rightshoulder");
    case SDL_GAMEPAD_BUTTON_BACK: return finish_pad("back");
    case SDL_GAMEPAD_BUTTON_START: return finish_pad("start");
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return finish_pad("leftstick");
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return finish_pad("rightstick");
    case SDL_GAMEPAD_BUTTON_DPAD_UP:
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: pad_note_ = "The D-pad stays on moving and turning"; return;
    default: pad_note_ = "The game does not read that button"; return;
    }
}

void View::take_pad_axis(std::uint32_t pad, int axis, int value) {
    pad_quiet_ = true;
    const int side = axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? 0 : axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER ? 1 : -1;
    const auto found = trigger_armed_.find(pad);
    if (side < 0 || found == trigger_armed_.end()) return;
    bool& armed = found->second[static_cast<std::size_t>(side)];
    if (value < kTriggerReleased) armed = true;
    else if (value >= kTriggerPressed && armed) finish_pad(side ? "righttrigger" : "lefttrigger");
}

std::string View::pad_name(const std::string& source) const {
    if (source.empty()) return "-";
    const settings::PadSource* known = settings::pad_source(source);
    return known ? std::string(settings::printed(*known, pad_family_)) : source;
}

void View::finish_pad(const std::string& source) {
    const std::string field = listening_pad_;
    stop_pad_capture();
    if (field.empty() || !session_.editable()) return;
    PadBindings& pads = session_.pads();
    pad_note_.clear();
    for (const auto& action : settings::pad_actions) {
        if (field == action.field || pads.source(action.field) != source) continue;
        pad_note_ = pad_name(source) + " is assigned to " + action.action;
        pad_offer_ = Offer{source, field, action.field};
        return;
    }
    pads.assign(field, source);
    session_.save_pads();
}

const View::Hint& View::hint_for(std::string_view text) {
    // Kept, so that rich() gives a link the same ID on the frame it is pressed and the frame it is let go.
    auto known = hints_.find(text);
    if (known == hints_.end()) {
        Hint hint;
        // Lines the game's menu needs and that every launcher page says once at its head.
        static constexpr std::string_view said_at_head[] = {"Takes effect when the game starts",
                                                            "The driver's part starts with the next launch"};
        for (std::string_view rest = text;;) {
            const std::size_t end = rest.find('\n');
            const std::string_view part = rest.substr(0, end);
            if (std::ranges::find(said_at_head, part) == std::end(said_at_head)) {
                HintLine line;
                line.goes_on = part.starts_with("  ");
                const std::string_view body = line.goes_on ? part.substr(2) : part;
                if (const std::size_t name = line.goes_on ? 0 : settings::choice_name(body)) {
                    line.whole.push_back({Style::bold, std::string(body.substr(0, name)), {}});
                    const Line after = parse_inline(body.substr(name));
                    line.whole.insert(line.whole.end(), after.begin(), after.end());
                    line.name.push_back({Style::bold, std::string(body.substr(0, name - 1)), {}});
                    line.rest = parse_inline(body.substr(std::min(body.find_first_not_of(' ', name), body.size())));
                } else if (!body.empty()) {
                    line.whole = line.rest = parse_inline(body);
                }
                hint.columns = hint.columns || line.goes_on;
                hint.lines.push_back(std::move(line));
            }
            if (end == std::string_view::npos) break;
            rest.remove_prefix(end + 1);
        }
        known = hints_.emplace(std::string(text), std::move(hint)).first;
    }
    return known->second;
}

float View::hint_line_width(const Line& line) const {
    float width = 0.0f;
    for (const Span& span : line) {
        ImFont* font = span.style == Style::bold || span.style == Style::link || span.style == Style::lead ? bold_ : body_;
        width += font->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, span.text.data(), span.text.data() + span.text.size()).x;
        if (span.style == Style::code) width += 2.0f * std::round(4.0f * scale_);
    }
    return width;
}

float View::hint_column_width(const Hint& hint, bool aligned) const {
    float column = 0.0f;
    for (const HintLine& line : hint.lines) column = std::max(column, hint_line_width(line.name));
    if (column > 0.0f) column = std::max(column, aligned ? 88.0f * scale_ : 0.0f) + (aligned ? 18.0f : 12.0f) * scale_;
    return column;
}

float View::hint_required_width(std::string_view text, bool aligned) {
    const Hint& hint = hint_for(text);
    const bool columns = hint.columns || aligned;
    const float column = columns ? hint_column_width(hint, aligned) : 0.0f;
    float width = 0.0f;
    for (const HintLine& line : hint.lines)
        width = std::max(width, columns && (!line.name.empty() || line.goes_on)
            ? column + hint_line_width(line.rest) : hint_line_width(line.whole));
    return width;
}

void View::hint_lines(std::string_view text, float width, bool aligned) {
    const Hint& hint = hint_for(text);
    const float column = hint.columns || aligned ? hint_column_width(hint, aligned) : 0.0f;
    const bool columns = (hint.columns || aligned) && column < width;
    // One fact a line, so the lines are a list rather than a paragraph: 21 px apart at 15 px, where they were 25.
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 1.0f * scale_));
    bool first = true;
    for (const HintLine& line : hint.lines) {
        // An empty line parts the groups of a longer text by a little room, not by a line's height.
        if (line.whole.empty() && !line.goes_on) {
            ImGui::Dummy(ImVec2(0.0f, 5.0f * scale_));
            continue;
        }
        if (hint.columns && !aligned && !line.goes_on && !std::exchange(first, false)) ImGui::Dummy(ImVec2(0.0f, 4.0f * scale_));
        const bool caution = aligned && !line.name.empty() &&
            (line.name.front().text == "Recommended" || line.name.front().text == "Cost");
        const unsigned tint = caution ? kAmber : 0u;
        if (!columns || (line.name.empty() && !line.goes_on)) {
            rich(line.whole, width, false, true, 1.32f, tint);
            continue;
        }
        const ImVec2 start = ImGui::GetCursorScreenPos();
        if (!line.name.empty()) rich(line.name, column, false, true, 1.32f, tint);
        ImGui::SetCursorScreenPos(start + ImVec2(column, 0.0f));
        rich(line.rest, width - column, false, true, 1.32f, tint);
    }
    ImGui::PopStyleVar();
}

void View::take_key(const char* name) {
    const std::string listened = std::exchange(listening_, std::string());
    if (listened.empty() || !name || !*name || settings::folded_key(name) == "escape") return;
    if (listened.starts_with(kPickField)) {
        take_pick_key(listened, name);
        return;
    }
    const auto [field, which] = slot_of(listened);
    key_note_good_ = false;
    if (reserved_key(name)) {
        key_note_ = std::string(name) + " cannot be changed: it is one of the fixed keys";
        return;
    }
    if (which == 0 && settings::mouse_button(name)) {
        key_note_ = "A mouse button goes in the second column";
        return;
    }
    const SettingsFile& file = session_.settings();
    KeyBindings& keys = session_.keys();
    keys.use(played_keys().layout());
    if (settings::folded_key(name) == "delete") {
        keys.clear(field, which);
        key_note_.clear();
        session_.save_keys();
        return;
    }
    // A pick's key an action also has is idle there: the actions swap as usual.
    if (file.shown(*find_option("disruptor.number_keys")) == 1 && !keys.holder(name)) {
        if (const auto pick = settings::pick_with(pick_keys(), name)) {
            key_note_ = std::string(name) + " is on " + settings::pick_names[pick->row];
            offer_ = Offer{name, listened, pick_field(pick->row, pick->which)};
            return;
        }
    }
    const auto owner = keys.holder(name);
    if (owner && (owner->field != field || owner->which != which)) {
        key_note_ = std::string(name) + " is assigned to " + field_label(owner->field);
        offer_ = Offer{name, listened, slot_name(*owner)};
        return;
    }
    keys.assign(field, which, name);
    key_note_.clear();
    session_.save_keys();
}

float View::eased(unsigned id, float target, float seconds) {
    const double now = ImGui::GetTime();
    Motion& motion = motions_.try_emplace(id, Motion{target, target, now - seconds}).first->second;
    const auto at = [&](double time) {
        const float done = seconds > 0.0f ? std::clamp(static_cast<float>((time - motion.since) / seconds), 0.0f, 1.0f) : 1.0f;
        const float left = 1.0f - done;
        return motion.from + (motion.to - motion.from) * (1.0f - left * left * left * left);
    };
    if (target != motion.to) {
        motion.from = at(now);
        motion.to = target;
        motion.since = now;
    }
    if (!animate_ || seconds <= 0.0f || now - motion.since >= seconds) return motion.to;
    redraw_ = true;
    return at(now);
}

float View::fade_in(const char* name) {
    const bool open = ImGui::IsPopupOpen(name);
    return eased(ImGui::GetID(name), open ? 1.0f : 0.0f, open ? 0.18f : 0.0f);
}

bool View::toggle(const char* id, bool* value) {
    const float height = ImGui::GetFrameHeight() * 0.78f, width = height * 1.8f;
    const ImVec2 at = ImGui::GetCursorScreenPos() + ImVec2(0.0f, (ImGui::GetFrameHeight() - height) * 0.5f);
    const bool pressed = control(id, ImVec2(width, ImGui::GetFrameHeight()));
    hand_when_hovered();
    if (pressed) *value = !*value;
    const bool hovered = ImGui::IsItemHovered();
    const float on = eased(ImGui::GetItemID(), *value ? 1.0f : 0.0f, 0.14f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float alpha = ImGui::GetStyle().Alpha;
    const unsigned track = mix(hovered ? 0x2f3d31 : 0x283329, hovered ? kRedHover : kRed, on);
    draw->AddRectFilled(at, at + ImVec2(width, height), colour(track, alpha), height * 0.5f);
    const float knob = height * 0.5f - 3.0f * scale_;
    const float x = at.x + height * 0.5f + (width - height) * on;
    draw->AddCircleFilled(ImVec2(x, at.y + height * 0.5f), knob, colour(mix(0xa9b6aa, 0xffffff, on), alpha));
    focus_ring(ImGui::GetItemID(), at, at + ImVec2(width, height), height * 0.5f);
    return pressed;
}

bool View::segmented(const char* id, int* index, std::span<const char* const> choices, float width, bool lock_last) {
    ImGui::PushID(id);
    bool changed = false;
    const float part = width / static_cast<float>(choices.size());
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = ImGui::GetFrameHeight();
    const float alpha = ImGui::GetStyle().Alpha;
    draw->AddRectFilled(at, at + ImVec2(width, height), colour(kRaised, alpha), ImGui::GetStyle().FrameRounding);
    draw->AddRect(at, at + ImVec2(width, height), colour(kBorder, alpha), ImGui::GetStyle().FrameRounding);
    // Every part takes its click before any is drawn, so the frame of a click shows the one choice it made.
    int hovered_part = -1;
    ImGuiID focused = 0;
    ImVec2 focused_at;
    for (std::size_t choice = 0; choice < choices.size(); ++choice) {
        if (lock_last && choice + 1 == choices.size()) continue;
        ImGui::PushID(static_cast<int>(choice));
        ImGui::SetCursorScreenPos(at + ImVec2(part * static_cast<float>(choice), 0.0f));
        if (control("##part", ImVec2(part, height)) && *index != static_cast<int>(choice)) {
            *index = static_cast<int>(choice);
            changed = true;
        }
        hand_when_hovered();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_NoNavOverride)) hovered_part = static_cast<int>(choice);
        if (ImGui::IsItemFocused()) {
            focused = ImGui::GetItemID();
            focused_at = ImGui::GetItemRectMin();
        }
        ImGui::PopID();
    }
    const float rounding = ImGui::GetStyle().FrameRounding - 2.0f * scale_;
    const ImVec2 inset(3.0f * scale_, 3.0f * scale_);
    if (hovered_part >= 0 && hovered_part != *index) {
        const ImVec2 left = at + ImVec2(part * static_cast<float>(hovered_part), 0.0f);
        draw->AddRectFilled(left + inset, left + ImVec2(part, height) - inset, colour(kSegmentHover, alpha), rounding);
    }
    if (*index >= 0) {
        const ImVec2 left = at + ImVec2(eased(ImGui::GetID("##chosen"), part * static_cast<float>(*index), 0.15f), 0.0f);
        draw->AddRectFilled(left + inset, left + ImVec2(part, height) - inset, colour(kSegmentChosen, alpha), rounding);
    }
    for (std::size_t choice = 0; choice < choices.size(); ++choice) {
        const ImVec2 left = at + ImVec2(part * static_cast<float>(choice), 0.0f);
        const bool chosen = *index == static_cast<int>(choice);
        ImFont* font = chosen ? bold_ : body_;
        const ImVec2 size = font->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, choices[choice]);
        const bool disabled = lock_last && choice + 1 == choices.size();
        const float opacity = disabled ? alpha * ImGui::GetStyle().DisabledAlpha : alpha;
        draw->AddText(font, ImGui::GetFontSize(), left + ImVec2((part - size.x) * 0.5f, (height - size.y) * 0.5f),
                      colour(chosen ? 0xffffff : kMuted, opacity), choices[choice]);
    }
    focus_ring(focused, focused_at, focused_at + ImVec2(part, height), ImGui::GetStyle().FrameRounding);
    segment_focused_ = focused != 0;
    ImGui::SetCursorScreenPos(at);
    ImGui::Dummy(ImVec2(width, height));
    ImGui::PopID();
    return changed;
}

void View::rows() {
    if (held_page_ != page_ || !session_.editable()) held_.clear();
    held_page_ = page_;
    if (info_page_ != page_) {
        info_page_ = page_;
        info_hover_ = {};
        info_click_ = info_suppressed_ = 0;
    }
    const SettingsFile& file = session_.settings();
    const float control = std::min(300.0f * scale_, std::min(ImGui::GetContentRegionAvail().x, kRowWidth * scale_) * 0.42f);
    const bool tabbed = page_ == static_cast<int>(Page::controls);
    const ImRect card = ImGui::GetCurrentWindow()->InnerClipRect;
    row_places_.clear();
    // Align values at the right edge, including the widest label.
    const float spacing = tabbed ? 7.0f : 8.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, spacing * scale_));
    value_width_ = 0.0f;
    for (const auto& placement : layout()) {
        const Option& option = *find_option(placement.key);
        if (static_cast<int>(placement.page) != page_ || option.kind != Kind::slider || !row_shown(placement.key)) continue;
        for (const int sample : {option.lowest, file.highest(option)})
            value_width_ = std::max(value_width_, ImGui::CalcTextSize(text_of(value_text(option, sample)).c_str()).x);
    }
    int tab = static_cast<int>(ControlsTab::gameplay);
    bool first = true;
    for (const auto& placement : layout()) {
        const Option& option = *find_option(placement.key);
        if (static_cast<int>(placement.page) != page_ || !row_shown(placement.key)) continue;
        if (option.kind == Kind::choice && !placement.group &&
            std::min(static_cast<int>(option.choices.size()), file.highest(option) + 1) < 2)
            continue;
        if (tabbed && placement.group) tab = static_cast<int>(controls_tab_of(placement.key));
        if (tabbed && tab != controls_tab_) continue;
        ImGui::PushID(option.key);
        if (placement.group) {
            if (!tabbed) group_heading(placement.group, first);
            if (std::string_view(placement.group) == "Controller") pad_status();
        } else if (!first && placement.depth == 0) {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddLineH(at.x, at.x + ImGui::GetContentRegionAvail().x, at.y, colour(kBorder));
            ImGui::Dummy(ImVec2(0.0f, 1.0f * scale_));
        }
        first = false;
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const float width = std::min(ImGui::GetContentRegionAvail().x, kRowWidth * scale_);
        if (std::string_view(option.key) == "disruptor.hd_movies") movie_pack_row(option);
        else setting_row(option, control, placement.depth);
        if (std::string_view(option.key) == "disruptor.achievements_sound") unlock_sound_row();
        if (std::string_view(option.key) == "disruptor.impact_opacity") crosshair_preview();
        ImRect row(start.x, start.y - 2.0f * scale_, start.x + width, ImGui::GetCursorScreenPos().y);
        if (row.Overlaps(card)) {
            const bool whole = card.Contains(row);
            row.ClipWith(card);
            row_places_.push_back({option.key, row.Min.x, row.Min.y, row.Max.x, row.Max.y, whole});
        }
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
}

void View::setting_info(const char* id, const char* title, std::string_view hint, float available_width, bool enabled,
                        const char* notice, const char* link_label, const char* url) {
    ImGui::PushID(id);
    const ImGuiID hint_id = ImGui::GetID("info");
    const bool was_open = ImGui::IsPopupOpen("info");
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f * scale_, 4.0f * scale_));
    ImGui::BeginDisabled(!enabled);
    const bool unfinished = std::string_view(id) == "disruptor.selection_wheels";
    constexpr const char* badge = "UNFINISHED";
    ImVec2 badge_text{};
    if (unfinished) {
        ImGui::PushFont(bold_, 13.0f);
        badge_text = ImGui::CalcTextSize(badge);
        ImGui::PopFont();
    }
    const float badge_space = unfinished ? badge_text.x + 20.0f * scale_ : 0.0f;
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + std::max(1.0f, available_width - 34.0f * scale_ - badge_space));
    ImGui::PushFont(bold_, kFontSize * 1.125f);
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(0xffffff));
    ImGui::TextUnformatted(title);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
    if (unfinished) {
        ImGui::SameLine(0.0f, 8.0f * scale_);
        ImGui::PushFont(bold_, 13.0f);
        const ImVec2 padding(6.0f * scale_, 3.0f * scale_);
        const ImVec2 size = badge_text + padding + padding;
        const ImVec2 top = ImGui::GetCursorScreenPos() + ImVec2(0, std::round((26.0f * scale_ - size.y) * 0.5f));
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(top, top + size, colour(kAmber, 0.14f), 4.0f * scale_);
        draw->AddRect(top, top + size, colour(kAmber, 0.50f), 4.0f * scale_);
        draw->AddText(top + padding, colour(0xffc35c), badge);
        ImGui::Dummy(ImVec2(size.x, 26.0f * scale_));
        ImGui::PopFont();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, 8.0f * scale_);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f * scale_);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f * scale_);
    ImGui::PushStyleColor(ImGuiCol_Button, rgb(was_open || info_hover_.id == hint_id ? kSegmentChosen : kChosen));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, rgb(kSegmentChosen));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, rgb(kHover));
    ImGui::PushStyleColor(ImGuiCol_Border, rgb(kHint, 0.45f));
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kAmber));
    ImGui::PushFont(body_, kFontSize * 1.125f);
    const std::string label = std::string(icon::circle_help) + "##help";
    const bool opening = ImGui::Button(label.c_str(), ImVec2(26.0f * scale_, 26.0f * scale_));
    const bool trigger_visible = ImGui::IsItemVisible();
    const bool trigger_hot = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool delayed = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort);
    const ImVec2 trigger_top = ImGui::GetItemRectMin(), trigger_bottom = ImGui::GetItemRectMax();
    hand_when_hovered();
    ImGui::PopFont();
    ImGui::PopStyleColor(5);
    ImGui::PopStyleVar(3);
    const double now = ImGui::GetTime();
    constexpr double leave_grace = 0.25;
    const int frame = ImGui::GetFrameCount();
    if (!trigger_visible && info_hover_.id == hint_id) info_hover_ = {};
    if (!trigger_visible && info_suppressed_ == hint_id) info_suppressed_ = 0;
    if (info_click_ == hint_id && !was_open && !opening) {
        info_click_ = 0;
        if (trigger_hot) info_suppressed_ = hint_id;
    }
    if (info_suppressed_ == hint_id && !trigger_hot) info_suppressed_ = 0;
    if (opening) {
        info_hover_ = {};
        info_click_ = hint_id;
        ImGui::OpenPopup("info");
    }
    const bool clicked_popup = ImGui::IsPopupOpen("info");
    if (ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) {
        info_hover_ = {};
    } else {
        const bool warm = info_hover_.id != 0 && now <= info_hover_.until;
        if (trigger_hot && info_suppressed_ != hint_id && (delayed || warm)) {
            if (info_hover_.id != hint_id) {
                info_hover_ = {hint_id};
                redraw_ = true;
            }
            info_hover_.until = now + leave_grace;
        } else if (trigger_hot && info_suppressed_ != hint_id) redraw_ = true;
        if (info_hover_.id == hint_id) {
            const auto& bounds = info_hover_.bounds;
            const bool over_help = info_hover_.has_bounds && ImGui::IsMouseHoveringRect(
                ImVec2(bounds[0], bounds[1]), ImVec2(bounds[2], bounds[3]), false);
            if (trigger_hot || over_help) info_hover_.until = now + leave_grace;
            if (ImGui::IsKeyPressed(ImGuiKey_Escape) || (!trigger_hot && !over_help &&
                (now > info_hover_.until || ImGui::IsMouseClicked(ImGuiMouseButton_Left)))) {
                info_hover_ = {};
                if (trigger_hot) info_suppressed_ = hint_id;
            } else if (!trigger_hot && !over_help) redraw_ = true;
        }
    }
    const bool hover_window = !clicked_popup && info_hover_.id == hint_id;
    if (hover_window) info_hover_.frame = frame;
    if (info_click_ == hint_id) info_click_frame_ = frame;
    if (info_suppressed_ == hint_id) info_suppressed_frame_ = frame;
    if (!clicked_popup && !hover_window) {
        ImGui::PopID();
        return;
    }

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float padding = 28.0f * scale_, margin = 4.0f * scale_;
    std::string text(hint);
    if (notice && *notice) {
        if (!text.empty()) text += "\n\n";
        text += notice;
    }
    ImGui::PushFont(nullptr, kSmallSize);
    float widest = hint_required_width(text, true);
    if (link_label) widest = std::max(widest, ImGui::CalcTextSize(link_label).x);
    ImGui::PopFont();
    const float available = std::max(1.0f, viewport->WorkSize.x - padding - 2.0f * margin);
    const float width = std::min(available, std::max(400.0f * scale_, widest + 8.0f * scale_));
    if (opening || hover_window) {
        ImGui::PushFont(nullptr, kSmallSize);
        float estimated = 24.0f * scale_;
        for (std::string_view remaining = text; !remaining.empty();) {
            const auto end = remaining.find('\n');
            const auto line = remaining.substr(0, end);
            estimated += line.empty() ? 6.0f * scale_ : ImGui::CalcTextSize(line.data(), line.data() + line.size(), false, width).y * 1.32f + scale_;
            if (end == std::string_view::npos) break;
            remaining.remove_prefix(end + 1);
        }
        ImGui::PopFont();
        if (link_label && url) estimated += 40.0f * scale_;
        const float gap = 4.0f * scale_;
        const float below = viewport->WorkPos.y + viewport->WorkSize.y - trigger_bottom.y - gap;
        const float above = trigger_top.y - gap - viewport->WorkPos.y;
        const bool place_above = below < estimated && above > below;
        const float left_edge = viewport->WorkPos.x + margin;
        const float right_edge = viewport->WorkPos.x + viewport->WorkSize.x - margin - width - padding;
        const float x = std::clamp(trigger_top.x, left_edge, std::max(left_edge, right_edge));
        ImGui::SetNextWindowPos(ImVec2(x, place_above ? trigger_top.y - gap : trigger_bottom.y + gap),
                               hover_window ? ImGuiCond_Always : ImGuiCond_Appearing, ImVec2(0.0f, place_above ? 1.0f : 0.0f));
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(width + padding, 0.0f), ImVec2(width + padding, FLT_MAX));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * scale_, 12.0f * scale_));
    const auto content = [&] {
        ImGui::PushFont(nullptr, kSmallSize);
        if (!text.empty()) hint_lines(text, width, true);
        ImGui::PopFont();
        if (link_label && url) {
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            ImGui::TextLinkOpenURL(link_label, url);
        }
    };
    if (clicked_popup) {
        if (ImGui::BeginPopup("info", ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
            content();
            ImGui::EndPopup();
        }
    } else {
        const std::string name = "##setting_help_" + std::to_string(hint_id);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_PopupBg));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, ImGui::GetStyle().PopupRounding);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, ImGui::GetStyle().PopupBorderSize);
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
            (link_label && url ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoInputs);
        if (ImGui::Begin(name.c_str(), nullptr, flags)) {
            content();
            const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
            info_hover_.bounds = {at.x, at.y, at.x + size.x, at.y + size.y};
            info_hover_.has_bounds = true;
            if (ImGui::IsWindowHovered()) info_hover_.until = now + leave_grace;
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
}

void View::movie_pack_row(const Option& option) {
    auto& downloads = session_.movie_downloads();
    const auto state = downloads.status();
    using movies::DownloadPhase;
    const bool editable = session_.editable() && session_.movie_codec_available();
    const bool transferring = state.phase == DownloadPhase::downloading;
    const bool verifying = state.phase == DownloadPhase::verifying;
    const bool partial = state.received && (!state.installed || !state.complete || state.update);
    const bool stored_partial = state.has_partial || partial;
    const std::string percent = state.total ? " (" + std::to_string(std::min<uint64_t>(100, state.received * 100 / state.total)) + "%)" : "";
    std::string caption;
    unsigned tint = kMuted;
    if (!session_.movie_codec_available()) { caption = "HD playback is unavailable in this build"; tint = kAmber; }
    else if (transferring) caption = "Downloading " + size_text(state.received) + " of " + size_text(state.total) + percent;
    else if (state.phase == DownloadPhase::verifying) caption = "Verifying downloaded files...";
    else if (state.phase == DownloadPhase::checking) caption = "Checking availability...";
    else if (state.phase == DownloadPhase::removing) caption = "Removing downloaded files...";
    else if (partial) { caption = "Paused · " + size_text(state.received) + " of " + size_text(state.total) + percent; tint = kAmber; }
    else if (state.installed) {
        caption = "Installed · v" + state.installed_version;
        if (!state.complete) { caption += " · Repair needed"; tint = kAmber; }
        else if (state.update) caption += " · v" + state.available_version + " available";
        else tint = kGreen;
    } else if (state.offered) caption = size_text(state.total) + " download";
    else { caption = "HD movies have not been published yet"; tint = kAmber; }

    std::string action = "Download";
    if (transferring) action = "Pause";
    else if (partial) action = "Resume";
    else if (state.installed) action = state.update ? "Update" : "Repair";
    else if (state.phase == DownloadPhase::failed && state.offered) action = "Retry";
    const bool show_action = transferring || partial || !state.installed || !state.complete || state.update;
    const char* glyph = transferring ? nullptr : icon::download;
    const std::string action_text = glyph ? std::string(glyph) + "  " + action : action;
    const float left = ImGui::GetCursorPosX();
    const float row = std::min(ImGui::GetContentRegionAvail().x, kRowWidth * scale_);
    const auto& style = ImGui::GetStyle();
    const float actions = toggle_width() + (show_action ? ImGui::CalcTextSize(action_text.c_str()).x +
        2.0f * style.FramePadding.x + style.ItemSpacing.x : 0.0f);
    const bool side_by_side = row - actions >= 180.0f * scale_;
    ImGui::BeginGroup();
    constexpr std::string_view help =
        "Languages: one pack for all four\n"
        "Audio: original soundtrack from your disc\n"
        "Fallback: missing HD videos play as usual\n\n"
        "Source: GitHub Releases\n"
        "Download: resume after closing the launcher\n\n"
        "Storage: separate from the game\n"
        "Removal: keeps saves and settings";
    const std::string version = state.available_version.empty() ? state.installed_version : state.available_version;
    const std::string release = version.empty() ? kReleasesPage : std::string(kReleasesPage) + "/tag/hd-movies-v" + version;
    setting_info("hd_movies", "HD movies", help, side_by_side ? row - actions : row, true, nullptr, "View pack on GitHub", release.c_str());
    ImGui::PushFont(nullptr, kSmallSize);
    ImGui::PushTextWrapPos(left + (side_by_side ? row - actions - style.ItemSpacing.x : row));
    muted(caption, tint);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    ImGui::EndGroup();
    if (side_by_side) ImGui::SameLine(left + row - actions);
    else ImGui::SetCursorPosX(left + std::max(0.0f, row - actions));

    if (show_action) {
        ImGui::BeginDisabled(!editable || (!transferring && (state.busy() || !state.offered)));
        if (button(glyph, action.c_str())) {
            if (transferring) downloads.pause();
            else downloads.download();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    bool checked = session_.hd_movies_enabled();
    ImGui::BeginDisabled(!editable || !state.installed || state.busy());
    if (toggle("##hd_movies", &checked)) session_.set(option, checked ? 1 : 0);
    ImGui::EndDisabled();

    if ((transferring || verifying || partial) && state.total) {
        ImGui::Spacing();
        const float fraction = std::clamp(static_cast<float>(double(state.received) / double(state.total)), 0.0f, 1.0f);
        ImGui::ProgressBar(fraction, ImVec2(row, 6.0f * scale_), "");
        if (transferring && state.bytes_per_second > 0.0) {
            const uint64_t remaining = state.total > state.received ? state.total - state.received : 0;
            const auto seconds = static_cast<uint64_t>(std::min(86400.0, double(remaining) / state.bytes_per_second));
            const std::string eta = seconds >= 60 ? std::to_string(seconds / 60) + "m " + std::to_string(seconds % 60) + "s" : std::to_string(seconds) + "s";
            muted(size_text(static_cast<uint64_t>(state.bytes_per_second)) + "/s · " + eta + " remaining");
        } else if (transferring) muted(state.waiting_for_data ? "Waiting for data..." : "Calculating speed...");
    }
    if (!state.error.empty() && caption != state.error) {
        ImGui::PushTextWrapPos(left + row);
        muted(state.error, kAmber);
        ImGui::PopTextWrapPos();
    }
    if (state.configured || state.installed || stored_partial) {
        ImGui::Spacing();
        ImGui::BeginDisabled(!session_.editable() || state.busy());
        if (state.configured && session_.movie_codec_available()) {
            if (ImGui::TextLink("Check for updates")) downloads.check();
            tooltip("Checks for updates and verifies installed files");
            if (state.installed || stored_partial) ImGui::SameLine();
        }
        if (state.installed) {
            if (ImGui::TextLink("Remove HD movies...")) ImGui::OpenPopup("Remove HD movies?");
            if (stored_partial) ImGui::SameLine();
        }
        if (stored_partial) {
            if (ImGui::TextLink("Discard download...")) ImGui::OpenPopup("Discard download?");
        }
        ImGui::EndDisabled();
    }
    for (bool discard_only : {false, true}) {
        const char* popup = discard_only ? "Discard download?" : "Remove HD movies?";
        if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) continue;
        ImGui::TextUnformatted(discard_only ? "Discard the downloaded parts of the HD pack?" : "Remove the downloaded HD movie pack?");
        ImGui::TextUnformatted("Your saves and other settings stay as they are");
        ImGui::Spacing();
        ImGui::BeginDisabled(!session_.editable() || state.busy());
        if (button(nullptr, discard_only ? "Discard" : "Remove", true)) {
            if (!discard_only) session_.set(option, 0);
            downloads.remove(discard_only);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (way_out("Keep")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void View::interpolation_control(const Option& option, float control) {
    const SettingsFile& file = session_.settings();
    const bool enabled = file.shown(option) != 0;
    const int rate = file.interpolation_target();
    const int top = std::max(file.highest(*find_option("video.frame_interpolation_fps")), rate);
    if (interpolation_choices_top_ != top || interpolation_choices_target_ != rate) {
        interpolation_choices_ = interpolation_rate_choices(top, rate);
        interpolation_choices_top_ = top;
        interpolation_choices_target_ = rate;
        held_.erase(&option);
    }
    const int highest = static_cast<int>(interpolation_choices_.size()) - 1;
    const auto selected = [&](int position) { return interpolation_choices_[static_cast<size_t>(std::clamp(position, 0, highest))]; };
    const auto saved = std::ranges::find(interpolation_choices_, rate);
    const auto held = held_.find(&option);
    int position = held != held_.end() ? std::clamp(held->second, 0, highest) :
        static_cast<int>(saved - interpolation_choices_.begin());
    const auto said = [&](int position) {
        const int value = selected(position);
        return value == 0 ? std::string("Display") : std::to_string(value) + " FPS";
    };
    float value_width = value_width_;
    for (const int sample : {0, highest - 1, highest}) value_width = std::max(value_width, ImGui::CalcTextSize(said(sample).c_str()).x);
    value_width += 10.0f * scale_;
    const float gap = 12.0f * scale_;
    const float slider = std::max(32.0f * scale_, control - value_width - 2.0f * gap - toggle_width());
    ImGui::BeginDisabled(!enabled);
    ImGui::SetNextItemWidth(slider);
    const bool moved = ImGui::SliderInt("##value", &position, 0, highest, "", ImGuiSliderFlags_NoInput);
    const bool released = ImGui::IsItemDeactivatedAfterEdit(), active = ImGui::IsItemActive();
    if (ImGui::IsItemFocused()) slider_focused_ = true;
    if (active) active_slider_ = &option;
    else if (active_slider_ == &option) active_slider_ = nullptr;
    if (moved) held_[&option] = position;
    if (released) {
        session_.set_interpolation_rate(selected(position));
        held_.erase(&option);
    } else if (!active) held_.erase(&option);
    tooltip("Display at the right follows the monitor's refresh rate");
    const ImVec2 after = ImGui::GetCursorPos();
    ImGui::SameLine(0.0f, gap);
    ImGui::PushStyleColor(ImGuiCol_Button, rgb(kRaised));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(5.0f * scale_, ImGui::GetStyle().FramePadding.y));
    const std::string label = said(position) + "###exact_interpolation_rate";
    const bool opening = ImGui::Button(label.c_str(), ImVec2(value_width, 0.0f));
    const ImVec2 value_top = ImGui::GetItemRectMin(), value_bottom = ImGui::GetItemRectMax();
    if (opening) {
        exact_interpolation_text_.fill('\0');
        std::to_chars(exact_interpolation_text_.data(), exact_interpolation_text_.data() + exact_interpolation_text_.size() - 1, selected(position));
        ImGui::OpenPopup("exact_fps");
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    hand_when_hovered();
    tooltip("Click to enter an exact rate");
    ImGui::EndDisabled();
    ImGui::SameLine(0.0f, gap);
    bool checked = enabled;
    if (toggle("##enabled", &checked)) {
        held_.erase(&option);
        session_.set_interpolation_rate(checked ? rate : -1);
    }
    ImGui::SetCursorPos(ImVec2(after.x, std::max(after.y, ImGui::GetCursorPosY())));
    if (opening) {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float wide = 240.0f * scale_;
        const float margin = 4.0f * scale_;
        const float left = viewport->WorkPos.x + margin;
        const float right = viewport->WorkPos.x + viewport->WorkSize.x - margin - wide;
        ImGui::SetNextWindowPos(ImVec2(std::clamp(value_top.x, left, std::max(left, right)), value_bottom.y + margin), ImGuiCond_Appearing);
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(240.0f * scale_, 0.0f), ImVec2(240.0f * scale_, FLT_MAX));
    if (ImGui::BeginPopup("exact_fps", ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Exact FPS");
        ImGui::SetNextItemWidth(110.0f * scale_);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::InputText("##fps", exact_interpolation_text_.data(), exact_interpolation_text_.size(),
            ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_AutoSelectAll);
        const bool enter = (ImGui::IsItemFocused() || ImGui::IsItemActive() || ImGui::IsItemDeactivatedAfterEdit()) &&
            ImGui::IsKeyPressed(ImGuiKey_Enter, false);
        const std::string_view text(exact_interpolation_text_.data());
        int exact_rate = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), exact_rate);
        const bool valid = parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() &&
            disruptor_present_rate_accepted(exact_rate);
        ImGui::SameLine();
        ImGui::BeginDisabled(!valid);
        const bool apply = button(nullptr, "Apply");
        ImGui::EndDisabled();
        if (valid && (enter || apply)) {
            session_.set_interpolation_rate(exact_rate);
            held_.erase(&option);
            ImGui::CloseCurrentPopup();
        }
        muted("30-320 FPS, 0 = Display", valid ? kMuted : kAmber);
        ImGui::EndPopup();
    }
}

void View::setting_row(const Option& option, float control, int depth) {
    const SettingsFile& file = session_.settings();
    const std::string_view key = option.key;
    const bool interpolation = key == "video.frame_interpolation";
    const bool on = session_.editable() && file.applies(option) &&
                    !(key == "disruptor.movie_filter" && session_.hd_movies_enabled());
    const bool described = option.hint && *option.hint;
    constexpr std::pair<std::string_view, const char*> summaries[] = {
        {"video.fullscreen", "Windowed or fullscreen"},
        {"video.vsync", "Synchronise with the display"},
        {"disruptor.resolution", "Window or display resolution"},
        {"video.aspect_ratio", "How much of the world you see"},
        {"video.supersampling", "Higher scales sharpen the picture and use more GPU power"},
        {"disruptor.hud_scale", "Scale the HUD"},
        {"disruptor.dynamic_resolution", "Adjusts resolution under GPU load"},
        {"disruptor.multisampling", "Smooth jagged edges"},
        {"disruptor.texture_filtering", "Choose how textures look up close and at a distance"},
        {"disruptor.facing_sprites", "Turn sprites toward you"},
        {"disruptor.modern_controls", "Classic keys or modern mouse and keyboard"},
        {"disruptor.selection_wheels", "Hold a selection button to open a wheel"},
        {"disruptor.number_keys", "Select weapons and powers directly"},
        {"disruptor.psionic_keys_use", "Use a power as soon as you select it"},
        {"disruptor.auto_aim", "Adjust shot height automatically"},
        {"disruptor.separate_vertical_speed", "Off uses the same sensitivity for both axes"},
        {"disruptor.impact_indicator", "Estimate where a shot will land"},
        {"disruptor.stick_layout", "Choose which stick turns the view"},
        {"disruptor.look_speed", "At 100%, full tilt turns as fast as the D-pad"},
        {"disruptor.bass_cut", "Adjust low frequencies"},
        {"disruptor.field_of_view", "Horizontal view at 4:3"},
        {"disruptor.shot_lights", "Light from shots and blasts bounces off nearby surfaces"},
        {"disruptor.dynamic_shadows", "Indoor and outdoor shadows"},
        {"disruptor.enhanced_skyboxes", "Original or enhanced skies, applied on restart"},
        {"disruptor.movie_filter", "Smooth reduces blockiness and grain in original movies"},
        {"disruptor.movie_fill", "Crop movies to fill your screen"},
    };
    const auto summary = std::ranges::find(summaries, key, &std::pair<std::string_view, const char*>::first);
    const std::string_view hint = described ? option.hint : "";
    const bool hanging = depth > 0;
    const float indent = 26.0f * static_cast<float>(depth) * scale_;
    // The control stands at the row's end, and a row stops at a reading width however wide the card is.
    const float row = std::min(ImGui::GetContentRegionAvail().x, kRowWidth * scale_);
    // A switch is narrower than the column kept for a control: its description runs on to the switch.
    const float text_width = row - (option.kind == Kind::toggle && !interpolation ? toggle_width() : control) - 24.0f * scale_ - indent;
    const float top = ImGui::GetCursorPosY();
    if (hanging) {
        // A child row hangs off the row above it: a corner line leads from that row to its label.
        const ImVec2 at = ImGui::GetCursorScreenPos() + ImVec2(indent - 26.0f * scale_, 0.0f);
        const float middle = ImGui::GetTextLineHeight() * 0.5f;
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddLineV(at.x + 9.0f * scale_, at.y - 8.0f * scale_, at.y + middle, colour(kBorder), scale_);
        draw->AddLineH(at.x + 9.0f * scale_, at.x + 19.0f * scale_, at.y + middle, colour(kBorder), scale_);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent);
    }
    const auto split = hint.find('\n');
    std::string_view caption = summary != std::end(summaries) ? summary->second : hint.substr(0, split);
    std::string_view details;
    if (split != std::string_view::npos) {
        details = hint;
        if (summary == std::end(summaries)) {
            ImGui::PushFont(nullptr, kSmallSize);
            const bool fits = ImGui::CalcTextSize(caption.data(), caption.data() + caption.size()).x <= text_width;
            ImGui::PopFont();
            if (fits) details.remove_prefix(split + 1);
            else caption = {};
        }
    }
    const bool explained = !details.empty();
    ImGui::BeginDisabled(!on && !explained);
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 3.0f * scale_));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + text_width);
    if (explained) setting_info(option.key, option.label, details, text_width, on, option.notice);
    else {
        ImGui::PushFont(bold_, kFontSize * 1.125f);
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(0xffffff));
        ImGui::TextUnformatted(option.label);
        ImGui::PopStyleColor();
        ImGui::PopFont();
    }
    // A little more room under the name than between the description's lines, so the name heads them rather than joins them.
    if (described && !explained) ImGui::Dummy(ImVec2(0.0f, 1.0f * scale_));
    ImGui::PushFont(nullptr, kSmallSize);
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(kHint));
    if (!caption.empty() && !(key == "video.renderer" && option.notice))
        ImGui::TextUnformatted(caption.data(), caption.data() + caption.size());
    if (option.notice && !explained) {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(kAmber));
        ImGui::TextUnformatted(option.notice);
        ImGui::PopStyleColor();
    }
    if (session_.editable() && !file.applies(option) && !option.needs.empty() && !hanging) {
        std::string needs = "Needs ";
        for (std::size_t index = 0; index < option.needs.size(); ++index) {
            if (index) needs += index + 1 == option.needs.size() ? " and " : ", ";
            const Option* other = find_option(option.needs[index]);
            needs += other ? other->label : option.needs[index];
        }
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(kAmber));
        ImGui::TextUnformatted(needs.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    ImGui::EndDisabled();
    const float bottom = ImGui::GetCursorPosY();
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + row - control, top + 2.0f * scale_));
    ImGui::BeginDisabled(!on);
    const int value = file.shown(option);
    const int highest = file.highest(option);
    if (interpolation) interpolation_control(option, control);
    else switch (option.kind) {
    case Kind::toggle: {
        bool checked = value != 0;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + control - toggle_width());
        if (toggle("##value", &checked)) session_.set(option, checked ? 1 : 0);
        break;
    }
    case Kind::choice: {
        // Preserve the software selection on profiles that explicitly chose it.
        const bool renderer = key == "video.renderer";
        const int first = renderer && value > 0 ? 1 : 0;
        const bool locked = renderer && highest < 2;
        int index = value - first;
        const int total = static_cast<int>(option.choices.size());
        const int count = (locked ? total : std::min(total, highest + 1)) - first;
        const std::span<const char* const> shown(option.choices.data() + first, static_cast<std::size_t>(count));
        float wanted = 0.0f;
        for (const char* choice : shown) wanted = std::max(wanted, ImGui::CalcTextSize(choice).x + ImGui::GetFontSize() * 1.4f);
        if (count <= 3 && wanted * static_cast<float>(count) <= control) {
            if (segmented("##value", &index, shown, control, locked)) session_.set(option, first + index);
        } else if (locked) {
            ImGui::SetNextItemWidth(control);
            if (ImGui::BeginCombo("##value", index >= 0 ? shown[index] : nullptr)) {
                for (int i = 0; i < count; ++i) {
                    if (ImGui::Selectable(shown[i], i == index, i + first > highest ? ImGuiSelectableFlags_Disabled : 0))
                        session_.set(option, first + i);
                }
                ImGui::EndCombo();
            }
        } else {
            ImGui::SetNextItemWidth(control);
            if (ImGui::Combo("##value", &index, shown.data(), count)) session_.set(option, first + index);
        }
        break;
    }
    case Kind::slider: {
        const auto held = held_.find(&option);
        int position = held != held_.end() ? held->second : to_position(option, value, highest);
        const int low = to_position(option, option.lowest, highest);
        const int high = to_position(option, highest, highest);
        const int shown = held == held_.end() ? value : from_position(option, position, highest);
        // The value stands beside the track: on it the grab covered it. Ctrl+click typing still shows on the track.
        float value_width = value_width_;
        for (const int sample : {option.lowest, highest, shown})
            value_width = std::max(value_width, ImGui::CalcTextSize(text_of(value_text(option, sample)).c_str()).x);
        const float gap = 12.0f * scale_;
        ImGui::SetNextItemWidth(control - value_width - gap);
        // A slider that is active while ImGui wants text is being typed into.
        const bool typing = active_slider_ == &option && ImGui::GetIO().WantTextInput;
        if (!typing) ImGui::PushStyleColor(ImGuiCol_Text, rgb(0, 0.0f));
        const bool moved = ImGui::SliderInt("##value", &position, low, high, slider_format(option, shown).c_str());
        const bool released = ImGui::IsItemDeactivatedAfterEdit(), active = ImGui::IsItemActive();
        if (ImGui::IsItemFocused()) slider_focused_ = true;
        if (!typing) ImGui::PopStyleColor();
        if (std::string_view(option.key) == "disruptor.field_of_view")
            slider_reference_tick(position, to_position(option, option.initial, highest), low, high, scale_);
        if (active) active_slider_ = &option;
        else if (active_slider_ == &option) active_slider_ = nullptr;
        if (moved) held_[&option] = position;
        // One write when the slider is let go, not one for every step of a drag.
        if (released) {
            session_.set(option, from_position(option, position, highest));
            held_.erase(&option);
        } else if (!active) {
            held_.erase(&option);
        }
        const std::string said = text_of(value_text(option, moved ? from_position(option, position, highest) : shown));
        const ImVec2 after = ImGui::GetCursorPos();
        ImGui::SameLine(0.0f, gap + value_width - ImGui::CalcTextSize(said.c_str()).x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(said.c_str());
        ImGui::SetCursorPos(ImVec2(after.x, std::max(after.y, ImGui::GetCursorPosY())));
        break;
    }
    }
    ImGui::EndDisabled();
    ImGui::SetCursorPosY(std::max(bottom, ImGui::GetCursorPosY()));
}

bool View::updates_popup(const UpdateView& update) {
    if (std::exchange(updates_open_, false)) ImGui::OpenPopup("Updates");
    const Opacity opacity(fade_in("Updates"));
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float wide = viewport->WorkSize.x * 0.72f;
    ImGui::SetNextWindowSize(ImVec2(wide, 0.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(wide, 0.0f), ImVec2(wide, viewport->WorkSize.y * 0.94f));
    ImGui::SetNextWindowPos(viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f * scale_, 18.0f * scale_));
    const bool open = ImGui::BeginPopupModal("Updates", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize);
    ImGui::PopStyleVar();
    if (!open) return false;

    card_begin("state", 0.0f);
    const UpdateLook look = update_look(update);
    ImGui::PushFont(body_, kFontSize * 1.9f);
    if (update.state == UpdateState::checking) {
        const float side = ImGui::GetFontSize();
        const ImVec2 at = ImGui::GetCursorScreenPos();
        spinner(ImGui::GetWindowDrawList(), at + ImVec2(side * 0.5f, side * 0.55f), side * 0.36f, colour(look.tint), 2.5f * scale_);
        ImGui::Dummy(ImVec2(side, side));
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, rgb(look.tint));
        ImGui::TextUnformatted(look.glyph);
        ImGui::PopStyleColor();
    }
    ImGui::PopFont();
    ImGui::SameLine(0.0f, 14.0f * scale_);
    ImGui::BeginGroup();
    ImGui::PushFont(bold_, kFontSize * 1.15f);
    ImGui::TextUnformatted(look.title.c_str());
    ImGui::PopFont();
    if (update.state == UpdateState::downloading) {
        ImGui::ProgressBar(static_cast<float>(update.progress) / 100.0f, ImVec2(ImGui::GetContentRegionAvail().x, 0.0f));
    } else if (!look.line.empty()) {
        muted(look.line);
    }
    ImGui::Spacing();
    const bool leave = update_action(update);
    ImGui::EndGroup();
    card_end();

    const bool checks = update.state != UpdateState::unavailable;
    const auto check_column = [&] {
        group_heading("Update check", false);
        ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
        const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
        ImGui::BeginGroup();
        ImGui::PushFont(bold_, kFontSize * 1.0625f);
        ImGui::TextUnformatted("Check at start");
        ImGui::PopFont();
        ImGui::PushFont(nullptr, kSmallSize);
        hint_lines("Looks for a newer release at every start\nOnly what changed is downloaded when it can be",
                   ImGui::GetContentRegionAvail().x - toggle_width() - 16.0f * scale_);
        ImGui::PopFont();
        ImGui::EndGroup();
        ImGui::SameLine(right - toggle_width());
        bool automatic = choices_.check_for_updates;
        if (toggle("##automatic", &automatic)) {
            choices_.check_for_updates = automatic;
            if (!write_choices(choices_file_, choices_))
                activity_.add("launcher.ini cannot be written, so the choice holds until the launcher closes");
        }
    };
    const auto copy_column = [&] {
        group_heading("This copy", false);
        ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
        // A row takes the cell padding in force when it begins.
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(4.0f * scale_, 3.0f * scale_));
        if (!ImGui::BeginTable("copy", 2, ImGuiTableFlags_SizingFixedFit)) {
            ImGui::PopStyleVar();
            return;
        }
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, 128.0f * scale_);
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthStretch);
        const auto row = [this](const char* label) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, rgb(kMuted));
            ImGui::TextUnformatted(label);
            ImGui::PopStyleColor();
            ImGui::TableNextColumn();
        };
        row("Version");
        ImGui::Text("%s%s", shown_version(DISRUPTOR_BUILD_VERSION).c_str(), update.portable ? ", portable" : "");
        row("Releases from");
        const std::string source = updater_.source();
        const std::string_view site = "https://github.com/";
        ImGui::TextLinkOpenURL(source.starts_with(site) ? source.substr(site.size()).c_str() : source.c_str(), source.c_str());
        row("Pre-releases");
        ImGui::TextUnformatted("Included");
        ImGui::EndTable();
        ImGui::PopStyleVar();
    };
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0.0f, 0.0f));
    const bool beside = checks && ImGui::BeginTable("below", 2, ImGuiTableFlags_SizingStretchSame);
    ImGui::PopStyleVar();
    if (beside) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        check_column();
        ImGui::TableNextColumn();
        ImGui::Indent(24.0f * scale_);
        copy_column();
        ImGui::Unindent(24.0f * scale_);
        ImGui::EndTable();
    } else if (!checks) {
        copy_column();
    }

    group_heading(update.state == UpdateState::available ? "What is new" : "Release notes", false);
    ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
    if (update.notes.empty()) {
        ImGui::PushFont(nullptr, kSmallSize);
        muted("The notes of a newer release appear here once a check finds one");
        ImGui::PopFont();
    } else {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, rgb(kSurface));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * scale_, 14.0f * scale_));
        ImGui::BeginChild("notes", ImVec2(0.0f, 150.0f * scale_), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
        if (update.notes != notes_source_) {
            notes_source_ = update.notes;
            notes_blocks_ = parse_markdown(notes_source_);
        }
        blocks(notes_blocks_, ImGui::GetContentRegionAvail().x, true);
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }
    ImGui::Dummy(ImVec2(0.0f, 6.0f * scale_));
    const float close_width = ImGui::CalcTextSize("Close").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - close_width);
    if (way_out("Close") && !leave) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return leave;
}

void View::help() {
    page_title("Help");
    const char* online = "Read it on GitHub";
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() +
                         std::max(0.0f, ImGui::GetContentRegionAvail().x - bold_->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, online).x));
    ImGui::AlignTextToFramePadding();
    if (link(online)) open_url(kGuidePage);
    muted("The guide that comes with this copy\nIt is also in the program's folder as GETTING_STARTED.md");
    ImGui::Spacing();
    if (guide_.sections.empty()) {
        muted("This copy has no guide built in", kAmber);
        return;
    }
    section_ = std::clamp(section_, 0, static_cast<int>(guide_.sections.size()) - 1);

    const float size = ImGui::GetFontSize();
    ImGui::BeginChild("contents", ImVec2(196.0f * scale_, 0.0f), ImGuiChildFlags_NavFlattened);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (std::size_t index = 0; index < guide_.sections.size(); ++index) {
        ImGui::PushID(static_cast<int>(index));
        const float row = 34.0f * scale_;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float wide = ImGui::GetContentRegionAvail().x;
        const bool selected = static_cast<int>(index) == section_;
        if (control("##section", ImVec2(wide, row)) && !selected) {
            section_ = static_cast<int>(index);
            section_changed_ = true;
        }
        const bool hovered = ImGui::IsItemHovered();
        hand_when_hovered();
        nav_cursor(8.0f * scale_);
        if (selected || hovered) draw->AddRectFilled(at, at + ImVec2(wide, row), colour(selected ? kChosen : kHover), 8.0f * scale_);
        if (selected)
            draw->AddRectFilled(at + ImVec2(0.0f, 8.0f * scale_), at + ImVec2(3.0f * scale_, row - 8.0f * scale_), colour(kRed), 2.0f * scale_);
        ImFont* font = selected ? bold_ : body_;
        const std::string title = fitted(guide_.sections[index].title, wide - 24.0f * scale_,
                                         [&](const std::string& text) { return font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x; });
        draw->AddText(font, size, at + ImVec2(14.0f * scale_, (row - size) * 0.5f), colour(selected ? 0xffffff : 0xc5cfc6), title.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::SameLine(0.0f, 16.0f * scale_);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, rgb(kSurface));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(26.0f * scale_, 20.0f * scale_));
    if (std::exchange(section_changed_, false)) ImGui::SetNextWindowScroll(ImVec2(0.0f, 0.0f));
    const Reading asked = reading_keys();
    ImGui::BeginChild("section", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding);
    scroll_pane(asked);
    const Section& section = guide_.sections[static_cast<std::size_t>(section_)];
    const float width = std::min(ImGui::GetContentRegionAvail().x, 720.0f * scale_);
    ImGui::PushFont(bold_, kFontSize * 1.3f);
    ImGui::TextUnformatted(section.title.c_str());
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 2.0f * scale_));
    if (section_ == 0) blocks(guide_.intro, width);
    blocks(section.blocks, width);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

void View::blocks(const std::vector<Block>& list, float width, bool compact) {
    const float size = ImGui::GetFontSize();
    const auto listed = [&](std::size_t index) {
        return index < list.size() && (list[index].kind == BlockKind::bullet || list[index].kind == BlockKind::numbered);
    };
    for (std::size_t index = 0; index < list.size(); ++index) {
        const Block& block = list[index];
        switch (block.kind) {
        case BlockKind::heading:
            if (!compact) ImGui::Dummy(ImVec2(0.0f, 6.0f * scale_));
            else if (index > 0) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4.0f * scale_);
            ImGui::PushFont(bold_, kFontSize * (block.level <= 2 ? 1.2f : 1.08f));
            rich(block.text, width, true, false, 1.5f, kRedText);
            ImGui::PopFont();
            break;
        // A release's notes open with its date.
        case BlockKind::paragraph: rich(block.text, width, false, compact && index == 0); break;
        case BlockKind::bullet:
        case BlockKind::numbered: {
            const float indent = (24.0f + 18.0f * static_cast<float>(block.depth)) * scale_;
            const float row = std::round(size * 1.5f);
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (block.kind == BlockKind::bullet) {
                ImGui::GetWindowDrawList()->AddCircleFilled(at + ImVec2(indent - 13.0f * scale_, row * 0.5f), 2.5f * scale_, colour(kMuted));
            } else {
                const std::string number = std::to_string(block.level) + ".";
                const float wide = body_->CalcTextSizeA(size, FLT_MAX, 0.0f, number.c_str()).x;
                ImGui::GetWindowDrawList()->AddText(body_, size, at + ImVec2(indent - 8.0f * scale_ - wide, std::floor((row - size) * 0.5f)),
                                                    colour(kMuted), number.c_str());
            }
            ImGui::SetCursorScreenPos(at + ImVec2(indent, 0.0f));
            rich(block.text, width - indent);
            break;
        }
        case BlockKind::table: {
            const std::size_t columns = block.rows.front().size();
            if (columns == 0) break;
            std::vector<float> natural(columns, 0.0f);
            for (const auto& cells : block.rows)
                for (std::size_t column = 0; column < columns; ++column)
                    natural[column] = std::max(natural[column], bold_->CalcTextSizeA(size, FLT_MAX, 0.0f, plain_text(cells[column]).c_str()).x);
            ImGui::PushID(&block);
            constexpr ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_RowBg |
                                              ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX;
            if (ImGui::BeginTable("table", static_cast<int>(columns), flags, ImVec2(width, 0.0f))) {
                for (std::size_t column = 0; column < columns; ++column)
                    ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthStretch, std::clamp(natural[column], 60.0f * scale_, width * 0.62f));
                for (std::size_t row = 0; row < block.rows.size(); ++row) {
                    ImGui::TableNextRow(row == 0 ? ImGuiTableRowFlags_Headers : ImGuiTableRowFlags_None);
                    if (row == 0) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, colour(kRaised));
                    for (const Line& cell : block.rows[row]) {
                        ImGui::TableNextColumn();
                        rich(cell, ImGui::GetContentRegionAvail().x, row == 0, row == 0);
                    }
                }
                ImGui::EndTable();
            }
            ImGui::PopID();
            break;
        }
        case BlockKind::code:
            ImGui::PushStyleColor(ImGuiCol_ChildBg, rgb(kRaised));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale_, 10.0f * scale_));
            ImGui::BeginChild(ImGui::GetID(&block), ImVec2(width, 0.0f),
                              ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                              ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::TextUnformatted(block.code.c_str());
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            break;
        case BlockKind::rule: ImGui::Separator(); break;
        }
        // A heading stands close to what it heads, blocks apart, the items of a list closer.
        if (block.kind == BlockKind::heading) ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 3.0f * scale_);
        else if (!compact && !(listed(index) && listed(index + 1))) ImGui::Dummy(ImVec2(0.0f, 5.0f * scale_));
    }
}

void View::rich(const Line& line, float width, bool strong, bool faint, float leading, unsigned tint) {
    const float size = ImGui::GetFontSize();
    const float pad = std::round(4.0f * scale_);
    const auto font_of = [&](Style style) { return strong || style == Style::bold || style == Style::link || style == Style::lead ? bold_ : body_; };
    const auto measure = [&](const std::string& text, Style style) {
        return font_of(style)->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x + (style == Style::code ? pad * 2.0f : 0.0f);
    };
    const std::vector<Placed> placed = lay_out(line, width, measure);
    const float row = std::round(size * leading);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    int rows = 1;
    std::optional<std::size_t> lit;
    // Links and code spans take their clicks first, so that a hovered link is underlined in every piece.
    ImGui::PushID(&line);
    for (std::size_t index = 0; index < placed.size(); ++index) {
        const Placed& piece = placed[index];
        rows = std::max(rows, piece.row + 1);
        const Span& span = line[piece.span];
        if (span.style != Style::link && span.style != Style::code) continue;
        ImGui::SetCursorScreenPos(origin + ImVec2(piece.x, row * static_cast<float>(piece.row)));
        ImGui::PushID(static_cast<int>(index));
        const bool clicked = control("##piece", ImVec2(std::max(piece.width, 1.0f), row));
        ImGui::PopID();
        nav_cursor(4.0f * scale_);
        const bool hovered = ImGui::IsItemHovered();
        if (!hovered && !clicked) continue;
        hand_when_hovered();
        if (!span.target.empty()) {
            lit = piece.span;
            const int section = section_of(guide_, span.target);
            const std::string address = section >= 0 || span.target.starts_with("http") ? span.target
                                        : std::string(kProjectPage) + "/blob/main/docs/" + span.target;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip))
                ImGui::SetTooltip("%s", section >= 0 ? guide_.sections[static_cast<std::size_t>(section)].title.c_str() : address.c_str());
            if (clicked && section >= 0) {
                section_ = section;
                section_changed_ = true;
                screen_ = Screen::help;
            } else if (clicked) {
                open_url(address.c_str());
            }
        } else {
            if (clicked) {
                ImGui::SetClipboardText(span.text.c_str());
                copied_ = span.text;
                copied_at_ = ImGui::GetTime();
            }
            const bool fresh = copied_ == span.text && ImGui::GetTime() - copied_at_ < 1.5;
            if (fresh || ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", fresh ? "Copied" : "Click to copy");
        }
    }
    ImGui::PopID();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (const Placed& piece : placed) {
        const Span& span = line[piece.span];
        const ImVec2 at = origin + ImVec2(piece.x, row * static_cast<float>(piece.row) + std::floor((row - size) * 0.5f));
        const bool on = lit == piece.span;
        if (span.style == Style::code) {
            draw->AddRectFilled(at + ImVec2(0.0f, -2.0f * scale_), at + ImVec2(piece.width, size + 2.0f * scale_), colour(kRaised), 4.0f * scale_);
            const unsigned ink = span.target.empty() ? 0xd8e6d8 : on ? 0xc4f0c9 : kLink;
            draw->AddText(body_, size, at + ImVec2(pad, 0.0f), colour(ink), piece.text.c_str());
        } else if (span.style == Style::link) {
            draw->AddText(bold_, size, at, colour(on ? 0xc4f0c9 : kLink), piece.text.c_str());
        } else {
            const unsigned ink = span.style == Style::lead ? kGreen
                               : tint                       ? tint
                               : faint ? (span.style == Style::bold ? kGreen : kMuted)
                               : strong || span.style == Style::bold ? 0xffffff : kText;
            draw->AddText(font_of(span.style), size, at, colour(ink), piece.text.c_str());
        }
        // A link is underlined as ImGui's own are, so a bold green name beside it does not pass for one.
        const bool linked = !span.target.empty() && (span.style == Style::link || span.style == Style::code);
        if (on || linked)
            draw->AddLineH(at.x, at.x + piece.width, at.y + size + 1.0f, colour(on ? 0xc4f0c9 : kLink), std::max(1.0f, scale_));
    }
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2(width, row * static_cast<float>(rows)));
}

void View::about() {
    page_title("Disruptor Recompiled");
    ImGui::TextDisabled("Version %s", shown_version(DISRUPTOR_BUILD_VERSION).c_str());
    ImGui::Spacing();
    wrapped("A native PC static recompilation of Disruptor (USA, SLUS-00224), built on PSXRecomp\n"
            "No game data is included: the game runs from your own disc");
    ImGui::Spacing();
    ImGui::TextLinkOpenURL("Project page", kProjectPage);
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::TextLinkOpenURL("Releases", kReleasesPage);
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::TextLinkOpenURL("RecompTeam on GitHub", kTeamPage);
    ImGui::SameLine();
    ImGui::TextDisabled("|");
    ImGui::SameLine();
    ImGui::TextLinkOpenURL("Community Discord", kDiscord);
    std::error_code missing;
    const fs::path licences = session_.program() / "licenses";
    if (fs::is_directory(licences, missing)) {
        ImGui::SameLine();
        ImGui::TextDisabled("|");
        ImGui::SameLine();
        if (ImGui::TextLink("Licences")) open_folder(licences);
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    const auto folder = [this](const char* label, const fs::path& path, const char* id) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", label);
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        const std::string full = utf8(path), shown = middle_cut(full, ImGui::GetContentRegionAvail().x);
        ImGui::TextUnformatted(shown.c_str());
        if (shown != full) tooltip(full.c_str());
        ImGui::TableNextColumn();
        ImGui::PushID(id);
        if (ImGui::Button("Open")) open_folder(path);
        ImGui::PopID();
    };
    if (ImGui::BeginTable("folders", 3, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed);
        folder("Your saves and settings", session_.data(), "data");
        folder("Program", session_.program(), "program");
        ImGui::EndTable();
    }
}

} // namespace disruptor::launcher
