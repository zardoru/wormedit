#include "ui/frontend/workspace.h"
#include "ui/nuklear/timing/timing_settings_panel.h"
#include "ui/frontend/timing_edit.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/dialog.h"
#include <array>
#include <cstdint>
#include <cstdio>

static void render_timing_lane_visibility(nk_context* context, const wormedit::ui::workspace_view_t& workspace, wormedit::ui::compose_request_t& compose) {
    const auto* view = &workspace.compose;
    const auto* timing_view = &workspace.timing;
    nk_layout_row_dynamic(context, 15, 1);
    nk_label_colored(context, "Timing lanes", NK_TEXT_LEFT,
                     wormedit::ui::chrome::color(wormedit::ui::chrome::UiColor::text_muted));
    for (std::size_t row = 0; row < (view->timing_lane_captions.entries.size() + 1) / 2; ++row) {
        nk_layout_row_begin(context, NK_DYNAMIC, wormedit::ui::metrics::control_default, 2);
        for (std::size_t column = 0; column < 2; ++column) {
            const auto index = row * 2 + column;
            if (index >= view->timing_lane_captions.entries.size()) continue;
            const auto& descriptor = view->timing_lane_captions.entries[index];
            const auto lane = static_cast<std::uint32_t>(descriptor.id);
            const auto bit = static_cast<std::uint16_t>(1U << lane);
            const auto visible = (view->timing_lane_visibility_mask & bit) != 0;
            const auto editing_lane = timing_view->stage_active &&
                                      static_cast<std::size_t>(timing_view->stage_lane) == lane;
            char label[16]{};
            (void)snprintf(label, sizeof(label), "%s: %s", descriptor.label.data(), visible ? "On" : "Off");
            nk_layout_row_push(context, wormedit::ui::chrome::property_label_ratio);
            const auto disabled = !view->scene_available || (editing_lane && visible);
            const auto clicked = wormedit::ui::chrome::Button{.label = label, .enabled = !disabled}.render(context);
            if (clicked && compose.kind == WORM_UI_COMPOSE_ACTION_NONE) {
                compose.recipe.timing_lane = descriptor.id;
                compose.kind = WORM_UI_COMPOSE_ACTION_TOGGLE_TIMING_LANE_VISIBILITY;
            }
        }
        nk_layout_row_end(context);
    }

}

static void render_metronome_controls(nk_context* context, const wormedit::ui::workspace_view_t& view,
                                      wormedit::ui::timing_settings_action_t& settings) {
    constexpr auto row = wormedit::ui::metrics::control_default;
    nk_layout_row_dynamic(context, row, 1);
    nk_bool enabled = view.transport_metronome_enabled;
    if (!view.transport_metronome_available) nk_widget_disable_begin(context);
    if (wormedit::ui::chrome::checkbox_label(context, "Metronome", &enabled)) {
        settings.change_enable = true;
        settings.enabled = enabled;
    }
    nk_layout_row_dynamic(context, row, 3);
    nk_labelf(context, NK_TEXT_LEFT, "Volume: %u%%", view.metronome_volume);
    if (wormedit::ui::chrome::button_label(context, "Lower volume")) {
        settings.change_volume = true;
        settings.volume = view.metronome_volume > 5 ? view.metronome_volume - 5 : 0;
    }
    if (wormedit::ui::chrome::button_label(context, "Raise volume")) {
        settings.change_volume = true;
        settings.volume = view.metronome_volume < 95 ? view.metronome_volume + 5 : 100;
    }
    const auto count_in_label = nk_widget_bounds(context);
    nk_labelf(context, NK_TEXT_LEFT, "Count-in: %u", view.metronome_count_in);
    if (wormedit::ui::nuklear::tooltip::hovered(context, count_in_label))
        wormedit::ui::nuklear::tooltip::text(context,
            "The count-in applies on the next start. Clicks before audio frame zero are omitted, "
            "so a chart with no preroll can have no count-in clicks.");
    if (wormedit::ui::chrome::button_label(context, "Less count-in")) {
        settings.change_count_in = true;
        settings.count_in = view.metronome_count_in ? view.metronome_count_in - 1 : 0;
    }
    if (wormedit::ui::chrome::button_label(context, "More count-in")) {
        settings.change_count_in = true;
        settings.count_in = view.metronome_count_in < 4 ? view.metronome_count_in + 1 : 4;
    }
    if (!view.transport_metronome_available) nk_widget_disable_end(context);
}

static void render_bpm_speed_control(nk_context* context, const wormedit::ui::workspace_view_t& view,
                                     std::string& menu_command) {
    constexpr const char* command_id = "timing.normalize_bpm_speed";
    const auto* command = view.find_menu_command(command_id);
    const auto enabled = command && command->enabled;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    const auto bounds = nk_widget_bounds(context);
    nk_bool normalized = command && command->checked;
    if (!enabled) nk_widget_disable_begin(context);
    if (wormedit::ui::chrome::checkbox_label(context, "Normalize BPM speed", &normalized))
        menu_command = command_id;
    if (!enabled) nk_widget_disable_end(context);
    if (wormedit::ui::nuklear::tooltip::hovered(context, bounds))
        wormedit::ui::nuklear::tooltip::text(context,
            "Notes keep the scroll speed of the first BPM through every BPM change, in the preview and in "
            "exports. Your SV events and recipes still apply on top, and the SV lane does not change.");
}

void worm_ui_nuklear_render_timing_settings_panel(nk_context* context,
    const wormedit::ui::workspace_view_t& view, wormedit::ui::timing_settings_action_t& settings,
    wormedit::ui::compose_request_t& compose, std::string& menu_command) {
    namespace chrome = wormedit::ui::chrome;
    if (!context || !view.timing_settings_visible) return;
    static chrome::Dialog dialog;
    if (chrome::dialog_begin(dialog, context, "Timing Settings", "Timing Settings",
                             {.modal = false, .closable = true, .width = 420.0f})) {
        render_metronome_controls(context, view, settings);
        render_bpm_speed_control(context, view, menu_command);
        render_timing_lane_visibility(context, view, compose);
    }
    if (chrome::dialog_end(dialog, context) == chrome::DialogResult::cancel)
        settings.close = true;
}
