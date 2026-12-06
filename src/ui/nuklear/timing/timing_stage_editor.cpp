#include "ui/nuklear/timing/timing_stage_editor.h"
#include "ui/frontend/timing_preview.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/timing/timing_state.h"

#include "wormedit/nuklear_config.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <tuple>
#include <utility>

static auto& state = worm_ui_nuklear_timing_state();

static auto valid_timing_view_header(const wormedit::ui::timing_view_t& view) -> bool {
    return std::isfinite(view.viewport_width_pixels) && view.viewport_width_pixels > 0.0 &&
        std::isfinite(view.viewport_height_pixels) && view.viewport_height_pixels > 0.0 &&
        (!view.scene_available ||
         (bool(view.chart_id) && view.document_revision != 0 && view.total_rows != 0));
}

static auto valid_speed_marker(const wormedit::ui::timing_view_t& view,
                               const wormedit::ui::timing_speed_view_t& speed) -> bool {
    return std::isfinite(speed.marker_y_pixels) && speed.marker_y_pixels >= 0.0 &&
        speed.marker_y_pixels <= view.viewport_height_pixels &&
        std::isfinite(speed.marker_left_fraction) &&
        std::isfinite(speed.marker_right_fraction) && speed.marker_left_fraction >= 0.0 &&
        speed.marker_right_fraction > speed.marker_left_fraction &&
        speed.marker_right_fraction <= 1.0 && std::isfinite(speed.affected_begin_y_pixels) &&
        std::isfinite(speed.affected_end_y_pixels) &&
        speed.affected_begin_y_pixels >= 0.0 &&
        speed.affected_end_y_pixels >= speed.affected_begin_y_pixels &&
        speed.affected_end_y_pixels <= view.viewport_height_pixels &&
        std::isfinite(speed.multiplier) && speed.multiplier >= 0.0 &&
        std::isfinite(speed.transition_duration) && speed.transition_duration >= 0.0;
}

static auto valid_timing_markers(const wormedit::ui::timing_view_t& view) -> bool {
    for (size_t index = 0; index < view.markers.size(); ++index) {
        const auto& marker = view.markers[index];
        if (!std::isfinite(marker.marker_y_pixels) || marker.marker_y_pixels < 0.0 ||
            marker.marker_y_pixels > view.viewport_height_pixels ||
            !std::isfinite(marker.marker_left_fraction) ||
            !std::isfinite(marker.marker_right_fraction) || marker.marker_left_fraction < 0.0 ||
            marker.marker_right_fraction <= marker.marker_left_fraction ||
            marker.marker_right_fraction > 1.0 || marker.lane < wormedit::timing_lane_kind_t::bpm ||
            marker.lane > wormedit::timing_lane_kind_t::sample_set) return false;
    }
    return true;
}

static auto valid_timing_grid(const wormedit::ui::timing_view_t& view) -> bool {
    for (size_t index = 0; index < view.grid_lines.size(); ++index) {
        const auto& line = view.grid_lines[index];
        if (!std::isfinite(line.y_pixels) || line.y_pixels < 0.0 ||
            line.y_pixels > view.viewport_height_pixels || line.kind > wormedit::editor_grid_line_kind_t::measure || line.emphasis > wormedit::editor_grid_emphasis_t::strongest)
            return false;
    }
    return true;
}

static auto valid_timing_stage(const wormedit::ui::timing_view_t& view) -> bool {
    if (!view.stage_active) return true;
    return std::isfinite(view.stage_marker_y_pixels) && view.stage_marker_y_pixels >= 0.0 &&
        view.stage_marker_y_pixels <= view.viewport_height_pixels &&
        view.stage_lane >= wormedit::timing_lane_kind_t::bpm &&
        view.stage_lane <= wormedit::timing_lane_kind_t::sample_set &&
        view.stage_pause_unit >= wormedit::pause_unit_t::seconds &&
        view.stage_pause_unit <= wormedit::pause_unit_t::beats &&
        std::isfinite(view.stage_value) && std::isfinite(view.stage_secondary_value);
}

int worm_ui_nuklear_timing_view_valid(const wormedit::ui::timing_view_t* view) {
    if (!view || !valid_timing_view_header(*view) || !valid_timing_grid(*view) ||
        !valid_timing_stage(*view) ||
        !valid_timing_markers(*view)) return 0;
    for (size_t index = 0; index < view->speeds.size(); ++index)
        if (!valid_speed_marker(*view, view->speeds[index])) return 0;
    return 1;
}

static void set_timing_action(wormedit::ui::timing_edit_request_t* action, const wormedit::ui::timing_view_t* view,
                              wormedit::ui::timing_stage_action_t kind, double primary = 0.0,
                              double secondary = 0.0, bool transition_is_seconds = false) {
    if (!action || !view) {
        return;
    }
    action->stage_action = kind;
    action->chart_id.value = view->chart_id.value;
    action->document_revision = view->document_revision;
    action->object_id.value = view->stage_existing_object_id.value;
    action->lane = view->stage_lane;
    action->value = primary;
    action->secondary_value = secondary;
    action->transition_is_seconds = transition_is_seconds;
    action->toggle_primary = view->stage_toggle_primary;
    action->pause_unit = view->stage_pause_unit;
}

static void copy_timing_text(char* destination, size_t capacity, const char* source) {
    if (!destination || capacity == 0) {
        return;
    }
    const auto length = source ? std::min(strlen(source), capacity - 1) : 0;
    if (length != 0) {
        std::memcpy(destination, source, length);
    }
    destination[length] = '\0';
}

static void copy_timing_form_to_action(wormedit::ui::timing_edit_request_t* action) {
    if (!action) {
        return;
    }
    action->bpm_decimal_text = state.bpm_decimal.data();
    action->bpm_decimal_edited = state.bpm_decimal_edited;
    action->primary_numerator_text = state.primary_numerator.data();
    action->primary_denominator_text = state.primary_denominator.data();
    action->secondary_numerator_text = state.secondary_numerator.data();
    action->secondary_denominator_text = state.secondary_denominator.data();
}


static void synchronize_timing_stage_editor(const wormedit::ui::timing_view_t* view) {
    if (!view->stage_active) {
        state.stage_buffers_active = false;
    } else if (!state.stage_buffers_active || state.stage_buffers_chart != view->chart_id.value ||
               state.stage_buffers_revision != view->document_revision ||
               state.stage_buffers_object != view->stage_existing_object_id.value ||
               state.stage_buffers_lane != view->stage_lane ||
               state.stage_buffers_y != view->stage_marker_y_pixels) {
        copy_timing_text(state.bpm_decimal.data(), state.bpm_decimal.size(),
                         view->stage_primary_decimal_text.c_str());
        copy_timing_text(state.primary_numerator.data(), state.primary_numerator.size(),
                         view->stage_primary_numerator_text.c_str());
        copy_timing_text(state.primary_denominator.data(), state.primary_denominator.size(),
                         view->stage_primary_denominator_text.c_str());
        copy_timing_text(state.secondary_numerator.data(), state.secondary_numerator.size(),
                         view->stage_secondary_numerator_text.c_str());
        copy_timing_text(state.secondary_denominator.data(), state.secondary_denominator.size(),
                         view->stage_secondary_denominator_text.c_str());
        copy_timing_text(state.view_primary_numerator.data(), state.view_primary_numerator.size(),
                         view->stage_primary_numerator_text.c_str());
        copy_timing_text(state.view_primary_denominator.data(),
                         state.view_primary_denominator.size(),
                         view->stage_primary_denominator_text.c_str());
        state.bpm_decimal_edited = false;
        state.bpm_advanced_fraction = false;
        state.stage_buffers_active = true;
        state.stage_buffers_chart = view->chart_id.value;
        state.stage_buffers_revision = view->document_revision;
        state.stage_buffers_object = view->stage_existing_object_id.value;
        state.stage_buffers_lane = view->stage_lane;
        state.stage_buffers_y = view->stage_marker_y_pixels;
    }
    if (view->stage_active &&
        (strcmp(state.view_primary_numerator.data(), view->stage_primary_numerator_text.c_str()) != 0 ||
         strcmp(state.view_primary_denominator.data(), view->stage_primary_denominator_text.c_str()) !=
             0)) {
        copy_timing_text(state.bpm_decimal.data(), state.bpm_decimal.size(),
                         view->stage_primary_decimal_text.c_str());
        copy_timing_text(state.primary_numerator.data(), state.primary_numerator.size(),
                         view->stage_primary_numerator_text.c_str());
        copy_timing_text(state.primary_denominator.data(), state.primary_denominator.size(),
                         view->stage_primary_denominator_text.c_str());
        copy_timing_text(state.view_primary_numerator.data(), state.view_primary_numerator.size(),
                         view->stage_primary_numerator_text.c_str());
        copy_timing_text(state.view_primary_denominator.data(),
                         state.view_primary_denominator.size(),
                         view->stage_primary_denominator_text.c_str());
        state.bpm_decimal_edited = false;
    }
}

struct TimingStageEditor {
    nk_context* context;
    const wormedit::ui::timing_view_t* view;
    wormedit::ui::timing_edit_request_t* action;
    nk_bool seconds;
    nk_bool toggle_primary;
    bool changed{};
    int bpm_step{};
};

static auto timing_stage_pause_label(wormedit::pause_unit_t unit) -> const char* {
    switch (unit) {
    case wormedit::pause_unit_t::seconds: return "seconds";
    case wormedit::pause_unit_t::milliseconds: return "milliseconds";
    case wormedit::pause_unit_t::bms_stop_ticks: return "BMS STOP ticks";
    case wormedit::pause_unit_t::beats: return "beats";
    }
    return "seconds";
}

static auto timing_stage_primary_label(wormedit::timing_lane_kind_t lane) -> const char* {
    switch (lane) {
    case wormedit::timing_lane_kind_t::bpm: return "BPM";
    case wormedit::timing_lane_kind_t::scroll: return "Scroll multiplier";
    case wormedit::timing_lane_kind_t::speed: return "SPEEDS multiplier";
    case wormedit::timing_lane_kind_t::stop:
    case wormedit::timing_lane_kind_t::delay: return "Duration";
    case wormedit::timing_lane_kind_t::volume: return "Volume (%)";
    case wormedit::timing_lane_kind_t::sample_set: return "Sample set (0 Auto, 1 Normal, 2 Soft, 3 Drum)";
    case wormedit::timing_lane_kind_t::anchor: return "Source sample frame";
    default: return "Value";
    }
}

static void render_stage_title(const TimingStageEditor& editor) {
    const auto& view = *editor.view;
    char title[64]{};
    if (bool(view.stage_existing_object_id))
        std::snprintf(title, sizeof(title), "Editing timing event #%llu",
                      static_cast<unsigned long long>(view.stage_existing_object_id.value));
    else std::snprintf(title, sizeof(title), "New timing event");
    wormedit::ui::chrome::panel_header(editor.context, title);
    if (!bool(view.stage_existing_object_id)) {
        nk_layout_row_dynamic(editor.context, wormedit::ui::metrics::row_text, 1);
        wormedit::ui::chrome::caption(editor.context, "Confirm to write it to the chart.",
            wormedit::ui::chrome::color(wormedit::ui::theme::UiColor::text_muted));
    }
}

static void render_stage_kiai(TimingStageEditor& editor) {
    nk_layout_row_dynamic(editor.context, wormedit::ui::metrics::control_compact, 1);
    editor.changed |= wormedit::ui::chrome::checkbox_label(editor.context, "Kiai enabled",
                                        &editor.toggle_primary) != 0;
}

static void render_stage_anchor(TimingStageEditor& editor) {
    auto* context = editor.context;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, "Exact source sample frame", NK_TEXT_LEFT);
    nk_layout_row_begin(context, NK_DYNAMIC, 28, 2);
    nk_layout_row_push(context, 0.38f);
    nk_label(context, timing_stage_primary_label(editor.view->stage_lane), NK_TEXT_LEFT);
    nk_layout_row_push(context, 0.62f);
    editor.changed |= wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.primary_numerator.data(), state.primary_numerator.size(), nk_filter_decimal) != 0;
    nk_layout_row_end(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    editor.changed |= wormedit::ui::chrome::checkbox_label(context, "Lock anchor", &editor.toggle_primary) != 0;
}

static void render_bpm_fraction(TimingStageEditor& editor) {
    auto* context = editor.context;
    if (!state.bpm_advanced_fraction) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_labelf(context, NK_TEXT_LEFT, "Exact value: %s / %s",
                  state.primary_numerator.data(), state.primary_denominator.data());
        return;
    }
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, "Exact BPM", NK_TEXT_LEFT);
    nk_layout_row_begin(context, NK_DYNAMIC, 28, 3);
    nk_layout_row_push(context, 0.46f);
    const auto numerator_changed = wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.primary_numerator.data(), state.primary_numerator.size(), nk_filter_float) != 0;
    nk_layout_row_push(context, 0.08f);
    nk_label(context, "/", NK_TEXT_CENTERED);
    nk_layout_row_push(context, 0.46f);
    const auto denominator_changed = wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.primary_denominator.data(), state.primary_denominator.size(), nk_filter_decimal) != 0;
    nk_layout_row_end(context);
    if (numerator_changed || denominator_changed) {
        state.bpm_decimal_edited = false;
        editor.changed = true;
    }
}

static void render_stage_bpm(TimingStageEditor& editor) {
    auto* context = editor.context;
    const auto& view = *editor.view;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, view.stage_primary_decimal_exact ? "Decimal BPM (exact)"
                                                       : "Decimal BPM (approximate; fraction retained)",
             NK_TEXT_LEFT);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    const auto decimal_changed = wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.bpm_decimal.data(), state.bpm_decimal.size(), nk_filter_float) != 0;
    nk_layout_row_begin(context, NK_DYNAMIC, wormedit::ui::metrics::control_default, 2);
    nk_layout_row_push(context, 0.50f);
    if (wormedit::ui::chrome::button_label(context, "-1")) editor.bpm_step = -1;
    nk_layout_row_push(context, 0.50f);
    if (wormedit::ui::chrome::button_label(context, "+1")) editor.bpm_step = 1;
    nk_layout_row_end(context);
    if (decimal_changed) {
        state.bpm_decimal_edited = true;
        editor.changed = true;
    }
    editor.changed = editor.changed || editor.bpm_step != 0;
    nk_bool advanced = state.bpm_advanced_fraction ? 1 : 0;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    if (wormedit::ui::chrome::checkbox_label(context, "Advanced exact fraction", &advanced) != 0)
        state.bpm_advanced_fraction = advanced != 0;
    render_bpm_fraction(editor);
}

static void render_stage_rational_primary(TimingStageEditor& editor) {
    auto* context = editor.context;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_labelf(context, NK_TEXT_LEFT, "%s (numerator / denominator)",
              timing_stage_primary_label(editor.view->stage_lane));
    nk_layout_row_begin(context, NK_DYNAMIC, 28, 3);
    nk_layout_row_push(context, 0.46f);
    editor.changed |= wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.primary_numerator.data(), state.primary_numerator.size(), nk_filter_float) != 0;
    nk_layout_row_push(context, 0.08f);
    nk_label(context, "/", NK_TEXT_CENTERED);
    nk_layout_row_push(context, 0.46f);
    editor.changed |= wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.primary_denominator.data(), state.primary_denominator.size(), nk_filter_decimal) != 0;
    nk_layout_row_end(context);
}

static void render_stage_primary(TimingStageEditor& editor) {
    const auto lane = editor.view->stage_lane;
    if (lane == wormedit::timing_lane_kind_t::kiai) render_stage_kiai(editor);
    else if (lane == wormedit::timing_lane_kind_t::anchor) render_stage_anchor(editor);
    else if (lane == wormedit::timing_lane_kind_t::bpm) render_stage_bpm(editor);
    else render_stage_rational_primary(editor);
}

static void render_stage_secondary(TimingStageEditor& editor) {
    const auto& view = *editor.view;
    auto* context = editor.context;
    if (view.stage_lane == wormedit::timing_lane_kind_t::speed) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_label(context, "Transition", NK_TEXT_LEFT);
        nk_layout_row_begin(context, NK_DYNAMIC, 28, 3);
        nk_layout_row_push(context, 0.46f);
        editor.changed |= wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
            state.secondary_numerator.data(), state.secondary_numerator.size(),
            nk_filter_decimal) != 0;
        nk_layout_row_push(context, 0.08f);
        nk_label(context, "/", NK_TEXT_CENTERED);
        nk_layout_row_push(context, 0.46f);
        editor.changed |= wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
            state.secondary_denominator.data(), state.secondary_denominator.size(),
            nk_filter_decimal) != 0;
        nk_layout_row_end(context);
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        editor.changed |= wormedit::ui::chrome::checkbox_label(context, "Seconds", &editor.seconds) != 0;
    } else if (view.stage_lane == wormedit::timing_lane_kind_t::warp) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_label(context, bool(view.stage_existing_object_id) ? "Length in exact chart rows"
                                                              : "Length in current grid steps",
                 NK_TEXT_LEFT);
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
        editor.changed |= wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
            state.secondary_numerator.data(), state.secondary_numerator.size(),
            nk_filter_decimal) != 0;
    } else if (view.stage_lane == wormedit::timing_lane_kind_t::stop ||
               view.stage_lane == wormedit::timing_lane_kind_t::delay) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_labelf(context, NK_TEXT_LEFT, "Pause duration uses its authored unit: %s.",
                  timing_stage_pause_label(view.stage_pause_unit));
    }
}

static void update_stage_action_fields(TimingStageEditor& editor) {
    auto* action = editor.action;
    if (!action || action->stage_action == wormedit::ui::timing_stage_action_t::none) return;
    action->transition_is_seconds = editor.seconds != 0;
    action->toggle_primary = editor.toggle_primary != 0;
    copy_timing_form_to_action(action);
    action->bpm_step = editor.bpm_step;
}

static void commit_stage_action(TimingStageEditor& editor, wormedit::ui::timing_stage_action_t kind) {
    set_timing_action(editor.action, editor.view, kind, editor.view->stage_value,
                      editor.view->stage_secondary_value, editor.seconds != 0);
    copy_timing_form_to_action(editor.action);
}

static auto has_stage_anchoring(const wormedit::ui::timing_view_t& view) -> bool {
    using wormedit::timing_lane_kind_t;
    return view.stage_lane == timing_lane_kind_t::bpm || view.stage_lane == timing_lane_kind_t::stop ||
        view.stage_lane == timing_lane_kind_t::delay || view.stage_lane == timing_lane_kind_t::warp;
}

static auto anchoring_checkbox(nk_context* context, const char* label, const char* tooltip, nk_bool* value)
    -> bool {
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    const auto bounds = nk_widget_bounds(context);
    const bool changed = wormedit::ui::chrome::checkbox_label(context, label, value);
    if (wormedit::ui::nuklear::tooltip::hovered(context, bounds))
        wormedit::ui::nuklear::tooltip::text(context, tooltip);
    return changed;
}

static void render_stage_anchoring(TimingStageEditor& editor) {
    const auto& view = *editor.view;
    if (!has_stage_anchoring(view)) return;
    auto settings = view.stage_anchoring;
    nk_bool keep_audio = settings.positions == wormedit::timing_position_policy_t::audio;
    bool changed = anchoring_checkbox(editor.context, "Keep audio times",
        "Notes, BGM, later BPM changes and stops, SV, kiai and other timed objects keep their "
        "time in the song and move to new beats. Off: everything keeps its beat. Beat-anchored "
        "bookmarks and sections always keep their beat.", &keep_audio);
    settings.positions = keep_audio ? wormedit::timing_position_policy_t::audio : wormedit::timing_position_policy_t::musical;
    if (keep_audio) {
        nk_bool quantize = settings.allow_quantization;
        changed = anchoring_checkbox(editor.context, "Allow quantization",
            "Snap objects whose kept time falls between grid rows to the nearest row. "
            "Without it, an edit that needs rounding is rejected.", &quantize) || changed;
        settings.allow_quantization = quantize != 0;
        nk_layout_row_dynamic(editor.context, wormedit::ui::metrics::row_text, 1);
        nk_labelf(editor.context, NK_TEXT_LEFT, "%zu objects move, %zu need rounding",
            view.stage_moved_objects, view.stage_rounded_positions);
    }
    if (changed && editor.action) {
        set_timing_action(editor.action, &view, wormedit::ui::timing_stage_action_t::update);
        editor.action->anchoring = settings;
    }
}

static void render_stage_actions(TimingStageEditor& editor) {
    auto* context = editor.context;
    auto* action = editor.action;
    const auto& view = *editor.view;
    if (!view.stage_status_text.empty()) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_label(context, view.stage_status_text.c_str(), NK_TEXT_LEFT);
    }
    nk_layout_row_begin(context, NK_DYNAMIC, 28, 2);
    nk_layout_row_push(context, 0.50f);
    const auto confirm = wormedit::ui::chrome::button_label(context,
        bool(view.stage_existing_object_id) ? "Apply timing edit" : "Confirm event");
    nk_layout_row_push(context, 0.50f);
    const auto cancel = wormedit::ui::chrome::button_label(context, "Cancel");
    bool remove = false;
    nk_layout_row_end(context);
    if (bool(view.stage_existing_object_id)) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
        remove = wormedit::ui::chrome::button_label(context, "Delete event");
    }
    if (action && action->stage_action == wormedit::ui::timing_stage_action_t::none && editor.changed)
        set_timing_action(action, &view, wormedit::ui::timing_stage_action_t::update, view.stage_value,
                          view.stage_secondary_value, editor.seconds != 0);
    update_stage_action_fields(editor);
    if (remove) commit_stage_action(editor, wormedit::ui::timing_stage_action_t::remove);
    else if (cancel) commit_stage_action(editor, wormedit::ui::timing_stage_action_t::cancel);
    else if (confirm) commit_stage_action(editor, wormedit::ui::timing_stage_action_t::confirm);
    if (action && action->stage_action != wormedit::ui::timing_stage_action_t::none)
        action->toggle_primary = editor.toggle_primary != 0;
}

static void render_active_timing_stage(nk_context* context, const wormedit::ui::timing_view_t* view,
                                       wormedit::ui::timing_edit_request_t* action) {
    TimingStageEditor editor{context, view, action,
        view->stage_transition_is_seconds ? 1 : 0,
        view->stage_toggle_primary ? 1 : 0};
    render_stage_title(editor);
    render_stage_primary(editor);
    render_stage_secondary(editor);
    render_stage_anchoring(editor);
    render_stage_actions(editor);
}

void worm_ui_nuklear_render_timing_stage_editor(struct nk_context* context,
                                                const wormedit::ui::timing_view_t* view,
                                                wormedit::ui::timing_edit_request_t* action) {
    if (!context || !view || !action) return;
    synchronize_timing_stage_editor(view);
    if (view->stage_active) render_active_timing_stage(context, view, action);
}

void worm_ui_nuklear_render_timing_anchoring(nk_context* context,
    const wormedit::ui::timing_view_t& view, wormedit::ui::timing_edit_request_t& action) {
    TimingStageEditor editor{context, &view, &action, 0, 0};
    render_stage_anchoring(editor);
}

auto worm_ui_nuklear_timing_anchoring_height(const nk_context* context, const wormedit::ui::timing_view_t& view)
    -> float {
    if (!has_stage_anchoring(view)) return 0.0f;
    const auto spacing = context->style.window.spacing.y;
    const auto checkbox = wormedit::ui::metrics::control_compact + spacing;
    if (view.stage_anchoring.positions != wormedit::timing_position_policy_t::audio) return checkbox;
    return 2.0f * checkbox + wormedit::ui::metrics::row_text + spacing;
}
