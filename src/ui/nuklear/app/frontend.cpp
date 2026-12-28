#include "ui/nuklear/app/command_menu.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/nuklear/compose/compose_resources.h"
#include "ui/nuklear/resources/sound_import_dialog.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/app/frontend_compose_bridge.h"
#include "ui/nuklear/app/frontend_events.h"
#include "ui/nuklear/app/frontend_file_jobs.h"
#include "ui/nuklear/app/frontend_frame_timing.h"
#include "ui/nuklear/app/frontend_menus.h"
#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/app/frontend_notifications.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/nuklear/app/frontend_project_dialogs.h"
#include "ui/nuklear/app/frontend_recovery.h"
#include "ui/nuklear/app/frontend_transport.h"
#include "ui/frontend/actions.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/workspace.h"
#include "ui/frontend/options_view.h"
#include "ui/frontend/setup_view.h"
#include "ui/frontend/metadata_view.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/audio_view_limits.h"
#include "ui/nuklear/audio/audio_panel.h"
#include "ui/nuklear/audio/audio_sounds_dock.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_ui_window_of.h"
#include "ui/nuklear/audio/player_preview.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/content_margin.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/chrome/ui_gallery.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_layers_panel.h"
#include "ui/nuklear/compose/compose_note_menu.h"
#include "ui/nuklear/compose/compose_panel.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/compose/compose_ui_window_of.h"
#include "ui/nuklear/metadata/metadata_panel.h"
#include "ui/nuklear/metadata/metadata_state.h"
#include "ui/nuklear/metadata/metadata_timing_links_section.h"
#include "ui/nuklear/preferences/lane_keys_dialog.h"
#include "ui/nuklear/preferences/options_window.h"
#include "ui/nuklear/project/chart_import_dialog.h"
#include "ui/nuklear/project/compare_panel.h"
#include "ui/nuklear/project/setup_panel.h"
#include "ui/nuklear/render/image_quad.h"
#include "ui/nuklear/render/smooth_line.h"
#include "ui/nuklear/render/sdl_region_scope.h"
#include "ui/nuklear/resources/sound_import_runtime.h"
#include "ui/nuklear/timing/timing_settings_panel.h"
#include "ui/nuklear/timing/timing_stage_editor.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <string>
#include <utility>
#include "ui/nuklear/compose/compose_layers_state.h"

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;

namespace {
struct frontend_frame_state_t {
    wormedit::ui::gallery::state_t gallery;
};
frontend_frame_state_t frame_state;
} // namespace

static void render_workspace_error(wormedit::ui::workspace_action_t* action, int width, int height,
                                   const char* diagnostic, bool input_blocked = false) {
    worm_ui_nuklear_compose_discard_frame_input();
    if (nk_begin(ui_context(), "wormedit-workspace", nk_rect(0, 0, (float)width, (float)height),
                 NK_WINDOW_NO_SCROLLBAR | NK_WINDOW_BACKGROUND | (input_blocked ? NK_WINDOW_NO_INPUT : 0))) {
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_primary, 1);
        worm_ui_nuklear_retire_setup_popups(ui_context());
        worm_ui_nuklear_compose_state().retire_palette_context_menus(ui_context());
        nk_label(ui_context(), "The editor could not display this workspace frame.", NK_TEXT_LEFT);
        nk_layout_row_dynamic(ui_context(), 72, 1);
        nk_label_wrap(ui_context(), diagnostic && diagnostic[0]
                                     ? diagnostic
                                     : "No diagnostic was provided for the workspace error.");
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_primary, 2);
        if (wormedit::ui::chrome::button_label(ui_context(), "Project")) {
            action->kind = WORM_UI_WORKSPACE_ACTION_SWITCH_TAB;
            action->tab = wormedit::workspace_tab_t::setup;
        }
        if (wormedit::ui::chrome::button_label(ui_context(), "Quit")) {
            action->kind = WORM_UI_WORKSPACE_ACTION_QUIT;
        }
    }
    nk_end(ui_context());
    expose_shortcut_input(action, nullptr);
}

wormedit::ui::workspace_action_t worm_ui_frontend_workspace_error(
    const char* diagnostic, const wormedit::ui::notification_view_t* notifications,
    const wormedit::ui::close_confirmation_view_t* close) {
    worm_ui_nuklear_compose_state().layer_editor->layer_creation_request.reset();
    worm_ui_nuklear_begin_image_quad_frame();
    wormedit::ui::nuklear::begin_smooth_line_frame();
    wormedit::ui::workspace_action_t action{};
    action.kind = WORM_UI_WORKSPACE_ACTION_NONE;
    consume_project_file_dialog(action);
    action.tab = wormedit::workspace_tab_t::setup;
    action.audio_offset_drag.action = WORM_UI_AUDIO_OFFSET_DRAG_NONE;
    action.compose.kind = WORM_UI_COMPOSE_ACTION_NONE;
    if (!ui_context() || (!ui_window() && !headless())) {
        return action;
    }
    int width = 0;
    int height = 0;
    if (!frontend_window_size(&width, &height)) {
        return action;
    }
    const bool modal = close && close->visible;
    remember_workspace_error_notifications(notifications, modal);
    render_workspace_error(&action, width, height, diagnostic, modal);
    if (close) render_close_confirmation(*close, {}, action, width, height);
    render_workspace_error_notifications(action.notifications, width, height, modal);
    return action;
}

static void render_workspace_tabs(const wormedit::ui::workspace_view_t* view,
                                  wormedit::ui::workspace_action_t* action) {
    int visible_tabs = 0;
    for (const auto& item : view->tabs) visible_tabs += !item.label.empty();
    nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_primary, visible_tabs);
    for (std::size_t tab = 0; tab < view->tabs.size(); ++tab) {
        const auto& item = view->tabs[tab];
        if (item.label.empty()) continue;
        const bool selected = tab == std::to_underlying(view->active_tab);
        const auto* font = ui_context()->style.font;
        const auto label_width = font->width(font->userdata, font->height, item.label.data(),
                                             static_cast<int>(item.label.size()));
        const auto* tooltip = label_width > nk_widget_bounds(ui_context()).w - 20.0f ? item.label.data() : nullptr;
        const bool clicked = wormedit::ui::chrome::mode_button(
            ui_context(), item.label.data(), tooltip, selected, item.enabled);
        if (clicked && item.enabled && !selected &&
            action->kind == WORM_UI_WORKSPACE_ACTION_NONE) {
            action->kind = WORM_UI_WORKSPACE_ACTION_SWITCH_TAB;
            action->tab = item.id;
        }
    }
}

static auto workspace_content_flags(bool fixed_viewport, bool form_screen) -> nk_flags {
    if (form_screen) return 0;
    return fixed_viewport ? NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR : NK_WINDOW_BORDER;
}

static void prepare_workspace_content_scroll(nk_context* context, bool fixed_viewport) {
    if (fixed_viewport) nk_group_set_scroll(context, "workspace-content", 0, 0);
}

static void retire_sound_picker(const wormedit::ui::workspace_view_t& view, wormedit::ui::workspace_action_t& action) {
    if (view.active_tab == wormedit::workspace_tab_t::compose && view.compose.visible &&
        !view.options->visible && !project_modal_active(view)) return;
    auto& state = worm_ui_nuklear_compose_state();
    cancel_compose_sound_picker(state.sound_picker_ui.sound_picker);
    auto compose_window = wormedit::ui::compose_ui_window_of(action);
    render_compose_sound_picker(ui_context(), view.compose, compose_window, state, false);
}

static void retire_bookmark_editors(const wormedit::ui::workspace_view_t& view, wormedit::ui::workspace_action_t& action) {
    if (view.active_tab == wormedit::workspace_tab_t::compose && view.compose.visible) return;
    auto& state = worm_ui_nuklear_compose_state();
    worm_ui_nuklear_bookmark_chooser_cancel(ui_context(), state.bookmark_ui.bookmark_chooser);
    cancel_compose_bookmark_rename(state.bookmark_ui.bookmark_rename);
    auto compose_window = wormedit::ui::compose_ui_window_of(action);
    (void)worm_ui_nuklear_render_compose_bookmark_chooser(ui_context(), view.compose.bookmark_chooser,
        &compose_window.compose, &compose_window.stamp, false, &state.bookmark_ui.bookmark_chooser);
    render_compose_bookmark_rename(ui_context(), view.compose, compose_window.compose, compose_window.stamp, state.bookmark_ui.bookmark_rename,
        nk_rect(0, 0, 0, 0), false);
}

static void render_workspace_content(wormedit::ui::workspace_view_t& view,
                                     wormedit::ui::workspace_action_t& action) {
    const bool metadata_interactive = window_focused() && view.metadata->visible &&
        !options_owns_content_input(view) && !project_modal_active(view) &&
        !project_dialog_active() && !notification_modal() && !is_menu_open();
    if (!metadata_interactive) worm_ui_nuklear_cancel_metadata_tag_drag();
    const bool fixed_viewport = view.compose.visible ||
        (view.audio_slices->visible && !view.setup->visible && !view.metadata->visible);
    prepare_workspace_content_scroll(ui_context(), fixed_viewport);
    // Project and Metadata share the form column and its margins.
    const bool padded = view.metadata->visible || view.setup->visible;
    if (padded) {
        const auto margin = wormedit::ui::layout::form_side_margin(static_cast<float>(last_window_width()));
        nk_style_push_vec2(ui_context(), &ui_context()->style.window.group_padding,
                           nk_vec2(margin, wormedit::ui::layout::vertical_margin));
    }
    const bool open = nk_group_begin(ui_context(), "workspace-content",
                                     workspace_content_flags(fixed_viewport, padded)) != 0;
    if (padded) nk_style_pop_vec2(ui_context());
    if (!open) return;
    retire_sound_picker(view, action);
    retire_bookmark_editors(view, action);
    auto audio_window = wormedit::ui::audio_ui_window_of(action);
    if (view.setup->visible) {
        (void)render_recovery_panel(view, action.recovery, action.kind);
        worm_ui_nuklear_render_setup_panel(ui_context(), &*view.setup, &action);
    } else if (view.metadata->visible) {
        (void)render_recovery_panel(view, action.recovery, action.kind);
        worm_ui_nuklear_render_metadata_panel(ui_context(), &*view.metadata, &audio_window,
                                              metadata_interactive);
    } else if (view.compose.visible) {
        const auto clicks = double_clicks();
        auto& compose = view.compose;
        auto compose_window = wormedit::ui::compose_ui_window_of(action);
        worm_ui_nuklear_render_compose_panel(
            ui_context(), &compose, &view.timing, &compose_window, window_focused(),
            ime_composition_active(), clicks.data(), clicks.size(),
            shortcut_event_count());
    } else if (view.audio_slices->visible) {
        const bool interactive = audio_content_interactive(view);
        auto compose_window = wormedit::ui::compose_ui_window_of(action);
        const wormedit::ui::audio_sounds_dock_t dock{*view.compose.sounds, compose_window, interactive};
        worm_ui_nuklear_render_audio_slices(ui_context(), &*view.audio_slices, &audio_window, true, interactive, {}, &dock);
    } else if (view.compare.visible) {
        worm_ui_nuklear_render_compare_panel(ui_context(), &view.compare, &action.compare, &action.kind);
    } else {
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_compact, 1);
        if (view.summary_lines.size() == 0) nk_label(ui_context(), "No items in this view.", NK_TEXT_LEFT);
        for (size_t line = 0; line < view.summary_lines.size(); ++line) {
            if (!view.summary_lines[line].empty()) nk_label(ui_context(), view.summary_lines[line].c_str(), NK_TEXT_LEFT);
        }
    }
    nk_group_end(ui_context());
}

static auto workspace_base_view_valid(const wormedit::ui::workspace_view_t& view) -> bool {
    return std::to_underlying(view.active_tab) < view.tabs.size();
}

static auto metadata_workspace_view_valid(const wormedit::ui::metadata_view_t& metadata) -> bool {
    return !metadata.visible ||
           (metadata.audio_waveform_rows.size() <= wormedit::ui::audio_waveform_row_limit &&
            !(metadata.audio_waveform_analysis_pending && metadata.audio_waveform_available) &&
            (metadata.audio_waveform_available || metadata.audio_waveform_rows.size() == 0) &&
            (!metadata.audio_waveform_available ||
             (metadata.audio_waveform_rows.size() != 0 &&
              metadata.audio_waveform_total_frames != 0 &&
              metadata.audio_waveform_sample_rate != 0 &&
              metadata.audio_waveform_has_selected_asset)));
}

static auto workspace_validation_error(const wormedit::ui::workspace_view_t& view) -> const char* {
    if (!view.project_loaded)
        return nullptr;
    if (!workspace_base_view_valid(view)) return "Workspace view data is invalid.";
    if (!metadata_workspace_view_valid(*view.metadata)) return "Metadata view data is invalid.";
    if (view.compose.visible &&
        !worm_ui_nuklear_timing_view_valid(&view.timing))
        return "Timing view data is invalid.";
    if (view.audio_slices->visible &&
        !worm_ui_nuklear_audio_slices_view_valid(&*view.audio_slices))
        return "Audio slices view data is invalid.";
    if (!worm_ui_nuklear_player_preview_view_valid(&view.player_preview))
        return "Player preview view data is invalid.";
    if (view.compose.visible && !worm_ui_nuklear_compose_view_valid(&view.compose))
        return "Compose view data is invalid.";
    return nullptr;
}

static nk_flags workspace_window_flags(const wormedit::ui::workspace_view_t& view) {
    const auto flags = NK_WINDOW_NO_SCROLLBAR | NK_WINDOW_BACKGROUND;
    return flags | ((project_modal_active(view) || command_menu_owns_input()) ? NK_WINDOW_NO_INPUT : 0);
}

static void render_empty_project_window(const WorkspaceRenderContext& frame) {
    if (nk_begin(ui_context(), "wormedit-workspace",
                 nk_rect(0, 0, static_cast<float>(frame.width), static_cast<float>(frame.height)),
                 workspace_window_flags(frame.view))) {
        worm_ui_nuklear_retire_setup_popups(ui_context());
        worm_ui_nuklear_compose_state().retire_palette_context_menus(ui_context());
        worm_ui_nuklear_dismiss_layer_popup(ui_context(), *worm_ui_nuklear_compose_state().layer_editor);
        dismiss_compose_note_popup(ui_context());
        {
            const wormedit::ui::nuklear::sdl_region_scope_t header(
                ui_context(), wormedit::ui::nuklear::sdl_region_t::header);
            render_title_bar(&frame.view, &frame.action);
        }
        const float recovery_height = render_recovery_panel(frame.view, frame.action.recovery, frame.action.kind);
        const float available_height = std::max(100.0f,
                                                static_cast<float>(frame.height) - 28.0f - worm_ui_frontend_title_bar_height() -
                                                    recovery_height);
        render_empty_project_content(frame.view, frame.action, available_height);

    }
    nk_end(ui_context());
    render_project_modals(frame);
}

static void render_workspace_main_window(const WorkspaceRenderContext& frame) {
    auto& view = frame.view;
    auto& action = frame.action;
    if (!view.project_loaded) {
        render_empty_project_window(frame);
        return;
    }
    if (nk_begin(ui_context(), "wormedit-workspace",
                 nk_rect(0, 0, static_cast<float>(frame.width), static_cast<float>(frame.height)),
                 workspace_window_flags(frame.view))) {
        worm_ui_nuklear_retire_setup_popups(ui_context());
        worm_ui_nuklear_compose_state().retire_palette_context_menus(ui_context());
        worm_ui_nuklear_dismiss_layer_popup(ui_context(), *worm_ui_nuklear_compose_state().layer_editor);
        dismiss_compose_note_popup(ui_context());
        // A full-screen or focus preview hides everything below the title bar: skip drawing it.
        if (worm_ui_nuklear_player_preview_covers_workspace(view.player_preview)) {
            {
                const wormedit::ui::nuklear::sdl_region_scope_t header(
                    ui_context(), wormedit::ui::nuklear::sdl_region_t::header);
                render_title_bar(&view, &action);
            }
            // Compose's queued input is consumed by its navigation inside the preview window.
            nk_end(ui_context());
            render_project_modals(frame);
            return;
        }
        {
            const wormedit::ui::nuklear::sdl_region_scope_t header(
                ui_context(), wormedit::ui::nuklear::sdl_region_t::header);
            render_title_bar(&view, &action);
            render_workspace_tabs(&view, &action);
        }
        render_transport_seek_control(view, action);
        const float recovery_height = render_recovery_above_content(view, action.recovery, action.kind);
        const float free_seek_row = has_transport_seek_bar(view) ? 0.0f
            : transport_seek_row_height + ui_context()->style.window.spacing.y;
        float content_height = frame.height > 300
                                  ? static_cast<float>(frame.height) - 104.0f - worm_ui_frontend_title_bar_height() -
                                        (view.compose.visible && view.compose.bgm_bar_reserved
                                             ? WORM_UI_BGM_BAR_CHROME_HEIGHT : 0.0f) -
                                        recovery_height + free_seek_row
                                  : 80.0f;
        if (content_height < 80.0f) content_height = 80.0f;
        nk_layout_row_dynamic(ui_context(), content_height, 1);
        render_workspace_content(view, action);
        {
            const wormedit::ui::nuklear::sdl_region_scope_t status(
                ui_context(), wormedit::ui::nuklear::sdl_region_t::status);
            render_status_bar(&view, &action);
        }

    }
    nk_end(ui_context());
    render_project_modals(frame);
}

static void render_auxiliary_windows(const WorkspaceRenderContext& frame) {
    // Stays unset on every early return below; the preview sets it again when it draws.
    clear_player_preview_bounds();
    if (frame.view.lane_keys && frame.view.lane_keys->visible) {
        wormedit::ui::nuklear::render_lane_keys_dialog(ui_context(), *frame.view.lane_keys,
            frame.action.lane_keys, frame.width, frame.height);
        return;
    }
    render_file_jobs(frame.view.file_jobs, frame.action.file_jobs, frame.height);
    worm_ui_nuklear_render_setup_dialogs(ui_context(), *frame.view.setup, frame.action);
    render_metadata_timing_link_confirmation(ui_context(), *frame.view.metadata, frame.action.timing_link);
    render_close_confirmation(frame.view.close_confirmation, frame.view.file_jobs.saving, frame.action,
                              frame.width, frame.height);
    if (frame.view.project_loaded &&
        worm_ui_nuklear_render_chart_import_dialog(ui_context(), frame.view.chart_import, frame.action.chart_import, frame.action.project_open,
                                                   frame.width, frame.height))
        start_project_file_dialog(WORM_UI_WORKSPACE_ACTION_IMPORT_CHART_FILE);
    if (!project_modal_active(frame.view))
        worm_ui_nuklear_render_options_window(ui_context(), &*frame.view.options, &frame.action.options,
                                               &frame.action.lane_keys);
    if (project_modal_active(frame.view)) {
        worm_ui_nuklear_cancel_options_drag();
        return;
    }
    if (!frame.view.project_loaded) {
        render_tap_timing_tool(frame);
        return;
    }
    render_frame_timing_overlay(frame.width, frame.height);
    render_tap_timing_tool(frame);
    worm_ui_nuklear_render_timing_settings_panel(ui_context(), frame.view, frame.action.timing_settings,
                                                  frame.action.compose, frame.action.menu_command_id);
    render_player_preview(frame);
}

// Overlays that stay above every workspace state, including workspace errors and first run.
static void render_frame_overlays(wormedit::ui::workspace_view_t& view,
                                  wormedit::ui::workspace_action_t& action, int width, int height) {
    render_about(view);
    render_first_run(view, action);
    render_notification_frame(view.notifications, action.notifications, width, height, project_modal_active(view));
}

wormedit::ui::workspace_action_t worm_ui_frontend_compose(wormedit::ui::workspace_view_t* view) {
    struct RequestFrame {
        ~RequestFrame() { wormedit::ui::chrome::context_menu_finish_frame(); }
    } request_frame;
    MenuPointerCapture menu_pointer_capture{ui_context()};
    wormedit::ui::nuklear::tooltip::set_viewport(nk_rect(0.0F, 0.0F, 0.0F, 0.0F));
    reset_compose_canvas_viewport_for_testing();
    worm_ui_nuklear_sync_setup_popups(ui_context(), view ? &*view->setup : nullptr);
    remember_notification_frame(view);
    remember_keyboard_frame(view);
    remember_context_menu_scope(view);
    remember_project_saving(view);
    worm_ui_nuklear_begin_image_quad_frame();
    wormedit::ui::nuklear::begin_smooth_line_frame();
    wormedit::ui::workspace_action_t action{};
    action.kind = WORM_UI_WORKSPACE_ACTION_NONE;
    action.tab = wormedit::workspace_tab_t::setup;
    action.audio_offset_drag.action = WORM_UI_AUDIO_OFFSET_DRAG_NONE;
    action.compose.kind = WORM_UI_COMPOSE_ACTION_NONE;
    consume_project_file_dialog(action);
    if (ui_context() && view) synchronize_metadata_timing_links(ui_context(), *view->metadata);
    consume_pending_file_action(view, action);
    if (!ui_context() || (!ui_window() && !headless()) || !view) {
        worm_ui_nuklear_compose_state().layer_editor->layer_creation_request.reset();
        worm_ui_nuklear_compose_discard_frame_input();
        expose_shortcut_input(&action, view);
        return action;
    }
    (void)wormedit::ui::chrome::popup_update_release_pending(
        ui_context(), worm_ui_nuklear_compose_state().dialogs.compose_dialog_release_pending);
    service_native_menu(*view, action);
    retire_unavailable_layer_actions(*view);
    set_tap_timing_visible(view->tap_timing.visible && !project_modal_active(*view));
    sync_pending_audio_project(*view);

    const auto* validation_error = workspace_validation_error(*view);
    prepare_command_menu(view, !validation_error && window_focused() &&
        !view->options->visible && !project_modal_active(*view) && !project_dialog_active() &&
        !notification_modal() && !command_menu_dialog_blocked() &&
        !wormedit::ui::chrome::context_menu_keyboard_owned());
    const compose_input_occlusion_scope_t occlusion{view->compose,
        is_compose_input_occluded_this_frame(*view)};
    // Existing command owners see the closing frame before release guards retire.
    worm_ui_nuklear_update_compose_release_latches(worm_ui_nuklear_compose_state(), ui_context());

    int width = 0;
    int height = 0;
    if (!frontend_window_size(&width, &height)) {
        worm_ui_nuklear_compose_discard_frame_input();
        expose_shortcut_input(&action, view);
        return action;
    }
    wormedit::ui::nuklear::tooltip::set_viewport(
        nk_rect(0.0F, 0.0F, static_cast<float>(width), static_cast<float>(height)));

    if (wormedit::ui::gallery::requested()) {
        wormedit::ui::gallery::render(ui_context(), frame_state.gallery, width, height);
        return action;
    }

    if (validation_error) {
        worm_ui_nuklear_compose_state().layer_editor->layer_creation_request.reset();
        worm_ui_nuklear_compose_state().abandon_palette_context_menus();
        render_workspace_error(&action, width, height, validation_error, view->close_confirmation.visible);
        render_close_confirmation(view->close_confirmation, view->file_jobs.saving, action, width, height);
        worm_ui_nuklear_render_keysound_group_review(ui_context(), view->compose, action.compose, action.stamp,
            worm_ui_nuklear_compose_state().sounds->catalog.keysound_group_review,
            worm_ui_nuklear_compose_state().sounds->catalog.keysound_group_menu.release_pending, width, height);
        render_frame_overlays(*view, action, width, height);
        return action;
    }

    const std::string window_title = std::string{view->project_title} +
                                     (view->dirty ? " *" : "") + " — wormedit";
    if (ui_window() && window_title != SDL_GetWindowTitle(ui_window()))
        SDL_SetWindowTitle(ui_window(), window_title.c_str());

    if (!view->project_loaded) {
        worm_ui_nuklear_compose_discard_frame_input();
        worm_ui_nuklear_audio_state().sound_list_valid = false;
        worm_ui_nuklear_compose_state().clear_sound_list_bounds();
        render_workspace_main_window(WorkspaceRenderContext{*view, action, width, height});
        render_auxiliary_windows(WorkspaceRenderContext{*view, action, width, height});
        render_command_menu(ui_context(), *view, action, width, height);
        render_frame_overlays(*view, action, width, height);
        expose_shortcut_input(&action, view);
        worm_ui_nuklear_audio_state().offset_escape_pending = false;
        return action;
    }

    const bool compose_tab_active = view->active_tab == wormedit::workspace_tab_t::compose;
    set_compose_area_shortcuts_active(compose_tab_active && view->compose.visible &&
        !project_modal_active(*view) && !command_menu_owns_input());
    auto compose_window = wormedit::ui::compose_ui_window_of(action);
    worm_ui_nuklear_prepare_compose_panel(&view->compose,
                                          compose_tab_active && !project_modal_active(*view), window_focused(),
                                          &compose_window);
    clear_inactive_compose_controls(*view, window_focused());

    worm_ui_nuklear_audio_state().sound_list_valid = false;
    worm_ui_nuklear_compose_state().clear_sound_list_bounds();
    render_workspace_main_window(WorkspaceRenderContext{*view, action, width, height});
    render_auxiliary_windows(WorkspaceRenderContext{*view, action, width, height});
    render_command_menu(ui_context(), *view, action, width, height);
    if (action.sound_import.pick_requested && !headless())
        worm_ui_nuklear_sound_import_pick(ui_window(), *view, action.sound_import.kind);
    consume_layer_creation_request(*view, action);
    worm_ui_nuklear_render_compose_dialogs(ui_context(), view->compose, compose_window,
        worm_ui_nuklear_compose_state());
    worm_ui_nuklear_consume_sound_picker(*view, action.compose, action.stamp, action.sound_import);
    worm_ui_nuklear_render_pending_sound_import(ui_context(), *view, action.compose, action.stamp, action.sound_import,
                                                width, height);
    worm_ui_nuklear_render_sound_slot_batch(ui_context(),
        worm_ui_nuklear_compose_state().sounds->slots.keysound_slot_batch, view->compose,
        action.compose, action.stamp, action.sound_import, width, height);
    worm_ui_nuklear_render_keysound_group_review(ui_context(), view->compose, action.compose, action.stamp,
        worm_ui_nuklear_compose_state().sounds->catalog.keysound_group_review,
            worm_ui_nuklear_compose_state().sounds->catalog.keysound_group_menu.release_pending, width, height);
    render_frame_overlays(*view, action, width, height);
    const bool compose_lane_focused =
        !worm_ui_nuklear_compose_state().inline_offset.bgm_column_count_edit.input_owned &&
        worm_ui_nuklear_compose_lane_focused(&view->compose, compose_tab_active, window_focused());
    if (compose_tab_active) consume_compose_text_hotkeys(action);
    else discard_compose_text_hotkeys();
    expose_shortcut_input(&action, view, compose_lane_focused,
                          compose_lane_focused ? view->compose.cursor->lane_id.value : 0);
    if (view->active_tab == wormedit::workspace_tab_t::setup && !context_invocation_blocked() &&
        !command_menu_owns_input() && !worm_ui_nuklear_setup_popup_owns_input())
        std::erase_if(action.input.shortcuts.events, [&](const auto& key) {
            return worm_ui_nuklear_project_chart_shortcut(*view->setup, key, action);
        });
    worm_ui_nuklear_audio_state().offset_escape_pending = false;
    return action;
}
