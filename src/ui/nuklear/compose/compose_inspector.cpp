#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/field/rect.h"
#include "ui/nuklear/compose/compose_menu_command.h"
#include "ui/nuklear/compose/compose_inspector.h"
#include "ui/nuklear/compose/compose_toolbar.h"
#include "ui/nuklear/audio/meter_state.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/ui_metrics.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/chrome/context_menu.h"
#include "ui/nuklear/compose/compose_panel_internal.h"
#include "ui/nuklear/compose/compose_resources.h"
#include "ui/nuklear/timing/timing_stage_editor.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ranges>
#include <string>
#include <vector>

static void render_initial_bpm_control(const ComposeInspectorContext& inspector) {
    auto* context = inspector.context;
    const auto* timing_view = inspector.timing_view;
    auto* action = inspector.action;
    nk_layout_row_begin(context, NK_DYNAMIC, wormedit::ui::metrics::control_default, 2);
    nk_layout_row_push(context, wormedit::ui::chrome::property_label_ratio);
    if (timing_view->initial_bpm_present && std::isfinite(timing_view->initial_bpm_value))
        nk_labelf(context, NK_TEXT_LEFT, "BPM: %.6g", timing_view->initial_bpm_value);
    else
        nk_label(context, "BPM: unset", NK_TEXT_LEFT);
    nk_layout_row_push(context, 1.0f - wormedit::ui::chrome::property_label_ratio);
    const auto can_edit_initial_bpm = timing_view->initial_bpm_editable &&
        action->timing.stage_action == wormedit::ui::timing_stage_action_t::none;
    if (!can_edit_initial_bpm) nk_widget_disable_begin(context);
    const auto clicked = wormedit::ui::chrome::Button{"Set BPM", wormedit::ui::chrome::ButtonKind::secondary,
        nullptr, can_edit_initial_bpm}.render(context);
    if (!can_edit_initial_bpm) nk_widget_disable_end(context);
    nk_layout_row_end(context);
    if (clicked && can_edit_initial_bpm) {
        action->timing.stage_action = wormedit::ui::timing_stage_action_t::begin;
        action->timing.chart_id.value = timing_view->chart_id.value;
        action->timing.document_revision = timing_view->document_revision;
        action->timing.lane = wormedit::timing_lane_kind_t::bpm;
        action->timing.object_id.value = timing_view->initial_bpm_event_id.value;
        action->timing.has_target_y = !timing_view->initial_bpm_event_id;
        action->timing.target = wormedit::ui::timing_target_t{.screen_y = 0.0, .viewport_height_pixels = 1.0,
            .document_begin_fraction = 0.0, .document_end_fraction = 1.0, .downscroll = false};
    }
}

// Lets the layout at the cursor switch between profiles with the same lane count.
static void render_lane_profile_section(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    auto* action = inspector.action;
    if (view->lane_profile_names.size() == 0) return;
    if (!wormedit::ui::chrome::section_push(context, NK_TREE_TAB, "Lane profile", NK_MAXIMIZED, true)) return;
    static std::vector<const char*> names;
    const auto selecting_initial = view->lane_profile_current < 0;
    const auto offset = selecting_initial ? std::size_t{1} : std::size_t{0};
    const auto count = view->lane_profile_names.size();
    names.resize(count + offset);
    if (selecting_initial) names[0] = "Choose a lane profile...";
    for (std::size_t index = 0; index < view->lane_profile_names.size(); ++index)
        if (index < count) names[index + offset] = view->lane_profile_names[index].c_str();
    const int current = selecting_initial ? 0 : view->lane_profile_current;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    const int selected = wormedit::ui::chrome::safe_combo(
        context, names.data(), static_cast<int>(count + offset), current, 24,
        nk_vec2(220.0f, 120.0f));
    if (selected != current && (!selecting_initial || selected > 0) &&
        action->compose.kind == WORM_UI_COMPOSE_ACTION_NONE) {
        action->compose.kind = WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE;
        action->compose.chart.lane_profile_index = static_cast<uint32_t>(
            selected - (selecting_initial ? 1 : 0));
        action->stamp.chart_id.value = view->chart_id.value;
        action->stamp.document_revision = view->document_revision;
    }
    wormedit::ui::chrome::section_pop(context);
}

static void render_lane_layout_editor(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    auto* action = inspector.action;
    if (!wormedit::ui::chrome::section_push(context, NK_TREE_TAB, "Lane layout segment", NK_MAXIMIZED, true)) return;
    if (!view->lane_layout_edit_available) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_primary, 1);
        nk_label_wrap(context, "Layout changes are unavailable at a virtual-only cursor measure.");
        wormedit::ui::chrome::section_pop(context);
        return;
    }
    if (view->lane_layout_profile_names.size() == 0) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_primary, 1);
        nk_label_wrap(context, "No built-in layout profiles are available for this chart family.");
        wormedit::ui::chrome::section_pop(context);
        return;
    }
    struct selection_state_t {
        std::uint64_t chart{};
        std::uint64_t revision{};
        std::uint32_t measure{};
        int selected{};
    };
    static selection_state_t selection;
    if (selection.chart != view->chart_id.value || selection.revision != view->document_revision ||
        selection.measure != view->lane_layout_edit_measure_number) {
        selection.chart = view->chart_id.value;
        selection.revision = view->document_revision;
        selection.measure = view->lane_layout_edit_measure_number;
        selection.selected = std::max<int>(view->lane_layout_profile_current, 0);
    }
    static std::vector<const char*> names;
    names.resize(view->lane_layout_profile_names.size());
    for (std::size_t index = 0; index < view->lane_layout_profile_names.size(); ++index)
        names[index] = view->lane_layout_profile_names[index].c_str();
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    nk_labelf(context, NK_TEXT_LEFT, "Measure %u · %s", view->lane_layout_edit_measure_number,
              view->lane_layout_edit_is_update ? "Update existing segment" : "Insert new segment");
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    selection.selected = std::clamp(selection.selected, 0,
                                    static_cast<int>(view->lane_layout_profile_names.size()) - 1);
    selection.selected = wormedit::ui::chrome::safe_combo(
        context, names.data(), static_cast<int>(view->lane_layout_profile_names.size()),
        selection.selected, 24, nk_vec2(220.0f, 180.0f));
    char button[64]{};
    (void)snprintf(button, sizeof(button), "%s layout at measure %u",
                   view->lane_layout_edit_is_update ? "Update" : "Insert",
                   view->lane_layout_edit_measure_number);
    const auto disabled = action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE;
    if (disabled) nk_widget_disable_begin(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_primary, 1);
    const auto clicked = wormedit::ui::chrome::Button{button, wormedit::ui::chrome::ButtonKind::primary,
        nullptr, !disabled}.render(context);
    if (disabled) nk_widget_disable_end(context);
    if (clicked && !disabled) {
        action->compose.kind = WORM_UI_COMPOSE_ACTION_APPLY_LANE_LAYOUT_PROFILE;
        action->stamp.chart_id.value = view->chart_id.value;
        action->stamp.document_revision = view->document_revision;
        action->compose.measure.number = view->lane_layout_edit_measure_number;
        action->compose.chart.lane_layout_profile_id = view->lane_layout_profile_ids[static_cast<std::size_t>(selection.selected)];
    }
    wormedit::ui::chrome::section_pop(context);
}

// A button outside any card, spanning exactly the edges the cards around it use: they extend
// card_overhang past the content on the left and end flush with it on the right.
static auto render_card_wide_button(nk_context* context, const char* label) -> bool {
    namespace metrics = wormedit::ui::metrics;
    const float width = context->current->layout->bounds.w;
    // The same 1px measuring row a tight card pushes, so the gap above equals the gap between cards.
    nk_layout_row_dynamic(context, 1.0f, 1);
    nk_spacing(context, 1);
    nk_layout_space_begin(context, NK_STATIC, metrics::control_default, 1);
    nk_layout_space_push(context, nk_rect(-metrics::card_overhang, 0.0f,
                                          width + metrics::card_overhang, metrics::control_default));
    const auto clicked = wormedit::ui::chrome::Button{label}.render(context);
    nk_layout_space_end(context);
    return clicked;
}

void render_compose_timing_inspector(const ComposeInspectorContext& inspector) {
    render_lane_layout_editor(inspector);
    render_lane_profile_section(inspector);
    if (wormedit::ui::chrome::section_push(inspector.context, NK_TREE_TAB, "Timing", NK_MAXIMIZED, true)) {
        namespace chrome = wormedit::ui::chrome;
        const ComposeToolbarContext toolbar{inspector.context, inspector.view, inspector.action};
        // Cards sit directly under the Timing header and each other, so they ask for the tight gap.
        if (chrome::section_push(inspector.context, NK_TREE_NODE, "Tempo", NK_MAXIMIZED, true)) {
            render_initial_bpm_control(inspector);
            render_compose_inspector_snap_control(toolbar);
            chrome::section_pop(inspector.context);
        }
        // The event being edited is a card beside Tempo, not a third level inside it.
        if (!state.inline_timing.inline_timing_open && inspector.timing_view->stage_active &&
            inspector.action->timing.stage_action == wormedit::ui::timing_stage_action_t::none &&
            chrome::section_push(inspector.context, NK_TREE_NODE, "Timing event", NK_MAXIMIZED, true)) {
            worm_ui_nuklear_render_timing_stage_editor(inspector.context, inspector.timing_view,
                                                       &inspector.action->timing);
            chrome::section_pop(inspector.context);
        }
        if (chrome::section_push(inspector.context, NK_TREE_NODE, "Audio offset · seconds", NK_MAXIMIZED, true)) {
            render_compose_inspector_offset_controls(toolbar);
            chrome::section_pop(inspector.context);
        } else if (state.inline_offset.inline_offset_open && state.inline_offset.inline_offset_in_inspector) {
            worm_ui_nuklear_cancel_inline_offset(state);
            nk_edit_unfocus(inspector.context);
        }
        if (render_card_wide_button(inspector.context, "Timing settings…"))
            inspector.action->timing_settings.toggle = true;
        wormedit::ui::chrome::section_pop(inspector.context);
    } else if (state.inline_offset.inline_offset_open && state.inline_offset.inline_offset_in_inspector) {
        worm_ui_nuklear_cancel_inline_offset(state);
        nk_edit_unfocus(inspector.context);
    }
    worm_ui_nuklear_render_compose_resources(inspector.context, inspector.view,
                                             inspector.action, &state);
    if (inspector.view->waveform_analysis_pending) {
        nk_layout_row_dynamic(inspector.context, wormedit::ui::metrics::row_text, 1);
        nk_label(inspector.context, "Building waveform...", NK_TEXT_LEFT);
    }
}

void render_compose_label_search(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    auto* action = inspector.action;
    if (!wormedit::ui::chrome::section_push(context, NK_TREE_TAB, "Find note label", NK_MINIMIZED, true)) return;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD, state.note_label.label_search.data(),
                                         state.note_label.label_search.size(), nk_filter_default);
    const auto disabled = !view->scene_available || state.note_label.label_search[0] == '\0';
    if (disabled) nk_widget_disable_begin(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 3);
    const auto submit = [&](const char* title, WormUiComposeActionKind kind,
                            wormedit::ui::chrome::ButtonKind look = wormedit::ui::chrome::ButtonKind::secondary) {
        if (!wormedit::ui::chrome::Button{title, look, nullptr, !disabled}.render(context) ||
            action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE)
            return;
        action->compose.marker.note_label = state.note_label.label_search.data();
        action->compose.kind = kind;
        action->stamp.chart_id.value = view->chart_id.value;
        action->stamp.document_revision = view->document_revision;
    };
    submit("Select", WORM_UI_COMPOSE_ACTION_SEARCH_NOTE_LABEL, wormedit::ui::chrome::ButtonKind::primary);
    submit("Previous", WORM_UI_COMPOSE_ACTION_SEARCH_PREVIOUS_NOTE_LABEL);
    submit("Next", WORM_UI_COMPOSE_ACTION_SEARCH_NEXT_NOTE_LABEL);
    if (disabled) nk_widget_disable_end(context);
    wormedit::ui::chrome::section_pop(context);
}

// Time signature of the cursor measure: typed numerator and denominator, an Apply button and the
// equal-length signatures the typed one can be written as (3/4 also reads 6/8 and 12/16).
static void render_compose_meter_control(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    auto* action = inspector.action;
    nk_layout_row_begin(context, NK_DYNAMIC, wormedit::ui::metrics::control_default, 5);
    nk_layout_row_push(context, 0.2f);
    nk_label(context, "Meter", NK_TEXT_LEFT);
    nk_layout_row_push(context, 0.2f);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD, state.recipe_editor.meter_numerator.data(),
                                         state.recipe_editor.meter_numerator.size(), nk_filter_decimal);
    nk_layout_row_push(context, 0.06f);
    nk_label(context, "/", NK_TEXT_CENTERED);
    nk_layout_row_push(context, 0.2f);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD, state.recipe_editor.meter_denominator.data(),
                                         state.recipe_editor.meter_denominator.size(), nk_filter_decimal);
    nk_layout_row_push(context, 0.34f);
    const auto apply = wormedit::ui::chrome::Button{"Apply", wormedit::ui::chrome::ButtonKind::primary}.render(context);
    nk_layout_row_end(context);
    const auto suggestions = worm_ui_nuklear_suggest_meters(state.recipe_editor.meter_numerator.data(),
                                                            state.recipe_editor.meter_denominator.data());
    if (suggestions.count != 0) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, static_cast<int>(suggestions.count) + 1);
        nk_label_colored(context, "Same length", NK_TEXT_LEFT,
                         wormedit::ui::chrome::color(wormedit::ui::theme::UiColor::text_muted));
        for (std::size_t index = 0; index < suggestions.count; ++index) {
            const auto& item = suggestions.items[index];
            std::array<char, 16> label{};
            std::snprintf(label.data(), label.size(), "%u/%u", item.numerator, item.denominator);
            if (!wormedit::ui::chrome::Chip{label.data()}.render(context)) continue;
            std::snprintf(state.recipe_editor.meter_numerator.data(), state.recipe_editor.meter_numerator.size(), "%u", item.numerator);
            std::snprintf(state.recipe_editor.meter_denominator.data(), state.recipe_editor.meter_denominator.size(), "%u",
                          item.denominator);
        }
    }
    if (!apply || action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    action->compose.kind = WORM_UI_COMPOSE_ACTION_SET_MEASURE_METER;
    action->stamp.chart_id.value = view->chart_id.value;
    action->stamp.document_revision = view->document_revision;
    action->compose.measure.meter_numerator_text = state.recipe_editor.meter_numerator.data();
    action->compose.measure.meter_denominator_text = state.recipe_editor.meter_denominator.data();
}

// The confirmation belongs to one measure at one document revision; a move or edit closes it.
struct measure_removal_confirmation_t {
    bool open{};
    std::uint64_t measure{};
    std::uint64_t revision{};
};
measure_removal_confirmation_t measure_removal_confirmation;

void render_measure_removal_summary(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    // Wrapped, not clipped: the inspector is narrow and the counts must stay readable.
    char text[160];
    nk_layout_row_dynamic(context, 38, 1);
    std::snprintf(text, sizeof(text), "Deletes %zu notes, %zu BGM and %zu BGA events.",
                  view->measure_removal_deleted_notes, view->measure_removal_deleted_bgm_events,
                  view->measure_removal_deleted_bga_events);
    nk_label_wrap(context, text);
    nk_layout_row_dynamic(context, 56, 1);
    std::snprintf(text, sizeof(text), "Shortens %zu holds and moves %zu timing events to the next measure.",
                  view->measure_removal_shortened_holds, view->measure_removal_moved_positions);
    nk_label_wrap(context, text);
    if (view->measure_removal_blocked) {
        nk_layout_row_dynamic(context, 56, 1);
        nk_label_wrap(context, view->measure_removal_message.c_str());
    }
}

void render_measure_removal_confirmation(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    auto* action = inspector.action;
    auto& confirmation = measure_removal_confirmation;
    if (!confirmation.open) return;
    const auto stale = !view->measure_removal_available ||
                       view->measure_removal_measure_id.value != confirmation.measure ||
                       view->document_revision != confirmation.revision;
    if (stale) {
        confirmation.open = false;
        return;
    }
    nk_layout_row_dynamic(context, 38, 1);
    nk_label_wrap(context, "Remove this measure and its contents?");
    render_measure_removal_summary(inspector);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    const auto blocked = view->measure_removal_blocked;
    if (blocked) nk_widget_disable_begin(context);
    const auto confirmed = wormedit::ui::chrome::button_label(context, "Confirm removal");
    if (blocked) nk_widget_disable_end(context);
    if (wormedit::ui::chrome::button_label(context, "Cancel")) confirmation.open = false;
    if (!confirmed || blocked || action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    confirmation.open = false;
    action->compose.kind = WORM_UI_COMPOSE_ACTION_REMOVE_MEASURE_WITH_CONTENTS;
    action->stamp.chart_id.value = view->chart_id.value;
    action->stamp.document_revision = view->document_revision;
}

// Empty measures are removed at once; a nonempty one first opens the confirmation.
void render_measure_removal_control(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    auto* action = inspector.action;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    if (!wormedit::ui::chrome::Button{"Remove measure", wormedit::ui::chrome::ButtonKind::destructive}.render(context) ||
        action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE)
        return;
    if (view->measure_removal_has_contents) {
        measure_removal_confirmation = {.open = true,
                                        .measure = view->measure_removal_measure_id.value,
                                        .revision = view->document_revision};
        return;
    }
    emit_compose_menu_command(*action, *view, "measures.remove_empty");
    action->stamp.chart_id.value = view->chart_id.value;
    action->stamp.document_revision = view->document_revision;
}

void render_compose_measure_section(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    auto* action = inspector.action;
    if (!wormedit::ui::chrome::section_push(context, NK_TREE_TAB, "Measure at cursor", NK_MINIMIZED, true)) return;
    if (!view->scene_available) nk_widget_disable_begin(context);
    const auto entry = [&](const char* title, const char* command) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
        if (!wormedit::ui::chrome::Button{title}.render(context) ||
            action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE)
            return;
        emit_compose_menu_command(*action, *view, command);
    };
    entry("Insert measure before", "measures.insert_before");
    entry("Insert measure after", "measures.insert_after");
    render_compose_meter_control(inspector);
    render_measure_removal_control(inspector);
    render_measure_removal_confirmation(inspector);
    if (!view->scene_available) nk_widget_disable_end(context);
    wormedit::ui::chrome::section_pop(context);
}

void render_compose_transform_section(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    auto* action = inspector.action;
    if (!wormedit::ui::chrome::section_push(context, NK_TREE_TAB, "Transform", NK_MINIMIZED, true)) return;
    const auto enabled = view->scene_available && view->selected_note_count != 0;
    if (!enabled) nk_widget_disable_begin(context);
    const auto entry = [&](const char* title, WormUiComposeActionKind kind) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        if (!wormedit::ui::chrome::button_label(context, title) ||
            action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE)
            return;
        action->compose.kind = kind;
        action->stamp.chart_id.value = view->chart_id.value;
        action->stamp.document_revision = view->document_revision;
    };
    entry("Mirror lanes", WORM_UI_COMPOSE_ACTION_TRANSFORM_MIRROR);
    entry("Rotate lanes left", WORM_UI_COMPOSE_ACTION_TRANSFORM_ROTATE_LEFT);
    entry("Rotate lanes right", WORM_UI_COMPOSE_ACTION_TRANSFORM_ROTATE_RIGHT);
    entry("Shift earlier by one snap", WORM_UI_COMPOSE_ACTION_TRANSFORM_SHIFT_EARLIER);
    entry("Shift later by one snap", WORM_UI_COMPOSE_ACTION_TRANSFORM_SHIFT_LATER);
    if (!enabled) nk_widget_disable_end(context);
    wormedit::ui::chrome::section_pop(context);
}

namespace {
bool quantize_section_visible_this_frame{};

auto quantize_bounds_intersect(struct nk_rect first, struct nk_rect last, struct nk_rect clip) -> bool {
    const auto left = std::min(first.x, last.x);
    const auto top = first.y;
    const auto right = std::max(first.x + first.w, last.x + last.w);
    const auto bottom = last.y + last.h;
    return wormedit::ui::has_rect_overlap({left, top, right - left, bottom - top},
                                       {clip.x, clip.y, clip.w, clip.h});
}


constexpr auto quantize_name_capacity = WORM_UI_COMPOSE_QUANTIZE_PRESET_NAME_BYTES + 1;
std::array<char, quantize_name_capacity> quantize_preset_name{};
std::uint64_t quantize_grid_project_id{};
std::uint64_t quantize_grid_chart_id{};
std::uint64_t quantize_grid_projected_value{};
bool quantize_grid_editing{};
bool quantize_grid_invalid{};
std::array<char, 32> quantize_grid_text{};
enum class QuantizePopup { custom, name, preset };
wormedit::ui::chrome::ContextMenu quantize_menu{.title = "Quantize settings"};
QuantizePopup quantize_popup{};
std::size_t quantize_menu_preset{};
bool quantize_rename{};
struct QuantizeMenuPreset {
    std::string name;
    std::uint64_t divisions{};
    std::uint8_t space{}, tie{}, holds{};
};
std::vector<QuantizeMenuPreset> quantize_menu_presets;

void sync_quantize_grid_text(const wormedit::ui::compose_view_t& view) {
    const auto owner_changed =
        quantize_grid_project_id != view.project_id.value || quantize_grid_chart_id != view.chart_id.value;
    if (owner_changed ||
        (!quantize_grid_editing && quantize_grid_projected_value != view.quantize_divisions)) {
        if (owner_changed)
            quantize_grid_editing = false;
        quantize_grid_project_id = view.project_id.value;
        quantize_grid_chart_id = view.chart_id.value;
        quantize_grid_projected_value = view.quantize_divisions;
        std::snprintf(quantize_grid_text.data(), quantize_grid_text.size(), "%llu",
                      static_cast<unsigned long long>(view.quantize_divisions));
        quantize_grid_invalid = false;
    }
}

auto parse_quantize_grid(const char* text) -> std::optional<std::uint64_t> {
    if (!text || text[0] == '\0')
        return std::nullopt;
    const auto* end = text + std::strlen(text);
    std::uint64_t value{};
    const auto parsed = std::from_chars(text, end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || value == 0)
        return std::nullopt;
    return value;
}

void set_quantize_action(const ComposeInspectorContext& inspector, WormUiComposeActionKind kind,
                         std::uint64_t divisions, std::uint8_t space, std::uint8_t tie,
                         std::uint8_t holds, bool preset_selected = false,
                         std::size_t preset_index = 0) {
    auto* action = inspector.action;
    if (action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE)
        return;
    action->compose.kind = kind;
    action->stamp.chart_id.value = inspector.view->chart_id.value;
    action->stamp.document_revision = inspector.view->document_revision;
    action->compose.quantize.divisions = divisions;
    action->compose.quantize.space = static_cast<wormedit::quantization_space_t>(space);
    action->compose.quantize.tie = static_cast<wormedit::quantization_tie_t>(tie);
    action->compose.quantize.holds = static_cast<wormedit::quantization_hold_t>(holds);
    action->compose.quantize.preset_selected = preset_selected;
    action->compose.quantize.preset_index = preset_index;
}

void open_quantize_popup(const ComposeInspectorContext& i, QuantizePopup kind) {
    quantize_popup = kind;
    quantize_menu_presets.clear();
    const auto count = std::min(i.view->quantize_presets.size(),
                                static_cast<std::size_t>(wormedit::maximum_quantization_presets));
    for (std::size_t index = 0; index < count; ++index) {
        const auto& preset = i.view->quantize_presets[index];
        quantize_menu_presets.push_back({std::string{preset.name}, preset.divisions,
                                         static_cast<uint8_t>(preset.space), static_cast<uint8_t>(preset.tie), static_cast<uint8_t>(preset.holds)});
    }
    wormedit::ui::chrome::context_menu_open(quantize_menu, i.context->input.mouse.pos,
                                            wormedit::ui::chrome::PopupContextStamp::from(*i.view, quantize_menu_preset));
    quantize_menu.shared_keyboard_navigation = kind == QuantizePopup::preset;
}
auto quantize_segments(nk_context* c, const char* const* labels, int count, int selected,
                       const char* const* tips, bool dim = false) -> int {
    nk_layout_row_dynamic(c, wormedit::ui::metrics::control_compact, 1);
    const auto bounds = nk_widget_bounds(c);
    const auto hover = wormedit::ui::chrome::segment_at(bounds, count, c->input.mouse.pos.x);
    const auto result = wormedit::ui::chrome::Segmented{labels, count, selected, nullptr,
                                                        hover >= 0 && !compose_quantize_owns_input() ? tips[hover] : nullptr}
                            .render(c);
    if (dim) {
        auto tint = wormedit::ui::chrome::color(wormedit::ui::theme::UiColor::surface);
        tint.a = 80;
        nk_fill_rect(nk_window_get_canvas(c), bounds, 4, tint);
    }
    return result;
}
auto snap_supported(const wormedit::ui::compose_view_t& v, std::uint64_t denominator) -> bool {
    return std::ranges::find(v.supported_snap_denominators, denominator) != v.supported_snap_denominators.end();
}

// Chips outside the chart's snap list set only the quantize target; say so on hover.
void quantize_grid_tooltip(nk_context* c, const wormedit::ui::compose_view_t& v, struct nk_rect grid,
                           const std::uint64_t* values, const char* const* labels, int count,
                           int columns) {
    if (compose_quantize_owns_input()) return;
    const auto cell_w = grid.w / static_cast<float>(columns);
    const auto row_h = wormedit::ui::metrics::control_compact + c->style.window.spacing.y;
    const auto& mouse = c->input.mouse.pos;
    if (mouse.x < grid.x || mouse.y < grid.y || mouse.x >= grid.x + grid.w) return;
    const auto slot = static_cast<int>((mouse.y - grid.y) / row_h) * columns +
                      static_cast<int>((mouse.x - grid.x) / cell_w);
    if (slot < 0 || slot >= count || snap_supported(v, values[slot])) return;
    char text[64];
    std::snprintf(text, sizeof(text), "Quantize only: this chart cannot snap to %s.", labels[slot]);
    wormedit::ui::nuklear::tooltip::text(c, text);
}

void render_quantize_grid(const ComposeInspectorContext& i) {
    const auto& v = *i.view;
    auto* c = i.context;
    constexpr const char* grids[]{"1/4", "1/8",  "1/16", "1/32", "1/64",
                                  "1/6", "1/12", "1/24", "1/48", "1/96",
                                  "1/5", "1/10", "1/20", "1/40", "1/80"};
    constexpr std::uint64_t values[]{4, 8, 16, 32, 64, 6, 12, 24, 48, 96, 5, 10, 20, 40, 80};
    auto selected = -1;
    for (int x = 0; x < 15; ++x)
        if (values[x] == v.quantize_divisions)
            selected = x;
    nk_layout_row_dynamic(c, wormedit::ui::metrics::row_text, 1);
    auto grid_bounds = nk_widget_bounds(c);
    nk_label(c, v.edit_snap_enabled ? "Grid" : "Grid · editing snap off", NK_TEXT_LEFT);
    // The chip rows start one row spacing below the label.
    grid_bounds.y += grid_bounds.h + c->style.window.spacing.y;
    const auto grid = wormedit::ui::chrome::ChipGrid{grids, 15, selected, 5}.render(c);
    quantize_grid_tooltip(c, v, grid_bounds, values, grids, 15, 5);
    if (grid.chosen >= 0) {
        quantize_grid_invalid = quantize_grid_editing = false;
        set_quantize_action(i, WORM_UI_COMPOSE_ACTION_SET_QUANTIZE_SETTINGS, values[grid.chosen],
                            static_cast<uint8_t>(v.quantize_space), static_cast<uint8_t>(v.quantize_tie), static_cast<uint8_t>(v.quantize_holds));
    }
    if (wormedit::ui::chrome::ChipGrid{nullptr, 0, -1, 1, "custom…"}.render(c).add) {
        quantize_grid_projected_value = 0;
        sync_quantize_grid_text(v);
        open_quantize_popup(i, QuantizePopup::custom);
    }
}

void quantize_setting_spacing(nk_context* context) {
    nk_layout_row_dynamic(context, 9.0f, 1);
    nk_spacing(context, 1);
}

void render_quantize_setting_fields(const ComposeInspectorContext& i) {
    const auto& v = *i.view;
    auto* c = i.context;
    render_quantize_grid(i);
    constexpr const char* spaces[]{"Standard", "Authored"};
    constexpr const char* st[]{
        "Grid steps are fractions of a 4/4 measure: a 5/4 measure holds five 1/4 steps.",
        "The grid divides each measure's own length: a 5/4 measure holds four 1/4 steps. "
        "Measures it can't divide into whole rows snap on standard steps and block Quantize."};
    constexpr const char* ties[]{"Earlier", "Later", "Block"};
    constexpr const char* tt[]{
        "Round halfway objects to the earlier grid line.",
        "Round halfway objects to the later grid line.",
        "Don't quantize if any selected object is exactly halfway; those objects are listed."};
    constexpr const char* holds[]{"Leave in place", "Snap too"};
    constexpr const char* ht[]{
        "Snap the head and leave the tail in place, changing the hold length.",
        "Snap both the hold head and its tail to the grid."};
    quantize_setting_spacing(c);
    nk_layout_row_dynamic(c, wormedit::ui::metrics::row_text, 1);
    nk_label(c, "Space", NK_TEXT_LEFT);
    const auto space = quantize_segments(c, spaces, 2, static_cast<uint8_t>(v.quantize_space), st);
    quantize_setting_spacing(c);
    nk_layout_row_dynamic(c, wormedit::ui::metrics::row_text, 1);
    nk_labelf(c, NK_TEXT_LEFT, "Halfway objects · %zu in selection",
              v.quantize_preview_halfway_notes);
    const auto tie =
        quantize_segments(c, ties, 3, static_cast<uint8_t>(v.quantize_tie), tt, v.quantize_preview_halfway_notes == 0);
    quantize_setting_spacing(c);
    nk_layout_row_dynamic(c, wormedit::ui::metrics::row_text, 1);
    nk_labelf(c, NK_TEXT_LEFT, "Hold tails · %zu %s in selection", v.quantize_preview_holds,
              v.quantize_preview_holds == 1 ? "hold" : "holds");
    const auto hold = quantize_segments(c, holds, 2, static_cast<uint8_t>(v.quantize_holds), ht);
    if (space != static_cast<uint8_t>(v.quantize_space) || tie != static_cast<uint8_t>(v.quantize_tie) || hold != static_cast<uint8_t>(v.quantize_holds))
        set_quantize_action(i, WORM_UI_COMPOSE_ACTION_SET_QUANTIZE_SETTINGS, v.quantize_divisions,
                            space, tie, hold);
}
auto quantize_preset_name_is_unique(const wormedit::ui::compose_view_t& v, const char* name) -> bool {
    if (!name || !name[0])
        return false;
    for (std::size_t x = 0; x < v.quantize_presets.size(); ++x) {
        if (quantize_rename && x == quantize_menu_preset)
            continue;
        if (!v.quantize_presets[x].name.empty() &&
            v.quantize_presets[x].name == name)
            return false;
    }
    return quantize_rename || v.quantize_presets.size() < wormedit::maximum_quantization_presets;
}
void render_quantize_preset_picker(const ComposeInspectorContext& i) {
    const auto& v = *i.view;
    auto* c = i.context;
    const auto count = std::min(v.quantize_presets.size(),
                                static_cast<std::size_t>(wormedit::maximum_quantization_presets));
    static std::vector<const char*> labels;
    labels.resize(count);
    for (std::size_t x = 0; x < count; ++x)
        labels[x] = !v.quantize_presets[x].name.empty() ? v.quantize_presets[x].name.data()
                                                                     : "(unnamed)";
    quantize_setting_spacing(c);
    nk_layout_row_dynamic(c, wormedit::ui::metrics::row_text, 1);
    const auto heading = nk_widget_bounds(c);
    nk_label(c, "Presets", NK_TEXT_LEFT);
    const auto spacing = c->style.window.spacing;
    const auto first =
        nk_rect(heading.x, heading.y + heading.h + spacing.y, (heading.w - 3 * spacing.x) / 4,
                wormedit::ui::metrics::control_compact);
    const auto chosen =
        v.quantize_selected_preset_valid ? static_cast<int>(v.quantize_selected_preset_index) : -1;
    const auto result =
        wormedit::ui::chrome::ChipGrid{labels.data(), static_cast<int>(count), chosen, 4, "+"}
            .render(c);
    if (result.chosen >= 0)
        set_quantize_action(i, WORM_UI_COMPOSE_ACTION_SELECT_QUANTIZE_PRESET, v.quantize_divisions,
                            static_cast<uint8_t>(v.quantize_space), static_cast<uint8_t>(v.quantize_tie), static_cast<uint8_t>(v.quantize_holds), true,
                            result.chosen);
    if (result.add) {
        quantize_rename = false;
        quantize_preset_name.fill('\0');
        open_quantize_popup(i, QuantizePopup::name);
    }
    if (compose_quantize_owns_input())
        return;
    for (std::size_t x = 0; x < count; ++x) {
        const auto box = nk_rect(first.x + (first.w + spacing.x) * (x % 4),
                                 first.y + (first.h + spacing.y) * (x / 4), first.w, first.h);
        if (nk_input_is_mouse_pressed(&c->input, NK_BUTTON_RIGHT) &&
            nk_input_is_mouse_hovering_rect(&c->input, nk_window_get_content_region(c)) &&
            nk_input_is_mouse_hovering_rect(&c->input, box)) {
            quantize_menu_preset = x;
            open_quantize_popup(i, QuantizePopup::preset);
        }
    }
}
void render_quantize_custom_popup(const ComposeInspectorContext& i) {
    const auto& v = *i.view;
    auto* c = i.context;
    nk_layout_row_dynamic(c, wormedit::ui::metrics::control_compact, 1);
    nk_label(c, "Grid divisions", NK_TEXT_LEFT);
    nk_layout_row_dynamic(c, wormedit::ui::metrics::control_compact, 1);
    const auto edit = wormedit::ui::chrome::worm_ui_nuklear_text_field(
        c, static_cast<nk_flags>(NK_EDIT_FIELD) | NK_EDIT_SIG_ENTER, quantize_grid_text.data(), quantize_grid_text.size(),
        nk_filter_decimal);
    quantize_grid_editing = (edit & NK_EDIT_ACTIVE) != 0;
    nk_layout_row_dynamic(c, wormedit::ui::metrics::control_compact, 1);
    const auto apply = wormedit::ui::chrome::button_label(c, "Apply custom grid");
    if (apply || (edit & NK_EDIT_COMMITED) != 0) {
        const auto divisions = parse_quantize_grid(quantize_grid_text.data());
        quantize_grid_invalid = !divisions;
        if (divisions) {
            quantize_grid_editing = false;
            set_quantize_action(i, WORM_UI_COMPOSE_ACTION_SET_QUANTIZE_SETTINGS, *divisions,
                                static_cast<uint8_t>(v.quantize_space), static_cast<uint8_t>(v.quantize_tie), static_cast<uint8_t>(v.quantize_holds));
            wormedit::ui::chrome::context_menu_close(quantize_menu, c);
        }
    }
    if (quantize_grid_invalid) {
        nk_layout_row_dynamic(c, 36, 1);
        nk_label_wrap(c, "Grid must be a positive whole number");
    }
}
void render_quantize_name_popup(const ComposeInspectorContext& i) {
    const auto& v = *i.view;
    auto* c = i.context;
    nk_layout_row_dynamic(c, wormedit::ui::metrics::control_compact, 1);
    nk_label(c, quantize_rename ? "Rename preset" : "Preset name", NK_TEXT_LEFT);
    nk_layout_row_dynamic(c, wormedit::ui::metrics::control_compact, 1);
    wormedit::ui::chrome::worm_ui_nuklear_text_field(c, NK_EDIT_FIELD, quantize_preset_name.data(),
                                                     quantize_preset_name.size(),
                                                     nk_filter_default);
    const auto valid = v.scene_available && !quantize_grid_editing && !quantize_grid_invalid &&
                       quantize_preset_name_is_unique(v, quantize_preset_name.data());
    if (wormedit::ui::chrome::context_menu_item(
            quantize_menu, c, quantize_rename ? "Rename" : "Save preset",
            valid ? nullptr
                  : "Enter a unique preset name; the preset capacity must not be full.")) {
        set_quantize_action(i,
                            quantize_rename ? WORM_UI_COMPOSE_ACTION_RENAME_QUANTIZE_PRESET
                                            : WORM_UI_COMPOSE_ACTION_SAVE_QUANTIZE_PRESET,
                            v.quantize_divisions, static_cast<uint8_t>(v.quantize_space), static_cast<uint8_t>(v.quantize_tie),
                            static_cast<uint8_t>(v.quantize_holds), quantize_rename, quantize_menu_preset);
        i.action->compose.quantize.preset_name = quantize_preset_name.data();
    }
}
void render_quantize_preset_actions(const ComposeInspectorContext& i) {
    auto* c = i.context;
    const auto& v = *i.view;
    if (!wormedit::ui::chrome::context_menu_begin(quantize_menu, c, wormedit::ui::chrome::PopupContextStamp::from(v, quantize_menu_preset),
                                                  nk_vec2(300, 160)))
        return;
    if (quantize_popup == QuantizePopup::custom)
        render_quantize_custom_popup(i);
    else if (quantize_popup == QuantizePopup::name)
        render_quantize_name_popup(i);
    else {
        nk_layout_row_dynamic(c, wormedit::ui::metrics::control_compact, 1);
        if (wormedit::ui::chrome::context_menu_button(c, "Rename")) {
            quantize_rename = true;
            quantize_popup = QuantizePopup::name;
            quantize_menu.shared_keyboard_navigation = false;
            std::snprintf(quantize_preset_name.data(), quantize_preset_name.size(), "%s",
                          v.quantize_presets[quantize_menu_preset].name.data());
        }
        if (wormedit::ui::chrome::context_menu_item(quantize_menu, c, "Delete"))
            set_quantize_action(i, WORM_UI_COMPOSE_ACTION_DELETE_QUANTIZE_PRESET,
                                v.quantize_divisions, static_cast<uint8_t>(v.quantize_space), static_cast<uint8_t>(v.quantize_tie),
                                static_cast<uint8_t>(v.quantize_holds), true, quantize_menu_preset);
    }
    wormedit::ui::chrome::context_menu_end(quantize_menu, c);
}

void quantize_report_label(nk_context* context, const char* label) {
    auto height = 40.0f;
    const auto* font = context->style.font;
    if (font && font->width) {
        const auto width = std::max(64.0f, nk_window_get_content_region(context).w - 32.0f);
        const auto text_width =
            font->width(font->userdata, font->height, label, static_cast<int>(std::strlen(label)));
        const auto lines = std::ceil(text_width / width) + 1.0f;
        height = std::max(32.0f, lines * font->height + 4.0f);
    }
    nk_layout_row_dynamic(context, height, 1);
    nk_label_wrap(context, label);
}

void render_quantize_report_row(nk_context* context,
                                const wormedit::ui::compose_quantize_report_row_view_t& row) {
    std::array<char, 192> label{};
    if (row.has_collision_peer) {
        std::snprintf(label.data(), label.size(), "%s %llu · lane %llu · %s, collision with %llu",
                      row.bgm ? "BGM" : "Note",
                      static_cast<unsigned long long>(row.object_id.value),
                      static_cast<unsigned long long>(row.lane_id.value),
                      row.moved ? "moved" : "unchanged",
                      static_cast<unsigned long long>(row.collision_peer_id.value));
    } else {
        std::snprintf(label.data(), label.size(), "%s %llu · lane %llu · %s%s",
                      row.bgm ? "BGM" : "Note",
                      static_cast<unsigned long long>(row.object_id.value),
                      static_cast<unsigned long long>(row.lane_id.value),
                      row.moved ? "moved" : "unchanged", row.collision ? " · collision" : "");
    }
    quantize_report_label(context, label.data());
    std::snprintf(label.data(), label.size(), "Start m%llu:r%llu -> m%llu:r%llu",
                  static_cast<unsigned long long>(row.start_before.measure_id.value),
                  static_cast<unsigned long long>(row.start_before.row),
                  static_cast<unsigned long long>(row.start_after.measure_id.value),
                  static_cast<unsigned long long>(row.start_after.row));
    quantize_report_label(context, label.data());
    std::snprintf(label.data(), label.size(), "Absolute row %llu -> %llu",
                  static_cast<unsigned long long>(row.start_before_absolute_row),
                  static_cast<unsigned long long>(row.start_after_absolute_row));
    quantize_report_label(context, label.data());
    if (row.has_end_before && row.has_end_after) {
        std::snprintf(label.data(), label.size(), "Hold end m%llu:r%llu -> m%llu:r%llu",
                      static_cast<unsigned long long>(row.end_before.measure_id.value),
                      static_cast<unsigned long long>(row.end_before.row),
                      static_cast<unsigned long long>(row.end_after.measure_id.value),
                      static_cast<unsigned long long>(row.end_after.row));
        quantize_report_label(context, label.data());
    }
}

// Nuklear keys a tree's open state by its call site, so the two report trees must pass distinct
// ids; sharing one made the applied report follow the collapsed preview tree and look empty.
void render_quantize_report_rows(nk_context* context, const char* title, int tree_id,
                                 const wormedit::ui::compose_quantize_report_row_view_t* rows, std::size_t count,
                                 std::size_t total, bool truncated,
                                 nk_collapse_states initial = NK_MINIMIZED) {
    if (!wormedit::ui::chrome::section_push(context, NK_TREE_NODE, title, initial, title,
                                            static_cast<int>(std::strlen(title)), tree_id))
        return;
    if (truncated) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_labelf(context, NK_TEXT_LEFT, "%zu rows shown of %zu", count, total);
    }
    const auto visible_count =
        count;
    for (std::size_t index = 0; rows && index < visible_count; ++index)
        render_quantize_report_row(context, rows[index]);
    wormedit::ui::chrome::section_pop(context);
}

} // namespace

void reset_compose_quantize_popup() {
    wormedit::ui::chrome::context_menu_reset(quantize_menu);
    quantize_grid_editing = quantize_grid_invalid = false;
    quantize_grid_project_id = quantize_grid_chart_id = quantize_grid_projected_value = 0;
    quantize_grid_text.fill('\0');
    quantize_menu_presets.clear();
}

void abandon_compose_quantize_popup() {
    wormedit::ui::chrome::context_menu_abandon(quantize_menu);
    quantize_grid_editing = quantize_grid_invalid = false;
}

auto compose_quantize_owns_input() -> bool {
    return wormedit::ui::chrome::context_menu_owns_input(quantize_menu);
}

void reset_compose_quantize_section_visibility() {
    quantize_section_visible_this_frame = false;
}

auto compose_quantize_section_visible() -> bool {
    return quantize_section_visible_this_frame;
}

static auto quantize_presets_match(const wormedit::ui::compose_view_t& view) -> bool {
    if (view.quantize_presets.size() != quantize_menu_presets.size())
        return false;
    for (std::size_t index = 0; index < view.quantize_presets.size(); ++index) {
        if (view.quantize_presets.empty())
            return false;
        const auto& preset = view.quantize_presets[index];
        const auto& expected = quantize_menu_presets[index];
        if (expected.name != (std::string{preset.name}) ||
            expected.divisions != preset.divisions || expected.space != static_cast<uint8_t>(preset.space) ||
            expected.tie != static_cast<uint8_t>(preset.tie) || expected.holds != static_cast<uint8_t>(preset.holds))
            return false;
    }
    return true;
}

void prepare_compose_quantize_input(nk_context* context, const wormedit::ui::compose_view_t& view,
                                    bool inspector_visible, bool window_focused) {
    quantize_menu.opened_this_frame = false;
    (void)wormedit::ui::chrome::popup_update_release_pending(context,
                                                             quantize_menu.release_pending);
    if (!inspector_visible || !window_focused || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view)) {
        abandon_compose_quantize_popup();
        return;
    }
    if (quantize_menu.open &&
        (!wormedit::ui::chrome::popup_context_matches(quantize_menu.stamp, wormedit::ui::chrome::PopupContextStamp::from(view, quantize_menu_preset)) ||
         !quantize_presets_match(view)))
        wormedit::ui::chrome::context_menu_close(quantize_menu);
}

void render_quantize_preview_toggle(const ComposeInspectorContext& inspector) {
    auto* context = inspector.context;
    nk_bool preview = inspector.view->quantize_preview_enabled;
    if (compose_quantize_owns_input()) nk_widget_disable_begin(context);
    const auto changed = wormedit::ui::chrome::checkbox_label(context, "Preview", &preview);
    if (compose_quantize_owns_input()) nk_widget_disable_end(context);
    if (changed && !compose_quantize_owns_input() &&
        inspector.action->compose.kind == WORM_UI_COMPOSE_ACTION_NONE)
        set_quantize_action(inspector, WORM_UI_COMPOSE_ACTION_TOGGLE_QUANTIZE_PREVIEW,
            inspector.view->quantize_divisions, static_cast<uint8_t>(inspector.view->quantize_space),
            static_cast<uint8_t>(inspector.view->quantize_tie), static_cast<uint8_t>(inspector.view->quantize_holds));
}

void render_quantize_action_row(const ComposeInspectorContext& inspector) {
    auto* context = inspector.context;
    const auto* view = inspector.view;
    auto* action = inspector.action;
    const auto popup_owns_input = compose_quantize_owns_input();
    wormedit::ui::chrome::section_separator(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 2);
    render_quantize_preview_toggle(inspector);
    const auto enabled = view->scene_available && (view->selected_note_count + view->selected_bgm_event_count) != 0 &&
                         view->quantize_preview_blocked == 0 && view->quantize_preview_moved != 0 &&
                         !quantize_grid_editing && !quantize_grid_invalid && !popup_owns_input;
    if (!enabled)
        nk_widget_disable_begin(context);
    const auto bounds = nk_widget_bounds(context);
    const auto clicked = wormedit::ui::chrome::button_label(context, view->quantize_q_bound ? "Quantize (Q)"
                                                                         : "Quantize");
    if (!enabled)
        nk_widget_disable_end(context);
    if (!enabled && !popup_owns_input && wormedit::ui::chrome::button_hovered(context, bounds))
        wormedit::ui::nuklear::tooltip::text(
            context, view->quantize_preview_blocked
                         ? view->quantize_preview_message.c_str()
                         : "Select notes or BGM that would move and finish editing a valid grid.");
    if (clicked && action->compose.kind == WORM_UI_COMPOSE_ACTION_NONE)
        set_quantize_action(inspector, WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE,
                            view->quantize_divisions, static_cast<uint8_t>(view->quantize_space), static_cast<uint8_t>(view->quantize_tie),
                            static_cast<uint8_t>(view->quantize_holds), view->quantize_selected_preset_valid,
                            view->quantize_selected_preset_index);
}

namespace {
using audio_analysis_mode_t = wormedit::ui::compose_audio_analysis_mode_t;
constexpr std::array<const char*, 2> audio_display_labels{"Waveform", "Spectrum"};
constexpr std::array<const char*, 2> audio_display_tips{
    "The song's amplitude over time, filtered to the band below.",
    "The song's spectrogram: 30 Hz on the left to 16 kHz on the right, colours scaled to the song."};
constexpr std::array<audio_analysis_mode_t, 4> audio_band_modes{
    audio_analysis_mode_t::waveform, audio_analysis_mode_t::lows, audio_analysis_mode_t::mids,
    audio_analysis_mode_t::highs};
constexpr std::array<const char*, 4> audio_band_labels{"Full", "Low", "Mid", "High"};
constexpr std::array<const char*, 4> audio_band_tips{
    "Every frequency, as played.", "40-250 Hz: kick drums and bass.",
    "250 Hz-2.5 kHz: vocals, snares and most instruments.", "2.5-16 kHz: hi-hats, cymbals and attacks."};

// A labeled row of segments whose hovered segment explains itself.
auto audio_view_segments(nk_context* context, const char* label, std::span<const char* const> labels,
                         std::span<const char* const> tips, int selected, bool enabled) -> int {
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, label, NK_TEXT_LEFT);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    const auto count = static_cast<int>(labels.size());
    const auto hovered = wormedit::ui::chrome::segment_at(nk_widget_bounds(context), count,
                                                          context->input.mouse.pos.x);
    return wormedit::ui::chrome::Segmented{.labels = labels.data(), .count = count, .selected = selected,
        .tooltip = hovered >= 0 ? tips[static_cast<std::size_t>(hovered)] : nullptr,
        .enabled = enabled}.render(context);
}

void queue_audio_view_input(const ComposeInspectorContext& inspector, WormUiComposeInputKind kind,
                            audio_analysis_mode_t mode, bool flag) {
    auto& inputs = inspector.action->input.compose_inputs;
    if (inputs.size() >= wormedit::ui::compose_input_admission_limit) return;
    auto& input = inputs.emplace_back();
    input.kind = kind;
    input.audio_analysis_mode = mode;
    input.overview_primary = flag;
}

void render_audio_view_status(nk_context* context, const wormedit::ui::compose_view_t& view) {
    if (!view.compose_audio_analysis_pending && !view.compose_audio_analysis_unavailable) return;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    if (view.compose_audio_analysis_pending)
        nk_labelf_colored(context, NK_TEXT_LEFT, wormedit::ui::chrome::text_faint(), "Analyzing song audio · %u%%",
                          view.compose_audio_analysis_percent);
    else
        nk_label_colored(context, "This audio can't be analyzed.", NK_TEXT_LEFT,
                         wormedit::ui::chrome::text_faint());
}
} // namespace

// How the song lane draws the music: the waveform (whole or one band) or its spectrum.
void render_compose_audio_view_section(const ComposeInspectorContext& inspector) {
    const auto& view = *inspector.view;
    auto* context = inspector.context;
    if (!view.can_select_audio_analysis_mode) return;
    if (!wormedit::ui::chrome::section_push(context, NK_TREE_TAB, "Audio view", NK_MINIMIZED, true)) return;
    const auto mode = view.audio_analysis_mode;
    const auto spectrum = mode == audio_analysis_mode_t::spectrum;
    const auto display = audio_view_segments(context, "Display", audio_display_labels, audio_display_tips,
                                             spectrum ? 1 : 0, true);
    quantize_setting_spacing(context);
    const auto band_at = std::ranges::find(audio_band_modes, mode);
    const auto band = band_at == audio_band_modes.end() ? 0 : static_cast<int>(band_at - audio_band_modes.begin());
    const auto chosen_band = audio_view_segments(context, "Frequency band", audio_band_labels, audio_band_tips,
                                                 band, !spectrum);
    quantize_setting_spacing(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    const auto onsets = wormedit::ui::chrome::Checkbox{"Show onsets",
        view.audio_onsets_visible ? wormedit::ui::chrome::CheckState::on : wormedit::ui::chrome::CheckState::off,
        "Mark where the song's level jumps: the points Ctrl+Alt snaps a beat fit to."}.render(context);
    render_audio_view_status(context, view);
    wormedit::ui::chrome::section_pop(context);
    if (onsets) queue_audio_view_input(inspector, WORM_UI_COMPOSE_INPUT_SET_AUDIO_ONSETS_VISIBLE,
                                       view.audio_analysis_mode, !view.audio_onsets_visible);
    const auto wanted = display == 1 ? audio_analysis_mode_t::spectrum
                                     : audio_band_modes[static_cast<std::size_t>(chosen_band)];
    if (wanted != mode)
        queue_audio_view_input(inspector, WORM_UI_COMPOSE_INPUT_SET_AUDIO_ANALYSIS_MODE, wanted, false);
}

void render_compose_quantize_section(const ComposeInspectorContext& inspector) {
    const auto* view = inspector.view;
    auto* context = inspector.context;
    sync_quantize_grid_text(*view);
    const auto section_clip = nk_window_get_canvas(context)->clip;
    if (!wormedit::ui::chrome::section_push(context, NK_TREE_TAB, "Quantize / Snap", NK_MAXIMIZED, true)) return;
    wormedit::ui::chrome::context_menu_retire(quantize_menu, context);
    if (!quantize_menu.open) {
        if (quantize_grid_editing || quantize_grid_invalid)
            quantize_grid_projected_value = 0;
        quantize_grid_editing = false;
        quantize_grid_invalid = false;
        sync_quantize_grid_text(*view);
    }
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    const auto header_bounds = nk_widget_bounds(context);
    nk_labelf(context, NK_TEXT_LEFT, "Quantize (%zu)", (view->selected_note_count + view->selected_bgm_event_count));
    if ((view->selected_note_count + view->selected_bgm_event_count) == 0) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_label(context, "Select notes or BGM first", NK_TEXT_LEFT);
    } else if (view->quantize_preview_blocked != 0) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_labelf(context, NK_TEXT_LEFT, "Blocked: %zu issue(s), %zu colliding objects",
                  view->quantize_preview_blocked, view->quantize_preview_colliding_objects);
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_primary, 1);
        nk_label_wrap(context, view->quantize_preview_message.c_str());
    } else {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_labelf(context, NK_TEXT_LEFT, "%zu would move, %zu unchanged, %zu colliding",
                  view->quantize_preview_moved, view->quantize_preview_unchanged,
                  view->quantize_preview_colliding_objects);
    }
    const auto popup_owns_input = compose_quantize_owns_input();
    if (popup_owns_input)
        nk_widget_disable_begin(context);
    render_quantize_setting_fields(inspector);
    render_quantize_preset_picker(inspector);
    if (popup_owns_input)
        nk_widget_disable_end(context);
    render_quantize_action_row(inspector);
    render_quantize_preset_actions(inspector);
    if (view->quantize_preview_enabled)
        render_quantize_report_rows(context, "Preview rows", 0, view->quantize_preview_rows.data(),
                                view->quantize_preview_rows.size(), view->quantize_preview_total_rows,
                                view->quantize_preview_rows_truncated);
    // Only after an apply that moved rows; an empty heading says nothing, and it opens expanded so
    // the moved rows are visible without another click.
    if (view->quantize_applied_rows.size() != 0)
        render_quantize_report_rows(context, "Last applied report", 1, view->quantize_applied_rows.data(),
                                    view->quantize_applied_rows.size(),
                                    view->quantize_applied_total_rows,
                                    view->quantize_applied_rows_truncated, NK_MAXIMIZED);
    const auto section_bounds = nk_widget_bounds(context);
    quantize_section_visible_this_frame |= quantize_bounds_intersect(
        header_bounds, section_bounds, section_clip);
    wormedit::ui::chrome::section_pop(context);
}
