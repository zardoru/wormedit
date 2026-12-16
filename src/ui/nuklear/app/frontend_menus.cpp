#include "wormedit/config.h"
#include "ui/nuklear/app/frontend_menus.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"
#include "ui/nuklear/app/frontend_compose_bridge.h"
#include "ui/nuklear/app/frontend_events.h"
#include "ui/nuklear/app/frontend_frame_timing.h"
#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/nuklear/app/frontend_project_dialogs.h"
#include "ui/frontend/actions.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/workspace_types.h"
#include "ui/frontend/workspace.h"
#include "ui/workspace_menu.h"
#include "ui/nuklear/app/manual_location.h"
#include "ui/nuklear/app/menu_bar.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/dialog.h"
#include "ui/nuklear/chrome/text_fit.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/render/sdl_region_scope.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/render/vector_icons.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>

#if defined(WORMEDIT_HAS_MACOS_MENU)
#include "sys/app/macos_menu.h"
#endif

#ifdef __EMSCRIPTEN__
#include "common/browser_workspace.h"
#endif

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;
namespace chrome = wormedit::ui::chrome;
using wormedit::ui::workspace_menu_t;
using wormedit::ui::lucide::Glyph;

namespace {
enum class HelpDialog { none, about, shortcuts, browser_workspace };

struct frontend_menus_state_t {
    HelpDialog help_dialog{};
#ifdef __EMSCRIPTEN__
    bool browser_notice_remember{};
#endif
    chrome::Dialog about_dialog{};
    chrome::Dialog first_run_dialog{};
    chrome::retained_popup_t menu_popup{};
    workspace_menu_t workspace_menu{};
    MenuPointerCapture* menu_pointer_capture{};
};
frontend_menus_state_t menus_state;
} // namespace

auto frontend::has_help_dialog() -> bool { return menus_state.help_dialog != HelpDialog::none; }
bool frontend::menu_owns_input() { return menus_state.menu_popup.owns_input(); }
bool frontend::is_menu_open() { return menus_state.menu_popup.open; }

using MenuAction = wormedit::ui::workspace_menu_action_t;

static void refresh_workspace_menu_model(const wormedit::ui::workspace_view_t& view) {
    menus_state.workspace_menu = wormedit::ui::build_workspace_menu(view,
        project_modal_active(view) || view.is_options_open() || project_dialog_active(),
        nuklear_text_entry_active() || ime_composition_active(), frame_timing_visible());
    const auto& compose = worm_ui_nuklear_compose_state();
    for (auto& item : menus_state.workspace_menu) {
        if (item.action == MenuAction::sounds) item.checked = compose.dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds);
        if (item.action == MenuAction::layers) item.checked = compose.dock_layout.layout.is_visible(wormedit::dock_panel_t::layers);
    }
}

static void open_user_manual() {
#ifdef __EMSCRIPTEN__
    wormedit::platform::show_browser_manual();
#else
    const auto* base = SDL_GetBasePath();
    const auto manual = wormedit::ui::nuklear::manual_location_t::from(base ? base : "");
    if (manual && manual->open()) return;
    const auto* message = manual ? SDL_GetError() :
        "The user manual is not installed. Build or install Wormedit with WORMEDIT_INSTALL_MANUAL enabled.";
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Could not open user manual", message, SDL_GetKeyboardFocus());
#endif
}

static void apply_workspace_menu_action(MenuAction chosen,
                                         wormedit::ui::workspace_action_t& action) {
    const auto found = std::ranges::find(menus_state.workspace_menu, chosen, &wormedit::ui::workspace_menu_item_t::action);
    if (found == menus_state.workspace_menu.end() || !found->enabled) return;
    if (found->recent_path) {
        action.kind = WORM_UI_WORKSPACE_ACTION_OPEN_FILE;
        action.project_open.path = found->recent_path;
        return;
    }
    if (found->command_id) {
        action.menu_command_id = found->command_id;
        return;
    }
    switch (chosen) {
    case MenuAction::manual: open_user_manual(); break;
    case MenuAction::check_updates: action.options.updates.kind = wormedit::ui::updates_request_t::kind_t::check_now; break;
    case MenuAction::download_update: action.options.updates.kind = wormedit::ui::updates_request_t::kind_t::open_download; break;
#ifdef __EMSCRIPTEN__
    case MenuAction::download_native: wormedit::platform::show_browser_native_downloads(); break;
    case MenuAction::download_workspace: wormedit::platform::download_browser_workspace(); break;
    case MenuAction::relink_sounds: wormedit::platform::show_browser_asset_relinker(); break;
    case MenuAction::browser_workspace_info:
        menus_state.help_dialog = HelpDialog::browser_workspace;
        menus_state.browser_notice_remember = false;
        menus_state.about_dialog = {};
        break;
#endif
    case MenuAction::open: start_project_file_dialog(WORM_UI_WORKSPACE_ACTION_OPEN_FILE); break;
    case MenuAction::save_as: start_project_file_dialog(WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT); break;
    case MenuAction::close: action.kind = WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT; break;
    case MenuAction::quit: action.kind = WORM_UI_WORKSPACE_ACTION_QUIT; break;
    case MenuAction::reset_view: action.compose.kind = WORM_UI_COMPOSE_ACTION_RESET_VIEW; break;
    case MenuAction::frame_timing: set_frame_timing_visible(!frame_timing_visible()); break;
    case MenuAction::timing_settings: action.timing_settings.toggle = true; break;
    case MenuAction::export_chart_audio:
        // The dialog renders the Compose chart; from another tab it opens once Compose shows.
        worm_ui_nuklear_compose_state().chart_audio.request_open();
        action.kind = WORM_UI_WORKSPACE_ACTION_SWITCH_TAB;
        action.tab = wormedit::workspace_tab_t::compose;
        break;
    case MenuAction::preview: action.kind = WORM_UI_WORKSPACE_ACTION_TOGGLE_PLAYER_PREVIEW; break;
    case MenuAction::external_preferences: action.external_player.kind = wormedit::ui::external_player_action_kind_t::open; break;
    case MenuAction::about:
        menus_state.help_dialog = HelpDialog::about;
        menus_state.about_dialog = {};
        break;
    case MenuAction::shortcuts:
        menus_state.help_dialog = HelpDialog::shortcuts;
        menus_state.about_dialog = {};
        break;
    default: break; // Registry-backed entries returned above.
    }
}

static bool native_menu_active() {
#if defined(WORMEDIT_HAS_MACOS_MENU)
    return !headless() && wormedit::sys::macos_menu_active();
#else
    return false;
#endif
}

int worm_ui_frontend_title_bar_height(void) { return native_menu_active() ? 0 : 36; }

void frontend::service_native_menu(const wormedit::ui::workspace_view_t& view, wormedit::ui::workspace_action_t&
#if defined(WORMEDIT_HAS_MACOS_MENU)
                                action
#endif
) {
    refresh_workspace_menu_model(view);
#if defined(WORMEDIT_HAS_MACOS_MENU)
    if (!native_menu_active()) return;
    if (nuklear_text_entry_active() || ime_composition_active())
        for (auto& item : menus_state.workspace_menu) if (item.command_id) item.enabled = false;
    char title[512]{};
    std::snprintf(title, sizeof(title), "%s%s", view.project_title.data(), view.dirty ? " *" : "");
    if (std::strcmp(SDL_GetWindowTitle(ui_window()), title) != 0) SDL_SetWindowTitle(ui_window(), title);
    wormedit::sys::refresh_macos_menu(menus_state.workspace_menu);
    const auto chosen = wormedit::sys::take_macos_menu_action();
    const auto found = std::ranges::find(menus_state.workspace_menu, chosen, &wormedit::ui::workspace_menu_item_t::action);
    if (found == menus_state.workspace_menu.end() || !found->enabled || action.kind != WORM_UI_WORKSPACE_ACTION_NONE) return;
    if (found->command_id) action.menu_command_id = found->command_id;
    else apply_workspace_menu_action(chosen, action);

#endif
}

static void render_title_label(const wormedit::ui::workspace_view_t& view) {
    struct nk_rect bounds{};
    if (nk_widget(&bounds, ui_context()) == NK_WIDGET_INVALID) return;
    const auto* font = ui_context()->style.font;
    if (!font) return;
    char title[512]{};
    std::snprintf(title, sizeof(title), "%s%s", view.project_title.data(), view.dirty ? " *" : "");
    const auto length = static_cast<int>(std::strlen(title));
    const auto width = font->width(font->userdata, font->height, title, length);
    const auto window = nk_window_get_bounds(ui_context());
    const float centered = window.x + (window.w - width) * 0.5f;
    const float x = std::clamp(centered, bounds.x, std::max(bounds.x, bounds.x + bounds.w - width));
    auto* canvas = nk_window_get_canvas(ui_context());
    const auto previous_clip = canvas->clip;
    nk_push_scissor(canvas, bounds);
    nk_draw_text(canvas, nk_rect(x, bounds.y + (bounds.h - font->height) * 0.5f, width, font->height),
                 title, length, font, nk_rgba(0, 0, 0, 0),
                 wormedit::ui::chrome::color(wormedit::ui::theme::UiColor::text));
    nk_push_scissor(canvas, previous_clip);
}

// Menus render before the workspace and auxiliary windows. Closing a Nuklear
// popup unlocks its parent immediately, so retain its pointer ownership through
// every later widget in this frame, then restore input for the next input cycle.
MenuPointerCapture::MenuPointerCapture(nk_context* current) : context(current) {
    menus_state.menu_pointer_capture = this;
}
void MenuPointerCapture::capture() {
    if (!context || captured) return;
    original = context->input.mouse;
    captured = true;
    for (auto& button : context->input.mouse.buttons) button = {};
    context->input.mouse.delta = {};
    context->input.mouse.scroll_delta = {};
}
MenuPointerCapture::~MenuPointerCapture() {
    if (captured) {
        std::copy(std::begin(original.buttons), std::end(original.buttons),
                  std::begin(context->input.mouse.buttons));
        context->input.mouse.delta = original.delta;
        context->input.mouse.scroll_delta = original.scroll_delta;
    }
    menus_state.menu_pointer_capture = nullptr;
}

static void render_menu_titles(wormedit::ui::workspace_action_t& action) {
    for (const auto* title : wormedit::ui::workspace_menu_titles) {
        const auto chosen = wormedit::ui::render_workspace_menu(ui_context(), menus_state.workspace_menu,
            title, window_focused(), menus_state.menu_popup);
        if (chosen != MenuAction::none && action.kind == WORM_UI_WORKSPACE_ACTION_NONE)
            apply_workspace_menu_action(chosen, action);
    }
}

#ifdef __EMSCRIPTEN__
static constexpr float browser_native_download_width = 176.0f;
#endif

void frontend::render_title_bar(const wormedit::ui::workspace_view_t* view,
                             wormedit::ui::workspace_action_t* action) {
    const bool menu_was_open = menus_state.menu_popup.open;
    (void)wormedit::ui::chrome::popup_update_release_pending(ui_context(), menus_state.menu_popup.release_pending);
    menus_state.menu_popup.open = false;
    close_unavailable_inline_offset(*view);
    const bool custom_controls = ui_window() &&
        (SDL_GetWindowFlags(ui_window()) & SDL_WINDOW_BORDERLESS) != 0;
    if (native_menu_active()) return;
    nk_menubar_begin(ui_context());
    nk_layout_row_template_begin(ui_context(), 32);
    nk_layout_row_template_push_static(ui_context(), wormedit::ui::workspace_menu_icon_width);
    for (const auto width : wormedit::ui::workspace_menu_title_widths)
        nk_layout_row_template_push_static(ui_context(), width);
    nk_layout_row_template_push_dynamic(ui_context());
#ifdef __EMSCRIPTEN__
    nk_layout_row_template_push_static(ui_context(), browser_native_download_width);
#endif
    if (custom_controls) wormedit::ui::chrome::IconButton::layout_columns(ui_context(), 3);
    nk_layout_row_template_end(ui_context());
    struct nk_rect app_icon{};
    if (nk_widget(&app_icon, ui_context()) != NK_WIDGET_INVALID)
        wormedit::ui::lucide::draw(ui_context(), app_icon, Glyph::audio_lines,
            wormedit::ui::chrome::color(wormedit::ui::chrome::UiColor::text_muted));
    render_menu_titles(*action);
    render_title_label(*view);
#ifdef __EMSCRIPTEN__
    // Where a native window keeps its controls, the browser build offers the native app.
    if (wormedit::ui::chrome::Button{"Download native version", wormedit::ui::chrome::ButtonKind::primary,
                                     "Get the desktop editor: faster, with real files and folders"}
            .render(ui_context()))
        wormedit::platform::show_browser_native_downloads();
#endif
    if (custom_controls) {
        if (wormedit::ui::chrome::IconButton{Glyph::minus, "Minimize window"}.render(ui_context()))
            SDL_MinimizeWindow(ui_window());
        const bool maximized = (SDL_GetWindowFlags(ui_window()) & SDL_WINDOW_MAXIMIZED) != 0;
        if (wormedit::ui::chrome::IconButton{maximized ? Glyph::minimize_2 : Glyph::maximize,
                                             maximized ? "Restore window" : "Maximize window"}
                .render(ui_context())) {
            if (maximized) SDL_RestoreWindow(ui_window());
            else SDL_MaximizeWindow(ui_window());
        }
        if (wormedit::ui::chrome::IconButton{Glyph::x, "Close window"}.render(ui_context()))
            action->kind = WORM_UI_WORKSPACE_ACTION_QUIT;
    }
    nk_menubar_end(ui_context());
    if (menu_was_open && !menus_state.menu_popup.open) menus_state.menu_popup.release_pending = true;
    if (menus_state.menu_pointer_capture && menus_state.menu_popup.owns_input())
        menus_state.menu_pointer_capture->capture();
}

static void render_about_body(const wormedit::ui::workspace_view_t& view) {
    namespace chrome = wormedit::ui::chrome;
    const auto text = chrome::color(chrome::UiColor::text);
    const auto muted = chrome::color(chrome::UiColor::text_muted);
    chrome::dialog_text(menus_state.about_dialog, ui_context(), "WormEdit " WORMEDIT_VERSION, text);
    char build[160]{};
    std::snprintf(build, sizeof(build), "Build %s", view.git_hash.empty() ? "unknown" : view.git_hash.data());
    chrome::dialog_text(menus_state.about_dialog, ui_context(), build, muted);
    chrome::dialog_text(menus_state.about_dialog, ui_context(), "Created and directed by zardoru.", text);
    chrome::dialog_text(menus_state.about_dialog, ui_context(),
        "Developed with heavy AI assistance from Claude and Codex. Most code, tests and documentation "
        "are written by AI agents, guided and reviewed by the author.", muted);
    chrome::dialog_text(menus_state.about_dialog, ui_context(),
        "Public domain (The Unlicense). Dependencies retain their own licenses.", muted);
    nk_layout_row_dynamic(ui_context(), chrome::dialog_button_height, 1);
    if (wormedit::ui::chrome::button_label(ui_context(), "github.com/zardoru/wormedit"))
        (void)SDL_OpenURL("https://github.com/zardoru/wormedit");
    nk_layout_row_dynamic(ui_context(), chrome::dialog_button_height, 1);
    if (wormedit::ui::chrome::button_label(ui_context(), "Open user manual")) open_user_manual();
}

static void render_shortcut_sheet(const wormedit::ui::workspace_view_t& view) {
    namespace chrome = wormedit::ui::chrome;
    constexpr std::array rows{
        std::pair{"edit.tool_select", "Select tool"},
        std::pair{"edit.tool_draw", "Draw tool"},
        std::pair{"edit.tool_layer", "Layer brush"},
        std::pair{"view.open_layers", "Show Layers"},
        std::pair{"semantic_layer.create", "Create layer"},
        std::pair{"view.toggle_sounds", "Toggle Sounds"},
        std::pair{"navigation.go_to_sound", "Go to sound"},
        std::pair{"timing.toggle_lock", "Timing lock"},
        std::pair{"measures.split_at_cursor", "Split measure at cursor"},
        std::pair{"transport.loop_selection", "Loop selected range"}};
    const auto end = view.menu_commands.end();
    for (const auto& [id, label] : rows) {
        const auto command = std::find_if(view.menu_commands.begin(), end, [id](const auto& row) {
            return row.id == id;
        });
        const char* shortcut = command == end ? "Unavailable" :
            (!command->shortcut.empty() ? command->shortcut.data() : "Unbound");
        const float columns[]{0.58f, 0.42f};
        nk_layout_row(ui_context(), NK_DYNAMIC, wormedit::ui::metrics::menu_item_height, 2, columns);
        nk_label(ui_context(), label, NK_TEXT_LEFT);
        nk_label_colored(ui_context(), shortcut, NK_TEXT_RIGHT, chrome::color(chrome::UiColor::text_muted));
    }
    chrome::dialog_text(menus_state.about_dialog, ui_context(), "Current bindings; change them in Shortcuts.",
        chrome::color(chrome::UiColor::text_muted));
    chrome::dialog_text(menus_state.about_dialog, ui_context(),
        "Tab: next measure. Tab + Up/Down: measure navigation. Page Up/Down: one measure, "
        "at least 2 beats; Tab doubles it. Shift extends the range.", chrome::color(chrome::UiColor::text));
    chrome::dialog_text(menus_state.about_dialog, ui_context(),
        "Lane keys: move selected notes/BGM. Shift moves one and deselects. "
        "Draw: press/release for a tap; move the cursor while held for a hold.", chrome::color(chrome::UiColor::text));
}

#ifdef __EMSCRIPTEN__
static void render_browser_workspace_notice() {
    namespace chrome = wormedit::ui::chrome;
    const auto* title = "Browser workspace";
    if (chrome::dialog_begin(menus_state.about_dialog, ui_context(), title, title, {.width = 520.0f})) {
        const auto text = chrome::color(chrome::UiColor::text);
        const auto muted = chrome::color(chrome::UiColor::text_muted);
        chrome::dialog_text(menus_state.about_dialog, ui_context(),
            "Your files live in this browser tab only. Reloading or closing the tab discards the session.", text);
        chrome::dialog_text(menus_state.about_dialog, ui_context(),
            "File > Save project downloads your edits as a ZIP. File > Download workspace files "
            "downloads everything the editor has staged, including exports.", muted);
        chrome::dialog_text(menus_state.about_dialog, ui_context(),
            "File > Relink missing sounds finds audio files for a project that opened without them.", muted);
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_default, 1);
        if (chrome::Checkbox{"Do not show this again", menus_state.browser_notice_remember ? chrome::CheckState::on
                                                                                  : chrome::CheckState::off}
                .render(ui_context()))
            menus_state.browser_notice_remember = !menus_state.browser_notice_remember;
        chrome::dialog_footer_begin(menus_state.about_dialog, ui_context(), 2, false, 168.0f);
        chrome::dialog_button(menus_state.about_dialog, ui_context(), "Download workspace", chrome::DialogButtonRole::secondary);
        chrome::dialog_button(menus_state.about_dialog, ui_context(), "Got it", chrome::DialogButtonRole::primary);
    }
    const auto result = chrome::dialog_end(menus_state.about_dialog, ui_context());
    if (result == chrome::DialogResult::secondary) wormedit::platform::download_browser_workspace();
    if (result == chrome::DialogResult::primary || result == chrome::DialogResult::cancel) {
        if (menus_state.browser_notice_remember) wormedit::platform::dismiss_browser_workspace_notice();
        menus_state.help_dialog = HelpDialog::none;
    }
}
#endif

void frontend::render_about(const wormedit::ui::workspace_view_t& view) {
    if (menus_state.help_dialog == HelpDialog::none) return;
    namespace chrome = wormedit::ui::chrome;
#ifdef __EMSCRIPTEN__
    if (menus_state.help_dialog == HelpDialog::browser_workspace) {
        render_browser_workspace_notice();
        return;
    }
#endif
    const bool shortcuts = menus_state.help_dialog == HelpDialog::shortcuts;
    const auto* title = shortcuts ? "Shortcut cheat sheet" : "About WormEdit";
    if (chrome::dialog_begin(menus_state.about_dialog, ui_context(), title, title, {.width = 560.0f})) {
        if (shortcuts) render_shortcut_sheet(view);
        else render_about_body(view);
        chrome::dialog_footer_begin(menus_state.about_dialog, ui_context(), 1);
        chrome::dialog_button(menus_state.about_dialog, ui_context(), "Close", chrome::DialogButtonRole::primary);
    }
    const auto result = chrome::dialog_end(menus_state.about_dialog, ui_context());
    if (result == chrome::DialogResult::primary || result == chrome::DialogResult::cancel)
        menus_state.help_dialog = HelpDialog::none;
}

// First-run questions: one modal per step, asked in the order of wormedit::first_run_steps. A new
// step adds a case to first_run_body() and its id to that table; the answer travels as
// updates.first_run_answer with the step id and a choice string.
void frontend::render_first_run(const wormedit::ui::workspace_view_t& view, wormedit::ui::workspace_action_t& action) {
    namespace chrome = wormedit::ui::chrome;
    const auto step = view.updates.first_run_step;
    if (step.empty()) { menus_state.first_run_dialog = {}; return; }
    const auto answer = [&](const char* choice) {
        action.options.updates = {.kind = wormedit::ui::updates_request_t::kind_t::first_run_answer,
                          .step = std::string{step}, .choice = choice};
    };
    if (step == "updates") {
        constexpr const char* title = "Check for updates?";
        if (chrome::dialog_begin(menus_state.first_run_dialog, ui_context(), "first_run_updates", title,
                                 {.width = 480.0f, .escape_cancels = false})) {
            chrome::dialog_text(menus_state.first_run_dialog, ui_context(),
                "WormEdit can check once a day whether a newer release is available. It downloads one small "
                "public file and sends nothing about you, your projects or your computer.",
                chrome::color(chrome::UiColor::text));
            chrome::dialog_text(menus_state.first_run_dialog, ui_context(),
                "Change this any time in Options > General. Help > Check for updates asks on demand.",
                chrome::color(chrome::UiColor::text_muted));
            chrome::dialog_footer_begin(menus_state.first_run_dialog, ui_context(), 2, false,
                chrome::dialog_button_width_for(ui_context(), {"Check for updates", "Not now"}));
            if (chrome::dialog_button(menus_state.first_run_dialog, ui_context(), "Check for updates", chrome::DialogButtonRole::primary))
                answer("yes");
            if (chrome::dialog_button(menus_state.first_run_dialog, ui_context(), "Not now", chrome::DialogButtonRole::secondary))
                answer("no");
        }
        (void)chrome::dialog_end(menus_state.first_run_dialog, ui_context());
        return;
    }
    // A step this build has no presentation for must not block the editor.
    answer("");
}

bool worm_ui_frontend_is_title_bar_drag_position(float x, float y, int window_width) {
    x = interface_scale().logical(x);
    y = interface_scale().logical(y);
    const auto width = interface_scale().logical(static_cast<float>(window_width));
    return !native_menu_active() && y >= 6 && y < 34 &&
        x >= wormedit::ui::workspace_menu_drag_begin && x < width - 130;
}

void frontend::reset_frontend_menus(bool headless) {
    menus_state.menu_popup = {};
    menus_state.help_dialog = HelpDialog::none;
    menus_state.about_dialog = {};
#ifdef __EMSCRIPTEN__
    // The browser editor has no header explaining that its workspace is temporary.
    if (!headless && !wormedit::platform::browser_workspace_notice_dismissed())
        menus_state.help_dialog = HelpDialog::browser_workspace;
#else
    (void)headless;
#endif
}
