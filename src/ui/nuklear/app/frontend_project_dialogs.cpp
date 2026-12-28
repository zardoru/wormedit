#include "ui/nuklear/app/frontend_project_dialogs.h"
#include "ui/frontend/options_notification_actions.h"
#include "ui/nuklear/app/frontend_events.h"
#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/app/frontend_notifications.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "common/file_dialog.h"
#include "ui/frontend/actions.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/workspace_types.h"
#include "ui/frontend/workspace.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/content_layout.h"
#include "ui/nuklear/chrome/dialog.h"
#include "ui/nuklear/chrome/scroll_group.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/metadata/metadata_timing_links_section.h"
#include "ui/nuklear/project/setup_panel.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>
#include <wormedit/core/catalogs.h>
#include <wormedit/formats/native_project_filename.h>

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;
namespace chrome = wormedit::ui::chrome;

namespace {
struct pending_file_action_t {
    WormUiWorkspaceActionKind kind{WORM_UI_WORKSPACE_ACTION_NONE};
    uint64_t project{};
    bool save_as{};
    auto operator==(const pending_file_action_t&) const -> bool = default;
};
struct ProjectDialogState {
    std::mutex mutex;
    std::uint64_t generation{};
    WormUiWorkspaceActionKind kind{WORM_UI_WORKSPACE_ACTION_NONE};
    bool active{};
    bool ready{};
    std::string path;
    std::string error;
    wormedit::notification_severity_t severity{wormedit::notification_severity_t::error};
    WormUiNotificationProducerSource source{WORM_UI_NOTIFICATION_PRODUCER_SYSTEM};
};
struct NewProjectWizardState {
    bool open{};
    bool audio{};
    const char* layout_id{"osu-mania-7k"};
    std::vector<std::string_view> recent_layout_ids;
    std::string audio_path;
    std::string last_pending_audio_path;
};

struct frontend_project_dialogs_state_t {
    ProjectDialogState project_dialog{};
    std::string project_dialog_error{};
    NewProjectWizardState new_project_wizard{};
    std::string bms_encoding_path_seen{};
    int bms_encoding_choice{};
    int bms_lane_profile_choice{};
    chrome::Dialog close_dialog{};
    chrome::Dialog project_modal_dialog{};
    pending_file_action_t pending_file_action{};
};
frontend_project_dialogs_state_t project_dialogs_state;
} // namespace

auto frontend::is_new_project_wizard_open() -> bool { return project_dialogs_state.new_project_wizard.open; }
bool frontend::has_bms_encoding_dialog() { return !project_dialogs_state.bms_encoding_path_seen.empty(); }

static void request_manual_new_project() {
    project_dialogs_state.new_project_wizard.open = true;
    project_dialogs_state.new_project_wizard.audio = false;
    project_dialogs_state.new_project_wizard.layout_id = "osu-mania-7k";
    project_dialogs_state.new_project_wizard.audio_path.clear();
}

void frontend::sync_pending_audio_project(const wormedit::ui::workspace_view_t& view) {
    const std::string pending{view.pending_new_project_audio_path};
    if (pending.empty()) {
        project_dialogs_state.new_project_wizard.last_pending_audio_path.clear();
        if (project_dialogs_state.new_project_wizard.audio)
            project_dialogs_state.new_project_wizard.open = false;
        return;
    }
    if (pending == project_dialogs_state.new_project_wizard.last_pending_audio_path)
        return;
    project_dialogs_state.new_project_wizard.last_pending_audio_path = pending;
    project_dialogs_state.new_project_wizard.audio_path = pending;
    project_dialogs_state.new_project_wizard.audio = true;
    project_dialogs_state.new_project_wizard.layout_id = "osu-mania-4k";
    project_dialogs_state.new_project_wizard.open = true;
}

static void reset_project_dialog() {
    std::lock_guard lock{project_dialogs_state.project_dialog.mutex};
    ++project_dialogs_state.project_dialog.generation;
    project_dialogs_state.project_dialog.kind = WORM_UI_WORKSPACE_ACTION_NONE;
    project_dialogs_state.project_dialog.active = false;
    project_dialogs_state.project_dialog.ready = false;
    project_dialogs_state.project_dialog.path.clear();
    project_dialogs_state.project_dialog.error.clear();
    project_dialogs_state.project_dialog_error.clear();
}

bool frontend::project_dialog_active() {
    std::lock_guard lock{project_dialogs_state.project_dialog.mutex};
    return project_dialogs_state.project_dialog.active || worm_ui_nuklear_setup_popup_owns_input() || metadata_timing_links_own_input();
}

bool worm_ui_frontend_request_new_project(void) {
    if (project_dialog_active() || project_dialogs_state.new_project_wizard.open || notification_modal() ||
        !project_dialogs_state.bms_encoding_path_seen.empty())
        return false;
    request_manual_new_project();
    return true;
}

bool worm_ui_frontend_request_file_action(WormUiWorkspaceActionKind kind, uint64_t project_id,
                                           bool save_as) {
    if ((!ui_window() && !headless()) || project_dialog_active() || project_dialogs_state.new_project_wizard.open ||
        notification_modal() || nuklear_text_entry_active() || compose_popup_owns_input(false))
        return false;
    project_dialogs_state.pending_file_action = {.kind = kind, .project = project_id, .save_as = save_as};
    return true;
}

bool worm_ui_frontend_request_save_project(uint64_t project_id) {
    return worm_ui_frontend_request_file_action(WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT, project_id);
}

static void SDLCALL project_file_dialog_callback(void* userdata,
                                                 const char* const* files, int) {
    std::unique_ptr<std::uint64_t> generation{static_cast<std::uint64_t*>(userdata)};
    if (!generation) return;
    std::string path;
    std::string error;
    auto severity = wormedit::notification_severity_t::error;
    auto source = WORM_UI_NOTIFICATION_PRODUCER_SYSTEM;
    if (!files) {
        const auto* sdl_error = SDL_GetError();
        error = sdl_error && sdl_error[0] ? sdl_error : "File picker failed.";
    } else if (files[0]) {
        std::size_t length{};
        while (length <= wormedit::maximum_project_path_bytes && files[0][length]) ++length;
        if (length > wormedit::maximum_project_path_bytes) {
            error = "Selected project path is too long.";
            severity = wormedit::notification_severity_t::warning;
            source = WORM_UI_NOTIFICATION_PRODUCER_INPUT;
        } else
            path.assign(files[0], length);
    }
    std::lock_guard lock{project_dialogs_state.project_dialog.mutex};
    if (!project_dialogs_state.project_dialog.active || project_dialogs_state.project_dialog.generation != *generation) return;
    project_dialogs_state.project_dialog.path = std::move(path);
    project_dialogs_state.project_dialog.error = std::move(error);
    project_dialogs_state.project_dialog.severity = severity;
    project_dialogs_state.project_dialog.source = source;
    project_dialogs_state.project_dialog.ready = true;
}

static uint64_t begin_project_file_dialog(WormUiWorkspaceActionKind kind) {
    std::lock_guard lock{project_dialogs_state.project_dialog.mutex};
    if (project_dialogs_state.project_dialog.active) return 0;
    const auto generation = ++project_dialogs_state.project_dialog.generation;
    project_dialogs_state.project_dialog.active = true;
    project_dialogs_state.project_dialog.ready = false;
    project_dialogs_state.project_dialog.kind = kind;
    return generation;
}

void frontend::start_project_file_dialog(WormUiWorkspaceActionKind kind, std::string_view project_title) {
    const auto generation = begin_project_file_dialog(kind);
    if (!generation) return;
    auto token = std::unique_ptr<std::uint64_t>{new (std::nothrow) std::uint64_t{generation}};
    if (!token) {
        reset_project_dialog();
        project_dialogs_state.project_dialog_error = "File picker could not allocate callback state.";
        worm_ui_frontend_notify(wormedit::notification_severity_t::error, WORM_UI_NOTIFICATION_PRODUCER_SYSTEM,
                               project_dialogs_state.project_dialog_error.c_str());
        return;
    }
    project_dialogs_state.project_dialog_error.clear();
    static constexpr SDL_DialogFileFilter open_filters[] = {
        {"Chart or project", "wormedit;bms;bme;bml;pms;bmson;sm;ssc;osu"},
    };
    static constexpr SDL_DialogFileFilter save_filters[] = {
        {"wormedit project", "wormedit"},
    };
    if (kind == WORM_UI_WORKSPACE_ACTION_OPEN_FILE || kind == WORM_UI_WORKSPACE_ACTION_IMPORT_CHART_FILE)
        wormedit::platform::show_open_file_dialog(project_file_dialog_callback, token.release(), ui_window(),
                               open_filters, SDL_arraysize(open_filters), nullptr, false);
    else
        wormedit::platform::show_save_file_dialog(project_file_dialog_callback, token.release(), ui_window(),
                               save_filters, SDL_arraysize(save_filters),
                               wormedit::suggested_native_project_filename(project_title).c_str());
}

void frontend::consume_project_file_dialog(wormedit::ui::workspace_action_t& action) {
    std::unique_lock lock{project_dialogs_state.project_dialog.mutex};
    if (!project_dialogs_state.project_dialog.active || !project_dialogs_state.project_dialog.ready) return;
    project_dialogs_state.project_dialog.active = false;
    project_dialogs_state.project_dialog.ready = false;
    project_dialogs_state.project_dialog_error = std::move(project_dialogs_state.project_dialog.error);
    if (project_dialogs_state.project_dialog_error.empty() && !project_dialogs_state.project_dialog.path.empty() &&
        action.kind == WORM_UI_WORKSPACE_ACTION_NONE) {
        action.kind = project_dialogs_state.project_dialog.kind;
        action.project_open.path = project_dialogs_state.project_dialog.path;

    }
    project_dialogs_state.project_dialog.path.clear();
    project_dialogs_state.project_dialog.kind = WORM_UI_WORKSPACE_ACTION_NONE;
    const auto severity = project_dialogs_state.project_dialog.severity;
    const auto source = project_dialogs_state.project_dialog.source;
    lock.unlock();
    worm_ui_frontend_notify(severity, source, project_dialogs_state.project_dialog_error.c_str());
}

uint64_t worm_ui_frontend_begin_project_dialog_for_testing(WormUiWorkspaceActionKind kind) {
    return begin_project_file_dialog(kind);
}

void worm_ui_frontend_project_dialog_callback_for_testing(uint64_t generation, const char* const* files) {
    project_file_dialog_callback(new std::uint64_t{generation}, files, 0);
}

wormedit::ui::workspace_action_t worm_ui_frontend_consume_project_dialog_for_testing(void) {
    wormedit::ui::workspace_action_t action{};
    consume_project_file_dialog(action);
    return action;
}

// Maps a dialog result to the close decision; Save also starts the save, through the file
// dialog when the project has no native path yet.
static void apply_close_result(const wormedit::ui::close_confirmation_view_t& view, wormedit::ui::workspace_action_t& action,
                               wormedit::ui::chrome::DialogResult result) {
    using wormedit::ui::chrome::DialogResult;
    WormUiCloseDecision decision = WORM_UI_CLOSE_NONE;
    if (result == DialogResult::cancel || result == DialogResult::secondary) decision = WORM_UI_CLOSE_CANCEL;
    else if (result == DialogResult::destructive) decision = WORM_UI_CLOSE_DISCARD;
    else if (result == DialogResult::primary) {
        decision = WORM_UI_CLOSE_SAVE;
        if (view.has_native_path)
            action.kind = WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT;
        else start_project_file_dialog(WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT, view.project_title);
    }
    if (decision == WORM_UI_CLOSE_NONE) return;
    action.close.decision = decision;
    action.close.project_id = view.project_id;
    action.close.revision = view.revision;
}

void frontend::render_close_confirmation(const wormedit::ui::close_confirmation_view_t& view,
    const wormedit::ui::file_job_view_t& saving, wormedit::ui::workspace_action_t& action, int width, int height) {
    if (!view.visible) return;
    namespace chrome = wormedit::ui::chrome;
    auto& dialog = project_dialogs_state.close_dialog;
    if (chrome::dialog_begin(dialog, ui_context(), "Unsaved changes", "Unsaved changes",
                             {.modal = true, .width = 560.0f,
                              .area = nk_vec2(static_cast<float>(width), static_cast<float>(height))})) {
        chrome::dialog_text(dialog, ui_context(), view.application
            ? "Save your changes before quitting WormEdit?"
            : "Save your changes before closing this project?", chrome::color(chrome::UiColor::text));
        // While the save runs, say so and keep the choices that would race it unavailable.
        if (saving.active)
            chrome::dialog_text(dialog, ui_context(), saving.label.data(), chrome::color(chrome::UiColor::text_muted));
        else if (!view.status_text.empty())
            chrome::dialog_text(dialog, ui_context(), view.status_text.data(), chrome::color(chrome::UiColor::conflict));
        chrome::dialog_footer_begin(dialog, ui_context(), 3, true,
            chrome::dialog_button_width_for(ui_context(), {"Discard changes", "Cancel", "Saving…"}));
        chrome::dialog_button(dialog, ui_context(), "Discard changes", chrome::DialogButtonRole::destructive,
                              !saving.active);
        chrome::dialog_button(dialog, ui_context(), "Cancel", chrome::DialogButtonRole::secondary);
        chrome::dialog_button(dialog, ui_context(), saving.active ? "Saving…" : "Save",
                              chrome::DialogButtonRole::primary, !saving.active);
    }
    apply_close_result(view, action, chrome::dialog_end(dialog, ui_context()));
}

static void render_recent_project_list(const wormedit::ui::workspace_view_t& view,
                                       wormedit::ui::workspace_action_t& action, float height) {
    const auto count = view.recent_files.size();
    if (!count) return;
    nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_primary, 1);
    nk_label(ui_context(), "Recent projects and charts", NK_TEXT_LEFT);
    const auto list_height = wormedit::ui::layout::remaining_content_height(ui_context(),
        {.minimum = 48.0f, .reserved = 12.0f, .maximum = height});
    nk_layout_row_dynamic(ui_context(), list_height, 1);
    constexpr float row_height = 34.0f;
    // Rows are known up front, so the scrollbar is settled on the first frame.
    const auto rows_height = static_cast<float>(count) * row_height +
                             static_cast<float>(count - 1) * ui_context()->style.window.spacing.y;
    if (!wormedit::ui::chrome::scroll_group_begin(ui_context(), "recent-projects-list", NK_WINDOW_BORDER,
                                                  rows_height))
        return;
    const bool blocked = project_dialog_active() || project_modal_active(view);
    for (std::size_t index = 0; index < count; ++index) {
        const auto& entry = view.recent_files[index];
        nk_layout_row_dynamic(ui_context(), row_height, 1);
        const auto bounds = nk_widget_bounds(ui_context());
        if (blocked) nk_widget_disable_begin(ui_context());
        const bool chosen = wormedit::ui::chrome::button_label(ui_context(), entry.label.data());
        if (blocked) nk_widget_disable_end(ui_context());
        if (chosen && !blocked && action.kind == WORM_UI_WORKSPACE_ACTION_NONE) {
            action.kind = WORM_UI_WORKSPACE_ACTION_OPEN_FILE;
            action.project_open.path = entry.path;
        }
        if (wormedit::ui::nuklear::tooltip::hovered(ui_context(), bounds))
            wormedit::ui::nuklear::tooltip::text(ui_context(), entry.path.data());
    }
    wormedit::ui::chrome::scroll_group_end(ui_context());
}

static void render_startup_buttons(wormedit::ui::workspace_action_t& action) {
    nk_layout_row_dynamic(ui_context(), 42, 1);
    const bool dialog_busy = project_dialog_active();
    if (dialog_busy) nk_widget_disable_begin(ui_context());
    if (wormedit::ui::chrome::button_label(ui_context(), "New project") &&
        !dialog_busy && action.kind == WORM_UI_WORKSPACE_ACTION_NONE)
        request_manual_new_project();
    if (wormedit::ui::chrome::button_label(ui_context(), dialog_busy ? "Choosing file…" : "Open chart or project…") &&
        !dialog_busy && action.kind == WORM_UI_WORKSPACE_ACTION_NONE)
        start_project_file_dialog(WORM_UI_WORKSPACE_ACTION_OPEN_FILE);
    if (dialog_busy) nk_widget_disable_end(ui_context());
}

void frontend::render_empty_project_content(const wormedit::ui::workspace_view_t& view,
                                         wormedit::ui::workspace_action_t& action, float height) {
    nk_layout_row_dynamic(ui_context(), height, 1);
    if (!nk_group_begin(ui_context(), "empty-project-content", NK_WINDOW_NO_SCROLLBAR)) return;
    const auto area = nk_window_get_content_region(ui_context());
    const float width = std::min(560.0f, std::max(1.0f, area.w - 32.0f));
    const float margin = std::max(0.0f, (area.w - width) * 0.5f);
    nk_layout_row_begin(ui_context(), NK_STATIC, std::max(1.0f, height - 24.0f), 3);
    nk_layout_row_push(ui_context(), margin);
    nk_spacing(ui_context(), 1);
    nk_layout_row_push(ui_context(), width);
    if (nk_group_begin(ui_context(), "startup-column", 0)) {
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::row_text, 1);
        nk_spacing(ui_context(), 1);
        nk_layout_row_dynamic(ui_context(), 48, 1);
        nk_label(ui_context(), "No project loaded", NK_TEXT_CENTERED);
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_default, 1);
        nk_label(ui_context(), "Create a project or open an existing chart to begin.", NK_TEXT_CENTERED);
        render_startup_buttons(action);
        nk_layout_row_dynamic(ui_context(), 36, 1);
        nk_label_wrap(ui_context(), "Drop a song audio file here to start a project with music.");
        if (!project_dialogs_state.project_dialog_error.empty()) {
            nk_layout_row_dynamic(ui_context(), 38, 1);
            nk_label_wrap(ui_context(), project_dialogs_state.project_dialog_error.c_str());
        }
        render_notification_landing_status(view, action.notifications);
        render_recent_project_list(view, action, std::min(360.0f, height - 280.0f));
        nk_group_end(ui_context());
    }
    nk_layout_row_push(ui_context(), margin);
    nk_spacing(ui_context(), 1);
    nk_layout_row_end(ui_context());
    nk_group_end(ui_context());
}

static void cancel_new_project_wizard(wormedit::ui::workspace_action_t& action) {
    if (project_dialogs_state.new_project_wizard.audio && action.kind == WORM_UI_WORKSPACE_ACTION_NONE)
        action.kind = WORM_UI_WORKSPACE_ACTION_CANCEL_AUDIO_PROJECT;
    project_dialogs_state.new_project_wizard.open = false;
}

static void confirm_new_project_wizard(wormedit::ui::workspace_action_t& action) {
    if (action.kind != WORM_UI_WORKSPACE_ACTION_NONE) return;
    const auto& audio_path = project_dialogs_state.new_project_wizard.audio_path;
    if (project_dialogs_state.new_project_wizard.audio && audio_path.size() > wormedit::maximum_project_path_bytes) return;
    action.kind = WORM_UI_WORKSPACE_ACTION_NEW_PROJECT;
    action.project_open.layout_id = project_dialogs_state.new_project_wizard.layout_id;
    if (project_dialogs_state.new_project_wizard.audio)
        action.project_open.path = audio_path.c_str();
    project_dialogs_state.new_project_wizard.open = false;
}

static auto new_project_button(const char* label, bool selected) -> bool {
    const auto style = wormedit::ui::chrome::button_style(ui_context(), selected);
    return nk_button_label_styled(ui_context(), &style, label) != 0;
}

static auto new_project_games(const new_project_layout_catalog_view_t& catalog)
    -> std::vector<std::string_view> {
    std::vector<std::string_view> result;
    for (const auto& entry : catalog.entries)
        if (std::ranges::find(result, entry.game) == result.end())
            result.push_back(entry.game);
    return result;
}

static auto new_project_shapes(const new_project_layout_catalog_view_t& catalog,
                               std::string_view game) -> std::vector<std::string_view> {
    std::vector<std::string_view> result;
    for (const auto& entry : catalog.entries) {
        if (entry.game != game || std::ranges::find(result, entry.lane_shape) != result.end())
            continue;
        result.push_back(entry.lane_shape);
    }
    return result;
}

static auto select_first_new_project_layout(const new_project_layout_catalog_view_t& catalog,
                                            std::string_view game, std::string_view shape = {})
    -> bool {
    for (auto remembered = project_dialogs_state.new_project_wizard.recent_layout_ids.rbegin();
         remembered != project_dialogs_state.new_project_wizard.recent_layout_ids.rend(); ++remembered) {
        const auto* entry = catalog.find(*remembered);
        if (!entry || entry->game != game || (!shape.empty() && entry->lane_shape != shape))
            continue;
        project_dialogs_state.new_project_wizard.layout_id = entry->id.data();
        return true;
    }
    for (const auto& entry : catalog.entries) {
        if (entry.game != game || (!shape.empty() && entry.lane_shape != shape))
            continue;
        project_dialogs_state.new_project_wizard.layout_id = entry.id.data();
        return true;
    }
    return false;
}

static void select_new_project_layout(const new_project_layout_entry_view_t& entry) {
    project_dialogs_state.new_project_wizard.layout_id = entry.id.data();
    auto& remembered = project_dialogs_state.new_project_wizard.recent_layout_ids;
    std::erase(remembered, entry.id);
    remembered.push_back(entry.id);
}

static auto bounded_new_project_index(std::size_t current, std::size_t count, int delta)
    -> std::size_t {
    if (delta < 0)
        return current == 0 ? 0 : current - 1;
    return current + 1 < count ? current + 1 : current;
}

static void navigate_new_project_layout(const new_project_layout_catalog_view_t& catalog) {
    const auto* selected = catalog.find(project_dialogs_state.new_project_wizard.layout_id);
    if (!selected)
        return;
    const int game_delta = nk_input_is_key_pressed(&ui_context()->input, NK_KEY_UP)     ? -1
                           : nk_input_is_key_pressed(&ui_context()->input, NK_KEY_DOWN) ? 1
                                                                                     : 0;
    if (game_delta != 0) {
        const auto games = new_project_games(catalog);
        const auto current = std::ranges::find(games, selected->game) - games.begin();
        (void)select_first_new_project_layout(
            catalog, games[bounded_new_project_index(current, games.size(), game_delta)]);
        return;
    }
    const int shape_delta = nk_input_is_key_pressed(&ui_context()->input, NK_KEY_LEFT)    ? -1
                            : nk_input_is_key_pressed(&ui_context()->input, NK_KEY_RIGHT) ? 1
                                                                                       : 0;
    if (shape_delta != 0) {
        const auto shapes = new_project_shapes(catalog, selected->game);
        const auto current = std::ranges::find(shapes, selected->lane_shape) - shapes.begin();
        (void)select_first_new_project_layout(
            catalog, selected->game,
            shapes[bounded_new_project_index(current, shapes.size(), shape_delta)]);
        return;
    }
    if (!nk_input_is_key_pressed(&ui_context()->input, NK_KEY_TAB))
        return;
    std::vector<const new_project_layout_entry_view_t*> variants;
    for (const auto& entry : catalog.entries)
        if (entry.game == selected->game && entry.lane_shape == selected->lane_shape)
            variants.push_back(&entry);
    const auto current = std::ranges::find(variants, selected) - variants.begin();
    select_new_project_layout(*variants[bounded_new_project_index(current, variants.size(), 1)]);
}

static void render_new_project_games(const new_project_layout_catalog_view_t& catalog,
                                     const new_project_layout_entry_view_t& selected) {
    const auto games = new_project_games(catalog);
    nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_default,
                          static_cast<int>(games.size()));
    for (const auto game : games)
        if (new_project_button(game.data(), game == selected.game))
            (void)select_first_new_project_layout(catalog, game);
}

static void render_new_project_shapes(const new_project_layout_catalog_view_t& catalog,
                                      const new_project_layout_entry_view_t& selected) {
    const auto shapes = new_project_shapes(catalog, selected.game);
    constexpr int columns = 6;
    for (std::size_t offset = 0; offset < shapes.size(); offset += columns) {
        const auto count = static_cast<int>(std::min<std::size_t>(columns, shapes.size() - offset));
        nk_layout_row_dynamic(ui_context(), 34.0f, count);
        for (int column = 0; column < count; ++column) {
            const auto shape = shapes[offset + static_cast<std::size_t>(column)];
            if (new_project_button(shape.data(), shape == selected.lane_shape))
                (void)select_first_new_project_layout(catalog, selected.game, shape);
        }
    }
}

static void render_new_project_variants(const new_project_layout_catalog_view_t& catalog,
                                        const new_project_layout_entry_view_t& selected) {
    std::vector<const new_project_layout_entry_view_t*> variants;
    for (const auto& entry : catalog.entries)
        if (entry.game == selected.game && entry.lane_shape == selected.lane_shape)
            variants.push_back(&entry);
    constexpr std::size_t columns = 4;
    for (std::size_t offset = 0; offset < variants.size(); offset += columns) {
        const auto count = static_cast<int>(std::min(columns, variants.size() - offset));
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_compact, count);
        for (int column = 0; column < count; ++column) {
            const auto* entry = variants[offset + static_cast<std::size_t>(column)];
            if (new_project_button(entry->variant.data(), entry->id == selected.id))
                select_new_project_layout(*entry);
        }
    }
}

static auto new_project_lane_color(wormedit::lane_role_t role) -> nk_color {
    using wormedit::ui::theme::UiColor;
    using enum wormedit::lane_role_t;
    if (role == scratch)
        return nk_rgb(139, 50, 37);
    if (role == foot_pedal)
        return nk_rgb(138, 106, 44);
    if (role == free_zone)
        return nk_rgb(47, 79, 89);
    if (role == autoplay || role == invisible || role == mine)
        return wormedit::ui::chrome::color(UiColor::surface_active);
    return wormedit::ui::chrome::color(UiColor::surface_hover);
}

static void render_new_project_preview(const new_project_layout_entry_view_t& selected) {
    namespace chrome = wormedit::ui::chrome;
    nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::row_text, 1);
    nk_label_colored(ui_context(), selected.label.data(), NK_TEXT_LEFT,
                     chrome::color(chrome::UiColor::text_bright));
    nk_layout_row_dynamic(ui_context(), 54.0f, 1);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, ui_context()) == NK_WIDGET_INVALID || selected.preview_lane_roles.empty())
        return;
    auto* canvas = nk_window_get_canvas(ui_context());
    nk_fill_rect(canvas, bounds, 4.0f, chrome::color(chrome::UiColor::surface));
    const auto lanes = static_cast<float>(selected.preview_lane_roles.size());
    const auto lane_width = std::max(2.0f, (bounds.w - 16.0f) / lanes);
    for (std::size_t index = 0; index < selected.preview_lane_roles.size(); ++index) {
        const auto x = bounds.x + 8.0f + static_cast<float>(index) * lane_width;
        nk_fill_rect(canvas, nk_rect(x, bounds.y + 7.0f, lane_width - 1.0f, bounds.h - 14.0f), 1.0f,
                     new_project_lane_color(selected.preview_lane_roles[index]));
    }
}

static auto render_new_project_layout_choice(const new_project_layout_catalog_view_t& catalog)
    -> bool {
    navigate_new_project_layout(catalog);
    auto* selected = catalog.find(project_dialogs_state.new_project_wizard.layout_id);
    if (!selected)
        return false;
    render_new_project_games(catalog, *selected);
    selected = catalog.find(project_dialogs_state.new_project_wizard.layout_id);
    render_new_project_shapes(catalog, *selected);
    selected = catalog.find(project_dialogs_state.new_project_wizard.layout_id);
    render_new_project_variants(catalog, *selected);
    selected = catalog.find(project_dialogs_state.new_project_wizard.layout_id);
    render_new_project_preview(*selected);
    return true;
}

static void render_new_project_wizard(const wormedit::ui::workspace_view_t& view,
                                      wormedit::ui::workspace_action_t& action, int width, int height) {
    if (!project_dialogs_state.new_project_wizard.open)
        return;
    namespace chrome = wormedit::ui::chrome;

    auto& dialog = project_dialogs_state.project_modal_dialog;
    const bool audio_path_too_long =
        project_dialogs_state.new_project_wizard.audio &&
        project_dialogs_state.new_project_wizard.audio_path.size() > wormedit::maximum_project_path_bytes;
    if (chrome::dialog_begin(
            dialog, ui_context(), "Create project",
            project_dialogs_state.new_project_wizard.audio ? "Import audio as a new project?" : "Create a new project",
            {.modal = true,
             .width = 760.0f,
             .area = nk_vec2(static_cast<float>(width), static_cast<float>(height))})) {
        if (project_dialogs_state.new_project_wizard.audio)
            chrome::dialog_text(dialog, ui_context(), project_dialogs_state.new_project_wizard.audio_path.c_str(),
                                chrome::color(chrome::UiColor::text_muted));
        const bool valid_layout = render_new_project_layout_choice(view.new_project_layouts);
        if (audio_path_too_long)
            chrome::dialog_text(dialog, ui_context(), "Audio path is too long to import.",
                                chrome::color(chrome::UiColor::conflict));
        chrome::dialog_footer_begin(dialog, ui_context(), 2, false,
            chrome::dialog_button_width_for(ui_context(), {"Cancel", "Create project", "Open chart"}));
        if (chrome::dialog_button(dialog, ui_context(), "Cancel", chrome::DialogButtonRole::secondary))
            cancel_new_project_wizard(action);
        if (chrome::dialog_button(dialog, ui_context(), "Create project",
                                  chrome::DialogButtonRole::primary,
                                  !audio_path_too_long && valid_layout))
            confirm_new_project_wizard(action);
    }
    // Escape cancels like the Cancel button (the dialog may already have closed itself).
    if (chrome::dialog_end(dialog, ui_context()) == chrome::DialogResult::cancel && project_dialogs_state.new_project_wizard.open)
        cancel_new_project_wizard(action);
}

static void cancel_bms_encoding_dialog(wormedit::ui::workspace_action_t& action) {
    if (action.kind == WORM_UI_WORKSPACE_ACTION_NONE)
        action.kind = WORM_UI_WORKSPACE_ACTION_CANCEL_BMS_ENCODING;
}

static auto render_bms_profile_choice(const wormedit::ui::workspace_view_t& view) -> std::string_view {
    if (!view.pending_bms_profile_required) return {};
    namespace chrome = wormedit::ui::chrome;
    chrome::dialog_text(project_dialogs_state.project_modal_dialog, ui_context(),
        "Choose the lane layout for every playable channel, including inactive branches.",
        chrome::color(chrome::UiColor::text));
    std::vector<const char*> labels{"Choose lane layout"};
    for (const auto& entry : view.bms_lane_profiles.entries) labels.push_back(entry.label.data());
    if (project_dialogs_state.bms_lane_profile_choice >= static_cast<int>(labels.size())) project_dialogs_state.bms_lane_profile_choice = 0;
    nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_default, 1);
    project_dialogs_state.bms_lane_profile_choice = chrome::safe_combo(ui_context(), labels.data(),
        static_cast<int>(labels.size()), project_dialogs_state.bms_lane_profile_choice, 25, nk_vec2(360.0f, 240.0f));
    return project_dialogs_state.bms_lane_profile_choice == 0 ? std::string_view{} :
        view.bms_lane_profiles.entries[static_cast<std::size_t>(project_dialogs_state.bms_lane_profile_choice - 1)].id;
}

static void sync_bms_import_choices(const wormedit::ui::workspace_view_t& view, const std::string& path) {
    if (path != project_dialogs_state.bms_encoding_path_seen) {
        project_dialogs_state.bms_encoding_path_seen = path;
        project_dialogs_state.bms_encoding_choice = 0;
        project_dialogs_state.bms_lane_profile_choice = 0;
        for (std::size_t i = 0; i < view.bms_encodings.entries.size(); ++i)
            if (view.bms_encodings.entries[i].id == view.pending_bms_encoding)
                project_dialogs_state.bms_encoding_choice = static_cast<int>(i);
    }
}

static auto render_bms_encoding_choice(const wormedit::ui::workspace_view_t& view)
    -> std::optional<wormedit::text_encoding_t> {
    namespace chrome = wormedit::ui::chrome;
    std::array<const char*, wormedit::text_encoding_count> labels{};
    const int count = static_cast<int>(std::min(view.bms_encodings.entries.size(), labels.size()));
    for (int i = 0; i < count; ++i)
        labels[static_cast<std::size_t>(i)] = view.bms_encodings.entries[i].label.data();
    if (project_dialogs_state.bms_encoding_choice >= count) project_dialogs_state.bms_encoding_choice = 0;
    nk_layout_row_dynamic(ui_context(), 15, 1);
    nk_label_colored(ui_context(), "Encoding", NK_TEXT_LEFT, chrome::color(chrome::UiColor::text_muted));
    nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_default, 1);
    project_dialogs_state.bms_encoding_choice = chrome::safe_combo(ui_context(), labels.data(), count,
                      project_dialogs_state.bms_encoding_choice, 25, nk_vec2(250.0f, 180.0f));
    if (count == 0) return {};
    return view.bms_encodings.entries[project_dialogs_state.bms_encoding_choice].id;
}

// The chart's own title and names in the chosen encoding, so a wrong choice is visible as gibberish.
static void render_bms_encoding_sample(wormedit::ui::chrome::Dialog& dialog,
                                       const wormedit::ui::workspace_view_t& view, wormedit::text_encoding_t encoding) {
    namespace chrome = wormedit::ui::chrome;
    const auto sample = std::ranges::find(view.pending_bms_encoding_samples, encoding,
                                          &wormedit::ui::kind_descriptor_view_t<wormedit::text_encoding_t>::id);
    if (sample == view.pending_bms_encoding_samples.end()) return;
    chrome::dialog_text(dialog, ui_context(), sample->label.empty() ? "The file cannot be read in this encoding."
                                                                   : "With this encoding the chart says:",
                        chrome::color(chrome::UiColor::text_muted));
    for (const auto line : std::views::split(sample->label, '\n'))
        chrome::dialog_text(dialog, ui_context(), std::string{std::string_view{line}}.c_str(),
                            chrome::color(chrome::UiColor::text));
}

static void render_bms_encoding_dialog(const wormedit::ui::workspace_view_t& view,
                                       wormedit::ui::workspace_action_t& action, int width, int height) {
    const std::string path{view.pending_bms_encoding_path};
    if (path.empty()) {
        project_dialogs_state.bms_encoding_path_seen.clear();
        return;
    }
    project_dialogs_state.new_project_wizard.open = false;
    sync_bms_import_choices(view, path);
    namespace chrome = wormedit::ui::chrome;
    auto& dialog = project_dialogs_state.project_modal_dialog;
    const auto* title = view.pending_bms_profile_required ? "BMS import options" : "BMS text encoding";
    if (chrome::dialog_begin(dialog, ui_context(), title, title,
            {.modal = true, .width = 520.0f,
             .area = nk_vec2(static_cast<float>(width), static_cast<float>(height))})) {
        chrome::dialog_text(dialog, ui_context(), path.c_str(), chrome::color(chrome::UiColor::text_muted));
        const auto profile = render_bms_profile_choice(view);
        if (!view.pending_bms_profile_required)
            chrome::dialog_text(dialog, ui_context(), "This chart contains non-ASCII text without a UTF-8 BOM.",
                                chrome::color(chrome::UiColor::text));
        const auto encoding = render_bms_encoding_choice(view);
        if (encoding) render_bms_encoding_sample(dialog, view, *encoding);
        chrome::dialog_footer_begin(dialog, ui_context(), 2, false,
            chrome::dialog_button_width_for(ui_context(), {"Cancel", "Create project", "Open chart"}));
        if (chrome::dialog_button(dialog, ui_context(), "Cancel", chrome::DialogButtonRole::secondary))
            cancel_bms_encoding_dialog(action);
        if (chrome::dialog_button(dialog, ui_context(), "Open chart", chrome::DialogButtonRole::primary,
                encoding.has_value() && (!view.pending_bms_profile_required || !profile.empty())) &&
            action.kind == WORM_UI_WORKSPACE_ACTION_NONE &&
            path.size() <= wormedit::maximum_project_path_bytes) {
            action.kind = WORM_UI_WORKSPACE_ACTION_OPEN_FILE;
            action.project_open.encoding_id = *encoding;
            action.project_open.lane_profile_id = profile;
            action.project_open.path = path.c_str();
        }
    }
    if (chrome::dialog_end(dialog, ui_context()) == chrome::DialogResult::cancel)
        cancel_bms_encoding_dialog(action);
}

void frontend::render_project_modals(const WorkspaceRenderContext& frame) {
    if (frame.view.pending_bms_encoding_path.empty())
        render_new_project_wizard(frame.view, frame.action, frame.width, frame.height);
    render_bms_encoding_dialog(frame.view, frame.action, frame.width, frame.height);
}

void frontend::consume_pending_file_action(const wormedit::ui::workspace_view_t* view,
                                          wormedit::ui::workspace_action_t& action) {
    const auto pending = std::exchange(project_dialogs_state.pending_file_action, {});
    if (pending.kind == WORM_UI_WORKSPACE_ACTION_NONE) return;
    const bool eligible = view && view->project_id.value == pending.project &&
        action.kind == WORM_UI_WORKSPACE_ACTION_NONE && !project_modal_active(*view) &&
        !view->is_options_open() && !project_dialog_active() && !project_dialogs_state.new_project_wizard.open;
    if (!eligible) return;
    const bool needs_project = pending.kind == WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT ||
        pending.kind == WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT;
    if (needs_project && !view->project_loaded) return;
    if (pending.kind == WORM_UI_WORKSPACE_ACTION_OPEN_FILE || pending.save_as ||
        (pending.kind == WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT && !view->project_has_native_path))
        start_project_file_dialog(pending.kind, view->project_title);
    else action.kind = pending.kind;
}

void frontend::reset_project_dialogs() {
    reset_project_dialog();
    project_dialogs_state.pending_file_action = {};
    project_dialogs_state.new_project_wizard = {};
}
