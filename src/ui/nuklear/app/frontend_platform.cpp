#include "ui/nuklear/render/scroll_motion.h"
#include "ui/nuklear/project/setup_panel.h"
#include "ui/frontend/options_notification_actions.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/app/frontend_events.h"
#include "ui/nuklear/app/frontend_frame_timing.h"
#include "ui/nuklear/app/frontend_menus.h"
#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/app/frontend_notifications.h"
#include "ui/nuklear/app/frontend_project_dialogs.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/workspace.h"
#include "ui/nuklear/app/command_menu.h"
#include "ui/nuklear/app/sdl_backend.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/player_preview.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/resize_cursor.h"
#include "ui/nuklear/chrome/text_input.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_bga_panel.h"
#include "ui/nuklear/compose/compose_generator_form.h"
#include "ui/nuklear/compose/compose_note_menu.h"
#include "ui/nuklear/compose/compose_panel.h"
#include "ui/nuklear/compose/compose_spectrogram_texture.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/metadata/metadata_state.h"
#include "ui/nuklear/render/font_atlas.h"
#include "ui/nuklear/render/interface_scale.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/render/vector_icons.h"
#include "ui/nuklear/resources/sound_import_runtime.h"
#include "ui/nuklear/timing/timing_state.h"

#include <SDL3/SDL.h>
#include <filesystem>
#include <span>
#include <string>
#include <utility>
#include <vector>

#if defined(WORMEDIT_HAS_MACOS_MENU)
#include "sys/app/macos_menu.h"
#endif

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;
using wormedit::ui::nuklear::editor_font_t;
using wormedit::ui::nuklear::interface_scale_t;
using wormedit::ui::nuklear::resize_cursor_t;

namespace {
static float headless_font_width(nk_handle, float height, const char*, int length) {
    return static_cast<float>(length) * height * 0.5f;
}

class RenderSubphaseScope {
  public:
    explicit RenderSubphaseScope(WormUiFrameRenderPhase phase)
        : previous_(worm_ui_frame_render_phase_begin(phase)) {}
    ~RenderSubphaseScope() { worm_ui_frame_render_phase_end(previous_); }
    RenderSubphaseScope(const RenderSubphaseScope&) = delete;
    auto operator=(const RenderSubphaseScope&) -> RenderSubphaseScope& = delete;
  private:
    uint32_t previous_;
};

struct frontend_platform_state_t {
    SDL_Window* window{};
    SDL_Renderer* renderer{};
    nk_context* context{};
    bool headless{};
    int headless_width{};
    int headless_height{};
    int last_window_width{};
    int last_window_height{};
    editor_font_t editor_font{};
    nk_user_font headless_font{
        .userdata = nk_handle_ptr(nullptr),
        .height = 15.0f,
        .width = headless_font_width,
    };
    nk_user_font headless_display_font = headless_font;
    nk_user_font headless_small_font = headless_font;
    nk_user_font headless_title_font = headless_font;
    interface_scale_t interface_scale{};
    interface_scale_t requested_interface_scale{};
    SDL_Cursor* resize_cursors[4]{};
    bool project_saving{};
    bool resize_cursors_attempted{};
    resize_cursor_t resize_cursor_applied{};
    std::vector<wormedit::ui::theme::field_lane_t> configured_lanes;
};
frontend_platform_state_t platform_state;
} // namespace

auto frontend::ui_window() -> SDL_Window* { return platform_state.window; }
auto frontend::ui_renderer() -> SDL_Renderer* { return platform_state.renderer; }
auto frontend::ui_context() -> nk_context* { return platform_state.context; }
auto frontend::headless() -> bool { return platform_state.headless; }
auto frontend::last_window_width() -> int { return platform_state.last_window_width; }
auto frontend::interface_scale() -> const interface_scale_t& { return platform_state.interface_scale; }

void frontend::remember_project_saving(const wormedit::ui::workspace_view_t* view) {
    platform_state.project_saving = view && view->file_jobs.saving.active;
}

// One pointer-shape path for every resize handle: stem lanes set a Compose flag, the dock
// requests through chrome/resize_cursor.h, and both land here once per frame.
static void apply_resize_cursor(wormedit::ui::nuklear::resize_cursor_t requested) {
    using wormedit::ui::nuklear::resize_cursor_t;
    if (platform_state.headless || !platform_state.window || !(SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO)) return;
    if (requested != resize_cursor_t::none && !platform_state.resize_cursors_attempted) {
        platform_state.resize_cursors_attempted = true;
        platform_state.resize_cursors[static_cast<int>(resize_cursor_t::horizontal)] =
            SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
        platform_state.resize_cursors[static_cast<int>(resize_cursor_t::vertical)] =
            SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
        platform_state.resize_cursors[static_cast<int>(resize_cursor_t::progress)] =
            SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_PROGRESS);
    }
    if (requested != resize_cursor_t::none && !platform_state.resize_cursors[static_cast<int>(requested)])
        requested = resize_cursor_t::none;
    if (requested == platform_state.resize_cursor_applied) return;
    auto* cursor = requested == resize_cursor_t::none ? SDL_GetDefaultCursor()
                                                      : platform_state.resize_cursors[static_cast<int>(requested)];
    if (cursor && SDL_SetCursor(cursor)) platform_state.resize_cursor_applied = requested;
}
void frontend::apply_stem_resize_cursor(bool requested) {
    apply_resize_cursor(requested ? wormedit::ui::nuklear::resize_cursor_t::horizontal
                                  : wormedit::ui::nuklear::resize_cursor_t::none);
}
static void shutdown_stem_resize_cursor() {
    apply_resize_cursor(wormedit::ui::nuklear::resize_cursor_t::none);
    if (SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO)
        for (auto*& cursor : platform_state.resize_cursors) {
            if (cursor) SDL_DestroyCursor(cursor);
            cursor = nullptr;
        }
    platform_state.resize_cursor_applied = wormedit::ui::nuklear::resize_cursor_t::none;
    platform_state.resize_cursors_attempted = false;
}

void frontend::clear_inactive_compose_controls(const wormedit::ui::workspace_view_t& view, bool focused) {
    if (!compose_area_shortcuts_active() || !focused || is_compose_input_occluded(view.compose)) {
        apply_stem_resize_cursor(false);
        worm_ui_nuklear_compose_state().dock_layout.pointer = {};
    }

}

bool frontend::frontend_event_window_matches(uint32_t window_id, bool allow_zero) {
    if (platform_state.headless) return window_id == 0;
    return platform_state.window && (window_id == SDL_GetWindowID(platform_state.window) ||
                        (allow_zero && window_id == 0));
}

bool frontend::frontend_window_size(int* width, int* height) {
    if (platform_state.headless) {
        platform_state.last_window_width = platform_state.interface_scale.logical_extent(platform_state.headless_width);
        platform_state.last_window_height = platform_state.interface_scale.logical_extent(platform_state.headless_height);
        if (width) *width = platform_state.last_window_width;
        if (height) *height = platform_state.last_window_height;
        return platform_state.headless_width > 0 && platform_state.headless_height > 0;
    }
    int current_width = 0;
    int current_height = 0;
    if (platform_state.window && SDL_GetWindowSize(platform_state.window, &current_width, &current_height) &&
        current_width > 0 && current_height > 0) {
        platform_state.last_window_width = platform_state.interface_scale.logical_extent(current_width);
        platform_state.last_window_height = platform_state.interface_scale.logical_extent(current_height);
    }
    if (platform_state.last_window_width <= 0 || platform_state.last_window_height <= 0) {
        return false;
    }
    *width = platform_state.last_window_width;
    *height = platform_state.last_window_height;
    return true;
}

static void reset_frontend_session() {
    platform_state.interface_scale = {};
    platform_state.requested_interface_scale = {};
    set_frame_timing_visible(false);
    worm_ui_nuklear_reset_setup_state();
    worm_ui_nuklear_reset_metadata_state();
    worm_ui_nuklear_reset_timing_state();
    worm_ui_nuklear_reset_audio_state();
    worm_ui_nuklear_reset_compose_panel();
}

void worm_ui_frontend_begin_project_session() {
    reset_compose_generator_form();
    worm_ui_nuklear_compose_state().clear_sound_slot_cursor();
    worm_ui_nuklear_reset_sound_import();
}

void worm_ui_frontend_set_project_directory(const char* path) {
    worm_ui_nuklear_set_project_directory(path);
}

static auto initialize_frontend(SDL_Window* window, SDL_Renderer* renderer,
                                int width, int height, bool headless) -> bool {
    if (platform_state.context || (headless ? width <= 0 || height <= 0 : !window || !renderer))
        return false;
    reset_frontend_session();
    reset_compose_area_menu();
    reset_frontend_menus(headless);

    auto& test_font = platform_state.headless_font;
    struct nk_context* context = headless
        ? nk_sdl_init_headless(nk_sdl_allocator(), &test_font)
        : nk_sdl_init(window, renderer, nk_sdl_allocator());
    if (!context) return false;
    if (headless) {
        platform_state.headless_display_font.height = 28;
        platform_state.headless_small_font.height = wormedit::ui::metrics::font_small;
        platform_state.headless_title_font.height = wormedit::ui::metrics::font_title;
        wormedit::ui::theme::display_font = &platform_state.headless_display_font;
        wormedit::ui::theme::small_font = &platform_state.headless_small_font;
        wormedit::ui::theme::title_font = &platform_state.headless_title_font;
    }
    if (!headless) {
        const auto font_directory = SDL_GetBasePath()
            ? std::filesystem::path{SDL_GetBasePath()} / "assets/fonts"
            : std::filesystem::path{"assets/fonts"};
        platform_state.editor_font.initialize(context, font_directory);
        wormedit::ui::theme::display_font = platform_state.editor_font.display_handle();
        wormedit::ui::theme::small_font = platform_state.editor_font.small_handle();
        wormedit::ui::theme::title_font = platform_state.editor_font.title_handle();
        const auto theme_directory = SDL_GetBasePath()
                                         ? std::filesystem::path{SDL_GetBasePath()} / "assets/themes"
                                         : std::filesystem::path{"assets/themes"};
        wormedit::ui::theme::load(theme_directory);
        wormedit::ui::chrome::apply_theme(context);
        nk_style_set_font(context, platform_state.editor_font.handle());
        if (!wormedit::ui::lucide::initialize(renderer)) {
            nk_sdl_shutdown(context);
            return false;
        }
        if (!SDL_StartTextInput(window)) {
            wormedit::ui::lucide::shutdown();
            nk_sdl_shutdown(context);
            return false;
        }
    } else {
        wormedit::ui::chrome::apply_theme(context);
        nk_style_set_font(context, &test_font);
    }
    platform_state.window = window;
    platform_state.renderer = renderer;
    worm_ui_nuklear_bga_set_renderer(renderer);
    worm_ui_nuklear_spectrogram_set_renderer(renderer);
    platform_state.context = context;
    platform_state.headless = headless;
    platform_state.headless_width = headless ? width : 0;
    platform_state.headless_height = headless ? height : 0;
#if defined(WORMEDIT_HAS_MACOS_MENU)
    if (!headless) (void)wormedit::sys::initialize_macos_menu();
#endif
    initialize_notification_context();
    reset_frontend_events(true);
    worm_ui_nuklear_reset_sound_import();
    platform_state.last_window_width = headless ? width : 0;
    platform_state.last_window_height = headless ? height : 0;
    reset_project_dialogs();
    return true;
}

bool worm_ui_frontend_init(SDL_Window* window, SDL_Renderer* renderer) {
    return initialize_frontend(window, renderer, 0, 0, false);
}

bool worm_ui_frontend_init_headless(int width, int height) {
    return initialize_frontend(nullptr, nullptr, width, height, true);
}

void worm_ui_frontend_shutdown(void) {
    reset_command_menu();
    wormedit::ui::chrome::context_menu_cancel_keyboard();
    reset_context_invocation();
    shutdown_stem_resize_cursor();
#if defined(WORMEDIT_HAS_MACOS_MENU)
    wormedit::sys::shutdown_macos_menu();
#endif
    worm_ui_frontend_set_notification_sink(nullptr, nullptr);
    worm_ui_nuklear_reset_sound_import();
    reset_compose_note_menu();
    shutdown_notification_context();
    reset_project_dialogs();
    if (!platform_state.context) {
        platform_state.headless = false;
        platform_state.headless_width = 0;
        platform_state.headless_height = 0;
        reset_frontend_session();
        return;
    }
    if (platform_state.window && !platform_state.headless) {
        SDL_StopTextInput(platform_state.window);
    }
    worm_ui_nuklear_bga_set_renderer(nullptr);
    worm_ui_nuklear_spectrogram_set_renderer(nullptr);
    worm_ui_nuklear_shutdown_player_preview();
    wormedit::ui::lucide::shutdown();
    nk_sdl_shutdown(platform_state.context);
    wormedit::ui::theme::display_font = nullptr;
    wormedit::ui::theme::small_font = nullptr;
    wormedit::ui::theme::title_font = nullptr;
    platform_state.editor_font.reset();
    platform_state.window = NULL;
    platform_state.renderer = NULL;
    platform_state.context = NULL;
    platform_state.headless = false;
    platform_state.headless_width = 0;
    platform_state.headless_height = 0;
    reset_frontend_events(false);
    platform_state.last_window_width = 0;
    platform_state.last_window_height = 0;
    reset_frontend_session();
}

void worm_ui_frontend_set_caret_visible(bool visible) {
    if (platform_state.context) wormedit::ui::chrome::apply_caret_visibility(platform_state.context, visible);
}

bool worm_ui_frontend_text_caret_active(void) {
    return platform_state.context && wormedit::ui::chrome::has_active_text_edit(platform_state.context);
}

bool worm_ui_frontend_take_scroll_settle(void) {
    return wormedit::ui::nuklear::take_scroll_settle();
}

bool worm_ui_frontend_window_bounds_for_testing(const char* name, wormedit::ui::testing_rect_view_t* output) {
    if (!platform_state.headless || !platform_state.context || !name || !output) return false;
    const auto* window = nk_window_find(platform_state.context, name);
    if (!window) return false;
    *output = {window->bounds.x, window->bounds.y, window->bounds.w, window->bounds.h};
    return true;
}

void worm_ui_frontend_discard_frame() {
    nk_sdl_discard_frame(platform_state.context);
    if (auto* overlay = notification_overlay_context()) nk_sdl_discard_frame(overlay);
}

void worm_ui_frontend_render(int window_width, int window_height) {
    {
        using wormedit::ui::nuklear::resize_cursor_t;
        auto requested = wormedit::ui::nuklear::resize_cursor_request();
        if (worm_ui_nuklear_compose_state().stem_lanes.stem_lane_resize_cursor_requested)
            requested = resize_cursor_t::horizontal;
        if (requested == resize_cursor_t::none && platform_state.project_saving) requested = resize_cursor_t::progress;
        apply_resize_cursor(requested);
    }
    if (window_width <= 0 || window_height <= 0) {
        (void)frontend_window_size(&window_width, &window_height);
    } else {
        window_width = platform_state.interface_scale.logical_extent(window_width);
        window_height = platform_state.interface_scale.logical_extent(window_height);
    }
    if (platform_state.headless && platform_state.context) {
        worm_ui_frontend_discard_frame();
        return;
    }
    if (platform_state.context && platform_state.renderer && window_width > 0 && window_height > 0) {
        const RenderSubphaseScope submit_phase{WORM_UI_FRAME_RENDER_SUBMIT};
        // Input and geometry stay in logical points; rasterize directly into the
        // pixel backbuffer, including scaled scissors, after every resize.
        (void)wormedit::ui::nuklear::set_window_render_coordinates(
            platform_state.renderer, window_width, window_height);
        const auto background = wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::background);
        SDL_SetRenderDrawColor(platform_state.renderer, background.r, background.g, background.b, background.a);
        SDL_RenderClear(platform_state.renderer);
        platform_state.editor_font.refresh(platform_state.context,
            notification_overlay_context());
        wormedit::ui::nuklear::render_sdl_backend(platform_state.context, NK_ANTI_ALIASING_ON,
            notification_overlay_context());
        // The display's pixel density counts as well as the interface scale, or text is stretched.
        if (float density{}; SDL_GetRenderScale(platform_state.renderer, nullptr, &density))
            static_cast<void>(platform_state.editor_font.set_raster_scale(std::clamp(density, 1.0f, 4.0f)));
        platform_state.editor_font.adopt_drawn(platform_state.context);
    }
}

void worm_ui_frontend_set_snap_colored_grid(bool enabled) {
    wormedit::ui::theme::set_snap_colored_grid(enabled);
}

void worm_ui_frontend_set_snap_grid_opacity(uint32_t percent) {
    wormedit::ui::theme::set_snap_grid_opacity(percent);
}

void worm_ui_frontend_set_field_waveform_opacity(uint32_t percent) {
    wormedit::ui::theme::set_field_waveform_opacity(percent);
}

static void apply_interface_scale(wormedit::ui::nuklear::interface_scale_t scale) {
    if (scale.percent == platform_state.interface_scale.percent) return;
    const auto ratio = platform_state.interface_scale.factor() / scale.factor();
    auto& mouse = platform_state.context->input.mouse;
    mouse.pos.x *= ratio;
    mouse.pos.y *= ratio;
    mouse.prev.x *= ratio;
    mouse.prev.y *= ratio;
    for (auto& button : mouse.buttons) {
        button.clicked_pos.x *= ratio;
        button.clicked_pos.y *= ratio;
    }
    platform_state.interface_scale = scale;
}

// Window size in points, before the interface scale divides it.
static auto window_points() -> std::pair<int, int> {
    if (platform_state.headless) return {platform_state.headless_width, platform_state.headless_height};
    int width = 0, height = 0;
    if (!platform_state.window || !SDL_GetWindowSize(platform_state.window, &width, &height)) return {};
    return {width, height};
}

void frontend::fit_interface_scale() {
    const auto [width, height] = window_points();
    apply_interface_scale(platform_state.requested_interface_scale.fitted(width, height));
}

bool worm_ui_frontend_set_interface_scale(uint32_t percent) {
    const auto scale = wormedit::ui::nuklear::interface_scale_t::from(percent);
    if (!platform_state.context || !scale) return false;
    platform_state.requested_interface_scale = *scale;
    fit_interface_scale();
    return true;
}

uint32_t worm_ui_frontend_interface_scale_percent(void) {
    return platform_state.interface_scale.percent;
}

std::string worm_ui_frontend_apply_display_settings(std::string_view theme, uint32_t scale_percent,
                                                  bool timing_overlay) {
    if (!platform_state.context || !wormedit::ui::nuklear::interface_scale_t::from(scale_percent))
        return "Interface scale must be automatic or 100–200%.";
    auto message = wormedit::ui::theme::reload_interface_theme(theme);
    if (!message.empty()) return message;
    static_cast<void>(worm_ui_frontend_set_interface_scale(scale_percent));
    const auto* font = platform_state.context->style.font;
    wormedit::ui::chrome::apply_theme(platform_state.context);
    nk_style_set_font(platform_state.context, font);
    if (auto* overlay = notification_overlay_context()) {
        const auto* overlay_font = overlay->style.font;
        wormedit::ui::chrome::apply_theme(overlay);
        nk_style_set_font(overlay, overlay_font);
    }
    set_frame_timing_visible(timing_overlay);
    return {};
}

bool worm_ui_frontend_configure_field_scheme(const char* requested, const char* fallback,
    const wormedit::ui::compose_lane_view_t* lanes, size_t count) {
    auto& configured = platform_state.configured_lanes;
    configured.clear();
    if (lanes) {
        configured.reserve(count);
        for (const auto& lane : std::span(lanes, count))
            configured.push_back({lane.display_order, static_cast<std::uint8_t>(lane.stage),
                static_cast<std::uint8_t>(lane.key_color), static_cast<std::uint8_t>(lane.role), lane.lane_id.value});
    }
    return wormedit::ui::theme::select_field_scheme_for_layout(requested ? requested : "",
        fallback ? fallback : "", configured);
}

int worm_ui_frontend_field_scratch_side(uint8_t stage) {
    const auto side = wormedit::ui::theme::field_scratch_side(stage, platform_state.configured_lanes);
    return side ? static_cast<int>(*side) : -1;
}

bool worm_ui_frontend_select_field_scheme(const char* id) {
    return wormedit::ui::theme::select_field_scheme(id ? id : "");
}
