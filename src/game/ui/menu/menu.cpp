#include "game/ui/menu/menu.h"
#include "game/ui/menu/pc_page.h"

#ifdef PSX_HAVE_VULKAN
#include "gpu_vk_ui.h"
#include "gpu_vk_renderer.h"
#include "imgui_impl_vulkan.h"
#include "imgui_internal.h"
#include <memory>
#include <unordered_map>
#endif

namespace disruptor::menu {

extern "C" const unsigned char disruptor_window_icon_bmp[];
extern "C" const std::size_t disruptor_window_icon_bmp_size;

DevMenuState g_menu;

#ifdef PSX_HAVE_VULKAN
namespace {
bool ui_built;
VkFormat ui_format;
std::unordered_map<unsigned, std::unique_ptr<ImTextureData>> ui_pictures;
unsigned next_picture = 1;
int prepare_vk(int width,int height);
void render_vk(VkCommandBuffer commands,VkRenderPass pass,VkFormat format);
int visible_vk();
}
#endif

void set_display_samples(int samples, bool per_sample) {
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) {
        vk_renderer_set_multisampling(samples, per_sample);
        return;
    }
#endif
    gl_renderer_set_multisampling(samples);
    gl_renderer_set_sample_shading(per_sample);
}
int display_samples() {
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) return vk_renderer_multisampling();
#endif
    return gl_renderer_multisampling();
}
bool display_sample_shading() {
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) return vk_renderer_sample_shading() != 0;
#endif
    return gl_renderer_sample_shading() != 0;
}

unsigned menu_picture(const unsigned char *rgb, int width, int height) {
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) {
        if (!g_menu.imgui_ready || !rgb || width < 1 || height < 1 || width > 16384 || height > 16384) return 0;
        auto texture = std::make_unique<ImTextureData>();
        texture->Create(ImTextureFormat_RGBA32, width, height);
        unsigned char *rgba = texture->Pixels;
        for (size_t pixel = 0, count = (size_t)width * height; pixel < count; ++pixel) {
            std::memcpy(rgba + pixel * 4, rgb + pixel * 3, 3);
            rgba[pixel * 4 + 3] = 255;
        }
        unsigned handle;
        do { handle = next_picture++; } while (!handle || ui_pictures.contains(handle));
        auto &registered = ui_pictures.emplace(handle, std::move(texture)).first->second;
        ImGui::RegisterUserTexture(registered.get());
        return handle;
    }
#endif
    return gl_renderer_picture(rgb, width, height);
}

void menu_picture_free(unsigned picture) {
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) {
        const auto found = ui_pictures.find(picture);
        if (found != ui_pictures.end()) found->second->WantDestroyNextFrame = true;
        return;
    }
#endif
    gl_renderer_picture_free(picture);
}

ImTextureRef menu_texture(unsigned picture) {
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) {
        const auto found = ui_pictures.find(picture);
        return found == ui_pictures.end() ? ImTextureRef() : found->second->GetTexRef();
    }
#endif
    return ImTextureRef(static_cast<ImTextureID>(picture));
}

namespace {
ReturnTo hint_parent = ReturnTo::none;

// The launcher's icon on the game's window and in the taskbar.
void set_window_icon(SDL_Window *window) {
    if (!window) return;
#if defined(PSX_SDL3)
    SDL_Surface *icon = SDL_LoadBMP_IO(SDL_IOFromConstMem(disruptor_window_icon_bmp, disruptor_window_icon_bmp_size), true);
#else
    SDL_Surface *icon = SDL_LoadBMP_RW(
        SDL_RWFromConstMem(disruptor_window_icon_bmp, static_cast<int>(disruptor_window_icon_bmp_size)), 1);
#endif
    if (!icon) return;
    SDL_SetWindowIcon(window, icon);
#if defined(PSX_SDL3)
    SDL_DestroySurface(icon);
#else
    SDL_FreeSurface(icon);
#endif
}

bool imgui_sdl_init(SDL_Window *window) {
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) {
#if defined(PSX_SDL3)
        return ImGui_ImplSDL3_InitForVulkan(window);
#else
        return ImGui_ImplSDL2_InitForVulkan(window);
#endif
    }
#endif
#if defined(PSX_SDL3)
    return ImGui_ImplSDL3_InitForOpenGL(window, SDL_GL_GetCurrentContext());
#else
    return ImGui_ImplSDL2_InitForOpenGL(window, SDL_GL_GetCurrentContext());
#endif
}

void imgui_sdl_shutdown() {
#if defined(PSX_SDL3)
    ImGui_ImplSDL3_Shutdown();
#else
    ImGui_ImplSDL2_Shutdown();
#endif
}

#if DISRUPTOR_DEV_TOOLS
void imgui_sdl_new_frame() {
#if defined(PSX_SDL3)
    ImGui_ImplSDL3_NewFrame();
#else
    ImGui_ImplSDL2_NewFrame();
#endif
}
#endif

void imgui_sdl_process_event(const SDL_Event *event) {
#if defined(PSX_SDL3)
    (void)ImGui_ImplSDL3_ProcessEvent(event);
#else
    (void)ImGui_ImplSDL2_ProcessEvent(event);
#endif
}

void apply_disruptor_style() {
    ImGui::StyleColorsDark();
    ImGuiStyle &style = ImGui::GetStyle();
    style.WindowRounding = 5.0f;
    style.ChildRounding = 4.0f;
    style.FrameRounding = 3.0f;
    style.PopupRounding = 4.0f;
    style.ScrollbarRounding = 4.0f;
    style.GrabRounding = 3.0f;

    const ImVec4 green(0.20f, 0.78f, 0.34f, 1.00f);
    const ImVec4 green_hover(0.28f, 0.90f, 0.43f, 1.00f);
    const ImVec4 green_active(0.14f, 0.62f, 0.27f, 1.00f);
    style.Colors[ImGuiCol_CheckMark] = green_hover;
    style.Colors[ImGuiCol_CheckboxSelectedBg] = style.Colors[ImGuiCol_FrameBg];
    style.Colors[ImGuiCol_SliderGrab] = green;
    style.Colors[ImGuiCol_SliderGrabActive] = green_hover;
    style.Colors[ImGuiCol_Header] = ImVec4(0.10f, 0.38f, 0.18f, 1.00f);
    style.Colors[ImGuiCol_HeaderHovered] = green_active;
    style.Colors[ImGuiCol_HeaderActive] = green;
    style.Colors[ImGuiCol_Button] = ImVec4(0.10f, 0.34f, 0.17f, 1.00f);
    style.Colors[ImGuiCol_ButtonHovered] = green_active;
    style.Colors[ImGuiCol_ButtonActive] = green;
}

bool init_graphics() {
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) {
        PsxVkUiInfo gpu{};
        if (!vk_renderer_ui_info(&gpu)) return false;
        const auto load = [](const char *name, void *data) {
            const auto &info = *static_cast<const PsxVkUiInfo *>(data);
            return info.load(info.instance, name);
        };
        if (!ImGui_ImplVulkan_LoadFunctions(VK_API_VERSION_1_1, load, &gpu)) return false;
        ImGui_ImplVulkan_InitInfo info{};
        info.ApiVersion = VK_API_VERSION_1_1;
        info.Instance = gpu.instance; info.PhysicalDevice = gpu.physical; info.Device = gpu.device;
        info.QueueFamily = gpu.family; info.Queue = gpu.queue;
        info.MinImageCount = info.ImageCount = gpu.frames;
        info.DescriptorPoolSize = 4096;
        info.PipelineInfoMain.RenderPass = gpu.pass;
        info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
        if (!ImGui_ImplVulkan_Init(&info)) return false;
        ui_format = gpu.format;
        vk_renderer_ui_bind(visible_vk,prepare_vk,render_vk);
        return true;
    }
#endif
    return ImGui_ImplOpenGL3_Init("#version 330 core");
}

bool initialize_imgui() {
    if (g_menu.imgui_ready) return true;
    if (!g_menu.window || (g_menu.backend != PSX_HOST_UI_BACKEND_OPENGL && g_menu.backend != PSX_HOST_UI_BACKEND_VULKAN)) return false;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    /* Persist only the reviewed gameplay/presentation fields below.  ImGui's
     * ambient layout file is deliberately disabled: it is relative-path,
     * independently written, and outside our atomic settings contract. */
    io.IniFilename = nullptr;
    apply_disruptor_style();

    if (!imgui_sdl_init(g_menu.window)) {
        ImGui::DestroyContext();
        std::fprintf(stderr,
                     "disruptor: developer menu SDL backend initialization failed\n");
        return false;
    }
    if (!init_graphics()) {
        imgui_sdl_shutdown();
        ImGui::DestroyContext();
        std::fprintf(stderr,
                     "disruptor: settings menu graphics initialization failed\n");
        return false;
    }

    g_menu.imgui_ready = true;
#if DISRUPTOR_DEV_TOOLS
    std::fprintf(stdout, "disruptor: developer menu ready (press ` to open)\n");
#else
    std::fprintf(stdout, "disruptor: in-game options ready\n");
#endif
    return true;
}

void start_shown_recording() {
    g_menu.record_shown = false;
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const fs::path folder = g_preferences.path.parent_path() / "shown" / std::to_string(now);
    std::error_code failed;
    fs::create_directories(folder, failed);
    if (failed) {
        g_menu.shown_note = "The folder for the pictures could not be made";
        return;
    }
    g_menu.shown_note = gl_renderer_record_shown(utf8(folder).c_str(), 120, 240, 960) ? "Last recording: " + utf8(folder)
                                                                                      : "The recording could not start";
}

}  // namespace

void set_menu_open(bool open) {
    if (open == g_menu.open) return;
    if (open) {
        disruptor_selection_wheel_cancel();
        g_menu.restore_mouse_capture = disruptor_mouse_captured() != 0;
        if (g_menu.restore_mouse_capture)
            (void)disruptor_mouse_set_captured(0);
        g_menu.open = true;
    } else {
        if (g_menu.options_hint) {
            pc_close();
            back_sound.store(hint_parent);
        }
        capsule::note_options(false);
        g_menu.open = false;
        g_menu.options_hint = false;
        (void)flush_preferences();
        if (g_menu.record_shown) start_shown_recording();
        if (g_menu.restore_mouse_capture)
            (void)disruptor_mouse_set_captured(1);
        g_menu.restore_mouse_capture = false;
    }
}

extern "C" void disruptor_options_hint_open(void) {
    gl_renderer_render_thread_sync("options hint");
    if (!g_menu.imgui_ready || g_menu.open) return;
    hint_parent = disruptor_main_menu_shown() ? ReturnTo::title : ReturnTo::pause;
    pc_open(hint_parent);
    g_menu.options_hint = true;
    capsule::note_options(true);
    set_menu_open(true);
}

namespace {

bool key_down(const SDL_Event *event, SDL_Scancode scancode) {
    if (!event || event->type != SDL_KEYDOWN) return false;
#if defined(PSX_SDL3)
    return event->key.scancode == scancode;
#else
    return event->key.keysym.scancode == scancode;
#endif
}

/* The modifiers the event carries: the keyboard's state now may be a release later. */
int key_held(const SDL_Event *event) {
#if defined(PSX_SDL3)
    return event->key.mod;
#else
    return event->key.keysym.mod;
#endif
}

bool scancode_event(const SDL_Event *event, SDL_Scancode scancode) {
    return key_down(event, scancode) && !event->key.repeat;
}

#if DISRUPTOR_DEV_TOOLS
/* PSX_DISRUPTOR_MENU_TAB names a tab to open the menu on at the first frame, for its picture without a click. */
const char *g_asked_tab = std::getenv("PSX_DISRUPTOR_MENU_TAB");

ImGuiTabItemFlags asked_tab(const char *name) {
    if (!g_asked_tab || std::strcmp(g_asked_tab, name) != 0) return 0;
    g_asked_tab = nullptr;
    return ImGuiTabItemFlags_SetSelected;
}

void draw_menu() {
    char picked[4096];
    if (psx_host_pick_disc_image_poll(picked, static_cast<int>(sizeof picked)) == 1) mark_language_disc(picked);
    bool keep_open = g_menu.open;
    const ImVec2 room = ImGui::GetIO().DisplaySize;
    const bool display_changed = room.x != g_menu.menu_display.x || room.y != g_menu.menu_display.y;
    if (display_changed) {
        const auto [width, height] = g_preferences.pending.settings_menu_size;
        const ImVec2 minimum = ImGui::GetStyle().WindowMinSize;
        ImGui::SetNextWindowSize(
            ImVec2(std::min(width > 0 ? static_cast<float>(width) : 880.0f, std::max(minimum.x, room.x - 32.0f)),
                   std::min(height > 0 ? static_cast<float>(height) : 640.0f, std::max(minimum.y, room.y - 32.0f))),
            ImGuiCond_Always);
        g_menu.menu_display = room;
    }
    if (ImGui::Begin("Disruptor Settings", &keep_open,
                     ImGuiWindowFlags_NoCollapse)) {
        const ImVec2 size = ImGui::GetWindowSize();
        if (!display_changed && g_menu.menu_size.x > 0.0f &&
            (size.x != g_menu.menu_size.x || size.y != g_menu.menu_size.y)) {
            g_preferences.pending.settings_menu_size = {static_cast<int>(std::lround(size.x)),
                                                        static_cast<int>(std::lround(size.y))};
            g_preferences.menu_size_changed = true;
        }
        g_menu.menu_size = size;
        ImGui::PushTextWrapPos(0.0f);  // a long note wraps at the window's edge, where it used to be cut off
        ImGui::TextDisabled("Press ` to toggle");
        ImGui::TextDisabled("Escape closes the menu");
        ImGui::TextColored(ImVec4(1.0f, 0.73f, 0.25f, 1.0f),
                           "The game is not paused while this menu is open");

        if (ImGui::BeginTabBar("DisruptorDevTabs")) {
            if (ImGui::BeginTabItem("Controls")) {
                draw_controls_tab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Display")) {
                draw_display_tab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Graphics")) {
                draw_enhancements_tab();
                draw_experimental_tab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Audio")) {
                draw_audio_tab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Language")) {
                draw_language_tab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("System")) {
                draw_system_tab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Debug")) {
                draw_debug_tab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Cheats")) {
                draw_cheats_tab();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Achievements", nullptr, asked_tab("Achievements"))) {
                draw_achievements_tab();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
    if (!keep_open && g_menu.open) set_menu_open(false);
}
#endif

void on_runtime_ready(void *, SDL_Window *window, int backend) {
    disruptor_cheats_reset_session();
    disruptor_far_rendering_reset_session();
    disruptor_billboard_aspect_set_site_mask(
        disruptor_billboard_aspect_all_site_mask());
    disruptor_mouse_recenter_vertical();
    disruptor_high_precision_camera_set_enabled(0);
    gte_ws_set_far_threshold(900);
    gte_ws_set_backdrop_repair_enabled(0);
    g_menu.window = window;
#if defined(PSX_SDL3)
    g_menu.pad_in_use.start(settings::pad_shown(g_menu.pad_in_use));
    disruptor_mouse_cursor_set_pad(g_menu.pad_in_use.hide_pointer());
#endif
    g_menu.backend = backend;
    set_window_icon(window);
    load_preferences_for_session();
    (void)initialize_imgui();
    if (g_menu.imgui_ready) pc_start_session();
    disruptor_selection_wheels_set_available(g_menu.imgui_ready);
}

void on_runtime_shutdown(void *) {
    disruptor_selection_wheels_set_available(0);
    disruptor_cheats_reset_session();
    disruptor_far_rendering_reset_session();
    disruptor_billboard_aspect_set_site_mask(
        disruptor_billboard_aspect_all_site_mask());
    disruptor_mouse_recenter_vertical();
    disruptor_high_precision_camera_set_enabled(0);
    gte_ws_set_far_threshold(900);
    gte_ws_set_backdrop_repair_enabled(0);
    (void)flush_preferences();
    if (disruptor_mouse_captured())
        (void)disruptor_mouse_set_captured(0);
    if (g_menu.options_hint) pc_close();
    g_menu.options_hint = false;
    g_menu.open = false;
    g_menu.restore_mouse_capture = false;
    if (g_menu.imgui_ready) {
        gl_renderer_render_thread_sync("menu");
        reset_state_browser_ui();
        release_achievement_pictures();
        for (const unsigned picture : g_menu.capsule_film) menu_picture_free(picture);
        for (const auto &entry : g_menu.capsule_thumbs) menu_picture_free(entry.second.picture);
#ifdef PSX_HAVE_VULKAN
        if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) {
            vk_renderer_ui_bind(nullptr,nullptr,nullptr);
            vk_renderer_ui_wait();
            ImGui_ImplVulkan_Shutdown();
            for (const auto &entry : ui_pictures) ImGui::UnregisterUserTexture(entry.second.get());
            ui_pictures.clear();
        } else
#endif
        ImGui_ImplOpenGL3_Shutdown();
        pc_release_atlas();
        imgui_sdl_shutdown();
        ImGui::DestroyContext();
    }
    disruptor_mouse_cursor_set_pad(0);
    g_menu = DevMenuState{};
}

int on_sdl_event(void *, const SDL_Event *event) {
#if defined(PSX_SDL3)
    if (event) {
        const Uint32 type = event->type;
        const bool was_hidden = g_menu.pad_in_use.hide_pointer();
        g_menu.pad_in_use.note(*event);
        if (was_hidden != g_menu.pad_in_use.hide_pointer())
            disruptor_mouse_cursor_set_pad(g_menu.pad_in_use.hide_pointer());
        if (type == SDL_EVENT_MOUSE_MOTION || type == SDL_EVENT_MOUSE_BUTTON_DOWN || type == SDL_EVENT_MOUSE_WHEEL || type == SDL_EVENT_KEY_DOWN ||
            type == SDL_EVENT_GAMEPAD_BUTTON_DOWN)
            disruptor_menu_activity();
    }
#endif
    // Keep the wheel's fallback axes current even when a menu consumes the event.
    if (event && event->type == SDL_CONTROLLERAXISMOTION) {
#if defined(PSX_SDL3)
        disruptor_selection_wheel_controller_axis(event->gaxis.axis, event->gaxis.value);
#else
        disruptor_selection_wheel_controller_axis(event->caxis.axis, event->caxis.value);
#endif
    }
    if (event && event->type == SDL_CONTROLLERDEVICEREMOVED) {
        disruptor_selection_wheel_cancel();
        disruptor_selection_wheel_controller_axis(0, 0);
        disruptor_selection_wheel_controller_axis(1, 0);
    }
    if (event && g_menu.options_hint) {
        (void)state_browser_event(event, false);
        return pc_event(*event) ? 1 : 0;
    }
    if (state_browser_event(event, !g_menu.open)) return 1;
#if DISRUPTOR_DEV_TOOLS
    if (g_menu.imgui_ready && scancode_event(event, SDL_SCANCODE_GRAVE)) {
        set_menu_open(!g_menu.open);
        return 1;
    }
    if (g_menu.open && scancode_event(event, SDL_SCANCODE_ESCAPE)) {
        disruptor_menu_back_taken();
        set_menu_open(false);
        return 1;
    }
#endif
    if (disruptor_selection_wheel_open()) {
        if (scancode_event(event, SDL_SCANCODE_ESCAPE)) {
            disruptor_menu_back_taken();
            disruptor_selection_wheel_cancel();
        }
        return 1;
    }
    if (!g_menu.open && scancode_event(event, SDL_SCANCODE_ESCAPE))
        disruptor_intro_skip_request();
    if (!g_menu.open && key_down(event, SDL_SCANCODE_F11) && (key_held(event) & KMOD_CTRL) != 0 &&
        disruptor_capsule_mark(event->key.repeat ? 1 : 0))
        return 1;
    if (!g_menu.open && key_down(event, SDL_SCANCODE_F12)) {
        const int held = key_held(event);
        disruptor_capsule_key(event->key.repeat ? 1 : 0, (held & KMOD_CTRL) != 0, (held & KMOD_SHIFT) != 0);
        return 1;
    }
    /* While a capsule's state is saved or loaded the save state keys would act in its folder. */
    for (int key = SDL_SCANCODE_F1; !g_menu.open && key <= SDL_SCANCODE_F11; ++key)
        if (key_down(event, static_cast<SDL_Scancode>(key)) && disruptor_capsule_holds_states()) return 1;
    if (!g_menu.open || !g_menu.imgui_ready) return 0;
    gl_renderer_render_thread_sync("menu");  /* the render thread may still draw the crosshair through ImGui */
    imgui_sdl_process_event(event);
    return 1;
}

std::uint32_t crosshair_apart();
void take_crosshair();

uint32_t current_flags(void *) {
    if (disruptor_selection_wheel_open())
        return PSX_HOST_UI_VISIBLE;
    const bool replay = !g_menu.open && capsule::replay_options();
    // Opening either menu must keep the OpenGL presenter and its viewport active.
    uint32_t menu_layer = g_menu.backend == PSX_HOST_UI_BACKEND_OPENGL ? PSX_HOST_UI_LAYER : 0u;
    if (menu_layer && g_menu.imgui_ready && (replay || g_menu.options_hint) &&
        disruptor_pc_paused() && !pc::page.preview && pc::page.repeat == pc::Action::none && !achievements_overlay_shown())
        menu_layer |= PSX_HOST_UI_PAUSED_WORLD;
    if (replay) return PSX_HOST_UI_VISIBLE | menu_layer;
    if (!g_menu.open || !g_menu.imgui_ready) {
        if (state_browser_captures())
            return PSX_HOST_UI_CAPTURE_KEYBOARD | PSX_HOST_UI_CAPTURE_MOUSE | PSX_HOST_UI_CAPTURE_GAMEPAD | PSX_HOST_UI_VISIBLE | PSX_HOST_UI_LAYER;
        const bool achievements = achievements_overlay_shown();
        const bool pointing = disruptor_menu_pointing() != 0 || password_hint_shown() || state_browser_shown();
        const bool crosshair = disruptor_mouse_crosshair_shown() != 0;
        if (crosshair && !achievements && !pointing && !disruptor_capsule_notice()) return crosshair_apart();
        if (menu_layer && g_menu.imgui_ready && pointing && !crosshair && !achievements && !disruptor_capsule_notice() &&
            !password_hint_shown() && !capsule::replay_slots().selected && disruptor_pc_paused() && pause_row_only())
            return PSX_HOST_UI_VISIBLE | menu_layer | PSX_HOST_UI_PAUSED_WORLD;
        if (crosshair) take_crosshair();
        return disruptor_capsule_notice() || achievements || pointing || crosshair ? PSX_HOST_UI_VISIBLE | PSX_HOST_UI_LAYER : 0u;
    }
    return PSX_HOST_UI_CAPTURE_KEYBOARD |
           PSX_HOST_UI_CAPTURE_MOUSE |
           PSX_HOST_UI_CAPTURE_GAMEPAD |
           PSX_HOST_UI_VISIBLE | menu_layer;
}

}  // namespace

namespace {
disruptor::crosshair::Style g_crosshair_style{.size = PSXRecompV4::kDisruptorCrosshairSizeDefault};
disruptor::crosshair::ImpactStyle g_impact_style;
std::atomic<std::uint64_t> g_crosshair_taken{0};  /* the crosshair as the game's thread last answered the flags for it */
thread_local std::uint64_t g_crosshair_drawn = 0;
thread_local int g_crosshair_scissor[4];
thread_local std::uint64_t g_crosshair_presented = 0;
thread_local bool g_crosshair_presenting = false;

void take_crosshair() {
    g_crosshair_taken.store(disruptor::crosshair::packed(g_crosshair_style, {}, g_impact_style), std::memory_order_release);
}

std::uint64_t present_crosshair(int display_y) {
    if (!disruptor_mouse_crosshair_shown()) return 0;
    const std::uint64_t base = g_crosshair_taken.load(std::memory_order_acquire);
    if (!base || !impact_indicator::enabled()) return base;
    const auto impact = impact_indicator::shown(display_y);
    return disruptor::crosshair::with_impact(base, impact);
}

/* The crosshair alone, taken on the game's thread: the render thread draws it and nothing that thread may be changing. */
std::uint32_t crosshair_apart() {
    constexpr std::uint32_t kLayer = PSX_HOST_UI_VISIBLE | PSX_HOST_UI_LAYER;
    if (!g_menu.imgui_ready || disruptor_state_screen_hiding()) return kLayer;
    take_crosshair();
    return kLayer | PSX_HOST_UI_APART;
}
}  // namespace

extern "C" std::uint64_t psx_game_crosshair_snapshot(void) {
    return g_crosshair_presenting ? g_crosshair_presented : g_crosshair_taken.load(std::memory_order_acquire);
}

extern "C" std::uint64_t psx_game_crosshair_present_snapshot(int display_y) {
    return present_crosshair(display_y);
}

extern "C" std::uint64_t psx_game_crosshair_scale_snapshot(std::uint64_t snapshot, int picture_width,
                                                            int picture_height, int drawable_height) {
    const auto impact = disruptor::crosshair::unpacked_impact(snapshot);
    if (!impact.visible) return snapshot;
    return disruptor::crosshair::with_impact(snapshot,
                                             disruptor::crosshair::in_drawable(impact, picture_width, picture_height, drawable_height));
}

extern "C" void psx_game_crosshair_use_snapshot(std::uint64_t snapshot, int active) {
    g_crosshair_presented = snapshot;
    g_crosshair_presenting = active != 0;
}

extern "C" std::uint64_t psx_game_take_drawn_crosshair(int *scissor) {
    const std::uint64_t drawn = g_crosshair_drawn;
    g_crosshair_drawn = 0;
    if (drawn && scissor) std::copy_n(g_crosshair_scissor, 4, scissor);
    return drawn;
}

void set_crosshair_style(int shape, int size, int colour, int opacity) {
    g_crosshair_style = disruptor::crosshair::clamped({shape, size, colour, opacity});
}
int crosshair_shape() { return g_crosshair_style.shape; }
int crosshair_size() { return g_crosshair_style.size; }
int crosshair_colour() { return g_crosshair_style.colour; }
int crosshair_opacity() { return g_crosshair_style.opacity; }

void set_impact_style(int size, int colour, int opacity) {
    g_impact_style = disruptor::crosshair::clamped(disruptor::crosshair::ImpactStyle{size, colour, opacity});
}
int impact_size() { return g_impact_style.size; }
int impact_colour() { return g_impact_style.colour; }
int impact_opacity() { return g_impact_style.opacity; }

void draw_arrow_at(float x, float y, int width, int height) {
    if (disruptor_mouse_cursor_suppressed()) return;
    namespace pointer = disruptor::menu_pointer;
    int numerator = 4, denominator = 3;
    psx_host_video_get_display_aspect(&numerator, &denominator);
    const int texel = pointer::arrow_texel(width, height, numerator, denominator);
    if (texel <= 0) return;
    const float left_edge = std::round(x), top_edge = std::round(y);
    ImDrawList *draw = ImGui::GetForegroundDrawList();
    for (size_t row = 0; row < pointer::kArrow.size(); ++row) {
        const std::string_view line = pointer::kArrow[row];
        for (size_t column = 0; column < line.size(); ++column) {
            const std::optional<pointer::Rgb> colour = pointer::arrow_colour(line[column]);
            if (!colour) continue;
            const float left = left_edge + static_cast<float>(column * texel);
            const float top = top_edge + static_cast<float>(row * texel);
            const float right = left + static_cast<float>(texel);
            const float bottom = top + static_cast<float>(texel);
            draw->AddRectFilled(ImVec2(left, top), ImVec2(right, bottom), IM_COL32(colour->r, colour->g, colour->b, 255));
        }
    }
}

namespace {

void draw_impact_marker(ImDrawList *draw, ImVec2 middle, int width, int height,
                        const disruptor::crosshair::Style &style, std::uint64_t snapshot) {
    const auto impact = disruptor::crosshair::unpacked_impact(snapshot);
    if (!impact.visible) return;
    disruptor::crosshair::draw_impact(draw, middle, width, height, style, disruptor::crosshair::unpacked_impact_style(snapshot), impact);
}

/* The fixed centre and optional estimate of the visible impact. */
void draw_crosshair(int width, int height) {
    if (!disruptor_mouse_crosshair_shown()) return;
    ImDrawList *draw = ImGui::GetForegroundDrawList();
    const ImVec2 middle(static_cast<float>(width) * 0.5f, static_cast<float>(height) * 0.5f);
    disruptor::crosshair::draw(draw, middle, height, g_crosshair_style);
    draw_impact_marker(draw, middle, width, height, g_crosshair_style, psx_game_crosshair_snapshot());
}

/* A menu's arrow at the pointer. */
void draw_menu_pointer(int width, int height) {
    float x = 0.0f, y = 0.0f;
    if (disruptor_mouse_menu_pointer_drawn(&x, &y)) draw_arrow_at(x, y, width, height);
}

void renderer_new_frame() {
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) {
        std::erase_if(ui_pictures, [](const auto &entry) {
            auto *texture = entry.second.get();
            if (!texture->WantDestroyNextFrame || texture->Status != ImTextureStatus_Destroyed) return false;
            ImGui::UnregisterUserTexture(texture);
            return true;
        });
        ImGui_ImplVulkan_NewFrame();
        return;
    }
#endif
    ImGui_ImplOpenGL3_NewFrame();
}

/* Without the SDL backend's frame: that one reads and captures the mouse, which is the game's while the menu is closed. */
void begin_plain_frame(int width, int height, bool prepared = false) {
    if (!prepared) renderer_new_frame();
    ImGuiIO &io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
}

void end_frame() {
    ImGui::Render();
#ifdef PSX_HAVE_VULKAN
    if (g_menu.backend == PSX_HOST_UI_BACKEND_VULKAN) {
        ui_built=true;
        return;
    }
#endif
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

// Include the actual anti-aliased fringe, impact marker and any other ImGui geometry in this layer.
void capture_crosshair_scissor(int width, int height) {
    g_crosshair_scissor[2] = 0;
    const ImDrawData *data = ImGui::GetDrawData();
    if (!data || !data->Valid || data->DisplayPos.x != 0 || data->DisplayPos.y != 0 ||
        data->DisplaySize.x != width || data->DisplaySize.y != height ||
        data->FramebufferScale.x != 1 || data->FramebufferScale.y != 1) return;
    float left = static_cast<float>(width), top = static_cast<float>(height), right = 0, bottom = 0;
    for (const ImDrawList *list : data->CmdLists) {
        for (const ImDrawCmd &cmd : list->CmdBuffer)
            if (cmd.UserCallback) return;
        for (const ImDrawVert &vertex : list->VtxBuffer) {
            const ImVec2 point = vertex.pos;
            if (!std::isfinite(point.x) || !std::isfinite(point.y)) return;
            left = std::min(left, point.x);
            right = std::max(right, point.x);
            top = std::min(top, point.y);
            bottom = std::max(bottom, point.y);
        }
    }
    if (left >= right || top >= bottom) return;
    const int x0 = static_cast<int>(std::max(0.0f, std::floor(left) - 2));
    const int x1 = static_cast<int>(std::min(static_cast<float>(width), std::ceil(right) + 2));
    const int y0 = static_cast<int>(std::max(0.0f, std::floor(top) - 2));
    const int y1 = static_cast<int>(std::min(static_cast<float>(height), std::ceil(bottom) + 2));
    g_crosshair_scissor[0] = x0;
    g_crosshair_scissor[1] = height - y1;
    g_crosshair_scissor[2] = x1 - x0;
    g_crosshair_scissor[3] = y1 - y0;
}

/* On the render thread: the crosshair as it was taken with the flags. */
void render_crosshair_apart(int width, int height) {
    begin_plain_frame(width, height);
    const std::uint64_t taken = psx_game_crosshair_snapshot();
    if (taken) {
        ImDrawList *draw = ImGui::GetForegroundDrawList();
        const ImVec2 middle(static_cast<float>(width) * 0.5f, static_cast<float>(height) * 0.5f);
        const auto style = disruptor::crosshair::unpacked(taken);
        disruptor::crosshair::draw(draw, middle, height, style);
        draw_impact_marker(draw, middle, width, height, style, taken);
    }
    end_frame();
    if (taken) capture_crosshair_scissor(width, height);
    g_crosshair_drawn = taken;
}

void render_notices(const char *word, int width, int height) {
    begin_plain_frame(width, height);
    /* While a save state's picture is taken nothing of the host's lies over the game. */
    const bool hiding = disruptor_state_screen_hiding() != 0;
    if (word && !hiding) {
        ImGui::SetNextWindowPos(ImVec2(16.0f, 16.0f));
        ImGui::Begin("##capsule", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
        ImGui::SetWindowFontScale(std::max(1.0f, static_cast<float>(height) / 360.0f));
        ImGui::TextColored(ImVec4(1.0f, 0.25f, 0.2f, 1.0f), "%s", word);
        ImGui::End();
    }
    if (!hiding) {
        draw_crosshair(width, height);
        draw_achievements_overlay(width, height);
        draw_password_hint(width, height);
        draw_state_browser(width, height);
        if (!state_browser_captures()) draw_menu_pointer(width, height);
    }
    end_frame();
}

static uint64_t prepared_layout;
static thread_local uint64_t drawn_layout;

extern "C" uint64_t psx_game_take_drawn_layout(void) { return std::exchange(drawn_layout, 0); }

extern "C" void psx_game_layout_presented(uint64_t layout, int width, int height, int hidden) {
    const std::scoped_lock lock(pc::layout_mutex);
    pc::shown_layout = {layout, width, height, hidden};
}

extern "C" int psx_game_prepare_pause_layer(int width, int height) {
    if (width <= 0 || height <= 0 || !g_menu.imgui_ready || (g_menu.open && !g_menu.options_hint) ||
        disruptor_selection_wheel_open()) return 0;
#if DISRUPTOR_DEV_TOOLS
    if (g_asked_tab) return 0;
#endif
    const bool replay = !g_menu.open && capsule::replay_options();
    if (replay && !g_menu.replay_shown) pc_open(ReturnTo::pause, true);
    g_menu.replay_shown = replay;
    begin_plain_frame(width, height, true);
    if (replay) draw_pause_row_behind_menu(width, height);
    if (replay || g_menu.options_hint) {
        pc_draw(width, height);
    } else {
        draw_pause_row_behind_menu(width, height);
        draw_menu_pointer(width, height);
    }
    ImGui::Render();
    prepared_layout = g_menu.options_hint ? pc::page.layout : 0;
    return 1;
}

extern "C" void psx_game_draw_pause_layer(int width, int height) {
    g_crosshair_drawn = 0;
    ImDrawData *data = ImGui::GetDrawData();
    if (!data || width <= 0 || height <= 0 || data->DisplaySize.x <= 0 || data->DisplaySize.y <= 0) return;
    // A resize in the queue must scale both viewport and clips until the game rebuilds the layout.
    const ImVec2 scale = data->FramebufferScale;
    data->FramebufferScale = ImVec2(width / data->DisplaySize.x, height / data->DisplaySize.y);
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplOpenGL3_RenderDrawData(data);
    data->FramebufferScale = scale;
    drawn_layout = prepared_layout;
}

void render_menu(void *, int width, int height) {
    g_crosshair_drawn = 0;
    if (psx_host_ui_render_apart()) {
        if (g_menu.imgui_ready) render_crosshair_apart(width, height);
        return;
    }
#if DISRUPTOR_DEV_TOOLS
    if (g_asked_tab && std::strcmp(g_asked_tab, "OptionsHint") == 0) {
        g_asked_tab = nullptr;
        disruptor_options_hint_open();
    } else if (g_asked_tab) set_menu_open(true);
#endif
    if (disruptor_selection_wheel_open()) {
        if (!initialize_imgui()) return;
        gl_renderer_set_host_ui_suspended(1);
        begin_plain_frame(width, height);
        disruptor::wheel::draw(width, height);
        draw_achievements_overlay(width, height);
        end_frame();
        return;
    }
    if (!g_menu.open && capsule::replay_options() && initialize_imgui()) {
        if (!g_menu.replay_shown) pc_open(disruptor_pc_paused() ? ReturnTo::pause : ReturnTo::title, true);
        g_menu.replay_shown = true;
        begin_plain_frame(width, height);
        draw_pause_row_behind_menu(width, height);
        pc_draw(width, height);
        draw_achievements_overlay(width, height);
        end_frame();
        return;
    }
    g_menu.replay_shown = false;
    if (!g_menu.open) {
        if (initialize_imgui()) render_notices(disruptor_capsule_notice(), width, height);
        return;
    }
    if (!g_menu.open || !initialize_imgui()) return;
    if (g_menu.options_hint) {
        begin_plain_frame(width, height);
        pc_draw(width, height);
        draw_achievements_overlay(width, height);
        end_frame();
        if (g_menu.backend == PSX_HOST_UI_BACKEND_OPENGL) drawn_layout = pc::page.layout;
        return;
    }
#if DISRUPTOR_DEV_TOOLS
    renderer_new_frame();
    imgui_sdl_new_frame();
    ImGui::NewFrame();
    draw_pause_row_behind_menu(width, height);
    draw_menu();
    if (disruptor_mouse_cursor_suppressed()) ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    draw_achievements_overlay(width, height);
    end_frame();
#endif
}

#ifdef PSX_HAVE_VULKAN
int visible_vk() {
#if DISRUPTOR_DEV_TOOLS
    if (g_asked_tab) return 1;
#endif
    return (psx_host_ui_capture_flags() & PSX_HOST_UI_VISIBLE) != 0;
}

int prepare_vk(int width,int height){
    ui_built=false;
    render_menu(nullptr,width,height);
    return ui_built;
}
void render_vk(VkCommandBuffer commands,VkRenderPass pass,VkFormat format){
    if (ui_format != format) {
        ImGui_ImplVulkan_PipelineInfo info{};
        info.RenderPass = pass; info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
        ImGui_ImplVulkan_CreateMainPipeline(&info);
        ui_format = format;
    }
    if(ImDrawData *draw=ImGui::GetDrawData())ImGui_ImplVulkan_RenderDrawData(draw,commands);
}
#endif

struct MenuRegistration {
    MenuRegistration() {
        PsxHostUiHooks hooks{};
        hooks.abi_version = PSX_HOST_UI_ABI_VERSION;
        hooks.struct_size = static_cast<uint32_t>(sizeof(hooks));
        hooks.on_runtime_ready = on_runtime_ready;
        hooks.on_runtime_shutdown = on_runtime_shutdown;
        hooks.on_sdl_event = on_sdl_event;
        hooks.flags = current_flags;
        hooks.render_gl = render_menu;
        if (!psx_host_ui_register(&hooks)) {
            std::fprintf(stderr,
                         "disruptor: settings menu registration failed\n");
        }
    }
};

MenuRegistration g_registration;

}  // namespace

}  // namespace disruptor::menu
