#include "common/file_dialog.h"
#include "ui/nuklear/compose/compose_recipe_form.h"
#include "ui/frontend/compose_recipe_form_view.h"

#include "ui/nuklear/chrome/text_fit.h"
#include "ui/nuklear/render/smooth_line.h"
#include "ui/step_curve.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/pointer_press.h"
#include "ui/nuklear/compose/compose_panel_internal.h"

#include "ui/nuklear/chrome/file_dialog_slot.h"
#include <SDL3/SDL.h>
#include <wormedit/core/numeric_text.h>
#include <wormedit/core/sv_curve_presets.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <span>
#include <string_view>
#include <utility>
#include <string>
#include <vector>

namespace {

namespace chrome = wormedit::ui::chrome;
namespace metrics = wormedit::ui::metrics;
using form_t = wormedit::ui::timing_recipe_form_t;
using rational_text_t = wormedit::ui::timing_recipe_rational_text_t;

constexpr float row_height = metrics::control_compact;
constexpr nk_flags edit_flags = static_cast<nk_flags>(NK_EDIT_FIELD) | NK_EDIT_SIG_ENTER;
constexpr float label_share = 0.34f;

// What the controls did this frame: changed the candidate, and/or settled it so it can be applied.
struct edit_t {
    bool changed{};
    bool settled{};
    auto operator|=(edit_t other) -> edit_t& {
        changed |= other.changed;
        settled |= other.settled;
        return *this;
    }
    auto operator|(edit_t other) const -> edit_t { return edit_t{*this} |= other; }
    // A pick (a button, a dropdown, a segment) changes and settles at once.
    static auto picked(bool chosen) -> edit_t { return {.changed = chosen, .settled = chosen}; }
};

// Decimal and fraction characters; the parser owns the syntax and the core validator the ranges.
nk_bool number_filter(const struct nk_text_edit*, nk_rune rune) {
    return (rune >= '0' && rune <= '9') || rune == '-' || rune == '.' || rune == '/' ||
           rune == 'e' || rune == 'E';
}

// How far one drag step moves a value; Shift takes the fine step.
struct number_step_t {
    wormedit::signed_rational_t coarse;
    wormedit::signed_rational_t fine;
};
constexpr number_step_t value_step{{1, 20}, {1, 100}};
constexpr number_step_t span_step{{1, 16}, {1, 64}};
constexpr number_step_t bend_step{{1, 4}, {1, 20}};
constexpr number_step_t length_step{{1, 4}, {1, 16}};
constexpr number_step_t tolerance_step{{1, 1000}, {1, 10000}};

void hint_label(nk_context* context, const char* label, const char* tooltip = nullptr) {
    const auto bounds = nk_widget_bounds(context);
    nk_label(context, label, NK_TEXT_LEFT);
    if (tooltip && wormedit::ui::nuklear::tooltip::hovered(context, bounds))
        wormedit::ui::nuklear::tooltip::text(context, tooltip);
}

auto number_field(nk_context* context, char* text, int capacity, const char* tooltip)
    -> chrome::NumberField::Result {
    return chrome::NumberField{.text = text, .capacity = capacity, .filter = number_filter,
                               .drag = &state.recipe_editor.recipe_number_drag,
                               .tooltip = tooltip}.render(context);
}

auto rational_input(nk_context* context, rational_text_t& value, number_step_t step,
                    const char* tooltip) -> edit_t {
    const auto result = number_field(context, value.text, sizeof(value.text), tooltip);
    edit_t edit{.changed = result.edited, .settled = result.settled};
    if (result.steps == 0) return edit;
    const auto current = wormedit::parse_exact_rational(value.text).value_or(wormedit::signed_rational_t{});
    if (const auto next = wormedit::offset_by_steps(current, result.fine ? step.fine : step.coarse,
                                                    result.steps)) {
        std::snprintf(value.text, sizeof(value.text), "%s", wormedit::format_exact_rational(*next).c_str());
        edit.changed = true;
    }
    return edit;
}

// A whole number of at least `minimum`; dragging moves it by `step` (by one with Shift).
auto count_input(nk_context* context, char* buffer, int capacity, std::uint64_t minimum,
                 std::uint64_t step, const char* tooltip) -> edit_t {
    const auto result = number_field(context, buffer, capacity, tooltip);
    edit_t edit{.changed = result.edited, .settled = result.settled};
    if (result.steps == 0) return edit;
    const auto current = static_cast<long double>(
        wormedit::parse_integer<std::uint64_t>(buffer).value_or(minimum));
    const auto moved = current + static_cast<long double>(result.steps) *
        static_cast<long double>(result.fine ? 1 : step);
    const auto next = moved <= static_cast<long double>(minimum) ? minimum
        : static_cast<std::uint64_t>(std::min(moved, 1.0e18L));
    std::snprintf(buffer, static_cast<std::size_t>(capacity), "%llu", static_cast<unsigned long long>(next));
    edit.changed = true;
    return edit;
}

// Starts a row with the label column, then one column per width; `fill` shares what is left. All the
// form's fields then start at the same place and end at its right edge.
constexpr float fill = 0.0f;
void begin_field_row(nk_context* context, std::initializer_list<float> widths) {
    nk_layout_row_template_begin(context, row_height);
    nk_layout_row_template_push_static(context, std::floor(context->current->layout->bounds.w * label_share));
    for (const auto width : widths)
        if (width > fill) nk_layout_row_template_push_static(context, width);
        else nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_end(context);
}

void label_row(nk_context* context, const char* label, const char* tooltip) {
    begin_field_row(context, {fill});
    hint_label(context, label, tooltip);
}

auto labeled_rational(nk_context* context, const char* label, const char* tooltip,
                      rational_text_t& value, number_step_t step) -> edit_t {
    label_row(context, label, tooltip);
    return rational_input(context, value, step, tooltip);
}

// "label [a] word [b]": two values that read as one phrase, such as "From 1 to 2".
auto phrase_rationals(nk_context* context, const char* label, const char* word, const char* tooltip,
                      rational_text_t& first, rational_text_t& second, number_step_t step) -> edit_t {
    begin_field_row(context, {fill, 20.0f, fill});
    hint_label(context, label, tooltip);
    auto edit = rational_input(context, first, step, tooltip);
    nk_label(context, word, NK_TEXT_CENTERED);
    edit |= rational_input(context, second, step, tooltip);
    return edit;
}

void set_rational(rational_text_t& value, const char* text) {
    std::snprintf(value.text, sizeof(value.text), "%s", text);
}

// ---- Header and commands --------------------------------------------------------------

using recipe_command_t = wormedit::ui::compose_recipe_command_t;

void queue(const wormedit::ui::compose_view_t& view, wormedit::ui::compose_ui_window_t& action,
           WormUiComposeActionKind kind) {
    if (action.compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    action.compose.kind = kind;
    action.stamp = wormedit::ui::request_stamp_t::of(view);
    action.compose.recipe.recipe_id.value = view.recipe_form->recipe_id.value;
    action.compose.recipe.form = state.recipe_editor.recipe_edit_form;
}

void queue_recipe_input(const wormedit::ui::compose_view_t& view, wormedit::ui::compose_ui_window_t& action,
                        wormedit::recipe_id_t id, WormUiComposeInputKind kind, recipe_command_t command = {}) {
    append_compose_input(&action, kind, 0.0, 0.0, 0, false, wormedit::editor_area_selection_mode_t::replace,
                         wormedit::editor_navigation_action_t::cursor_backward, id.value, 0, false,
                         wormedit::timing_lane_kind_t::scroll, view.chart_id.value, view.document_revision);
    if (kind == WORM_UI_COMPOSE_INPUT_RECIPE_COMMAND && !action.input.compose_inputs.empty())
        action.input.compose_inputs.back().span_selector = command;
}

void queue_command(const ComposeInspectorContext& inspector, recipe_command_t command) {
    const auto& view = *inspector.view;
    queue_recipe_input(view, *inspector.action, view.recipe_form->recipe_id,
                       WORM_UI_COMPOSE_INPUT_RECIPE_COMMAND, command);
}

void render_more_menu(const ComposeInspectorContext& inspector) {
    auto* context = inspector.context;
    if (!chrome::safe_combo_begin_label(context, "More", nk_vec2(280.0f, 3.0f * (row_height + 4.0f) + 16.0f)))
        return;
    nk_layout_row_dynamic(context, metrics::menu_item_height, 1);
    if (chrome::menu_item(context, "Duplicate as independent", nullptr, false, true))
        queue_command(inspector, recipe_command_t::duplicate);
    if (chrome::menu_item(context, "Materialize into events", nullptr, false, true))
        queue_command(inspector, recipe_command_t::materialize);
    if (chrome::menu_item(context, "Delete", nullptr, false, true))
        queue_command(inspector, recipe_command_t::remove);
    chrome::safe_combo_end(context);
}

// The recipe's name, whether it is on, and the commands that act on the whole recipe.
void render_header(const ComposeInspectorContext& inspector) {
    const auto& view = *inspector.view;
    auto* context = inspector.context;
    // Keep the popup anchored inside the dock even when the dock reaches the window edge.
    begin_field_row(context, {fill, 48.0f});
    render_more_menu(inspector);
    nk_text(context, view.recipe_form->name.data(), static_cast<int>(view.recipe_form->name.size()), NK_TEXT_LEFT);
    const chrome::Checkbox enabled{.label = "On",
        .state = view.recipe_form->enabled ? chrome::CheckState::on : chrome::CheckState::off,
        .tooltip = "A recipe that is off keeps its settings but writes nothing"};
    if (enabled.render(context)) queue_command(inspector, recipe_command_t::toggle_enabled);
    if (view.recipe_form->definition_id) {
        nk_layout_row_dynamic(context, 2 * row_height, 1);
        nk_label_wrap(context, "Shared definition: edits affect every use");
    }
}

// ---- Stack -------------------------------------------------------------------------------------

using recipe_entry_t = wormedit::ui::compose_recipe_entry_view_t;

void draw_cell_text(nk_context* context, struct nk_rect cell, std::string_view text, nk_text_alignment alignment,
                    nk_color color) {
    const auto* font = context->style.font;
    const auto width = chrome::text_width(font, text);
    const auto x = alignment == NK_TEXT_RIGHT ? cell.x + std::max(0.0f, cell.w - width) : cell.x;
    nk_draw_text(nk_window_get_canvas(context),
                 nk_rect(x, cell.y + (cell.h - font->height) * 0.5f, std::min(cell.w, width + 1.0f), font->height),
                 text.data(), static_cast<int>(text.size()), font, nk_rgba(0, 0, 0, 0), color);
}

// Two decimals, so the points of a column line up; more only where two would hide the value.
auto factor_text(std::optional<double> factor) -> std::string {
    if (!factor) return "–";
    char text[32]{};
    const bool is_tiny = *factor != 0.0 && std::abs(*factor) < 0.1;
    std::snprintf(text, sizeof(text), is_tiny ? "%.2g×" : "%.2f×", *factor);
    return text;
}

// The recipes that multiply together, one per row, then what they come to: a bordered table whose
// numbers line up on the right.
struct stack_table_t {
    static constexpr float line_height = 30.0f, padding = 9.0f, factor_width = 62.0f;

    explicit stack_table_t(const ComposeInspectorContext& target)
        : inspector{target}, context{target.context}, canvas{nk_window_get_canvas(target.context)} {}
    void render(std::span<const recipe_entry_t> entries,
                const std::optional<wormedit::ui::compose_recipe_reading_view_t>& reading);

  private:
    const ComposeInspectorContext& inspector;
    nk_context* context;
    nk_command_buffer* canvas;
    std::size_t row_count{};
    std::size_t row{};
    struct nk_rect first_row{};

    struct cells_t {
        struct nk_rect name, summary, factor;
        static auto from(struct nk_rect area, float summary_width) -> cells_t {
            const auto factor = nk_rect(area.x + area.w - padding - factor_width, area.y, factor_width, area.h);
            const auto summary = nk_rect(factor.x - summary_width, area.y, summary_width, area.h);
            return {.name = nk_rect(area.x, area.y, std::max(0.0f, summary.x - padding - area.x), area.h),
                    .summary = summary, .factor = factor};
        }
    };
    void begin_row(nk_color fill);
    void render_entry(const recipe_entry_t& entry);
    void render_value(const std::string& label, const char* tooltip, double value, bool is_result);
};

// Paints the next row's background over the whole width, inside the table's border.
void stack_table_t::begin_row(nk_color fill) {
    const auto area = nk_layout_widget_bounds(context);
    const bool is_edge = row == 0 || row + 1 == row_count;
    nk_fill_rect(canvas, nk_rect(area.x + 1.0f, area.y, area.w - 2.0f, area.h),
                 is_edge ? metrics::radius_control - 1.0f : 0.0f, fill);
    if (row > 0)
        nk_stroke_line(canvas, area.x + 1.0f, area.y, area.x + area.w - 1.0f, area.y, 1.0f,
                       chrome::color(chrome::UiColor::border));
    if (row++ == 0) first_row = area;
}

// Whether the recipe is on, its name, its curve, and what it multiplies by. A click on the row selects it.
void stack_table_t::render_entry(const recipe_entry_t& entry) {
    using chrome::UiColor;
    const auto& view = *inspector.view;
    const bool is_selected = entry.id == view.recipe_form->recipe_id;
    nk_layout_row_template_begin(context, line_height);
    nk_layout_row_template_push_static(context, padding);
    nk_layout_row_template_push_static(context, metrics::checkbox_box + metrics::gap_medium);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_end(context);
    const auto area = nk_layout_widget_bounds(context);
    const bool is_hovered = nk_window_is_hovered(context) && nk_input_is_mouse_hovering_rect(&context->input, area);
    begin_row(is_selected ? chrome::mix_color(chrome::color(UiColor::surface), chrome::color(UiColor::selected), 38)
                          : chrome::color(is_hovered ? UiColor::surface_hover : UiColor::surface));
    nk_spacer(context);
    if (chrome::Checkbox{.label = "", .state = entry.enabled ? chrome::CheckState::on : chrome::CheckState::off,
                         .tooltip = "A recipe that is off keeps its settings but writes nothing"}.render(context))
        queue_recipe_input(view, *inspector.action, entry.id, WORM_UI_COMPOSE_INPUT_RECIPE_COMMAND,
                           recipe_command_t::toggle_enabled);
    const bool is_clicked = chrome::widget_is_clicked(context, NK_BUTTON_LEFT);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID) return;
    const auto* font = context->style.font;
    const auto cells = cells_t::from(bounds, chrome::text_width(font, entry.summary));
    const auto name = chrome::fit_text_with_ellipsis(font, entry.label, cells.name.w);
    const auto muted = entry.enabled ? chrome::color(UiColor::text_muted) : chrome::text_faint();
    const auto text = entry.enabled ? chrome::color(is_selected ? UiColor::text_bright : UiColor::text) : muted;
    draw_cell_text(context, cells.name, name, NK_TEXT_LEFT, text);
    draw_cell_text(context, cells.summary, entry.summary, NK_TEXT_RIGHT, muted);
    draw_cell_text(context, cells.factor, factor_text(entry.factor), NK_TEXT_RIGHT, text);
    if (wormedit::ui::nuklear::tooltip::hovered(context, bounds) && (name != entry.label || !is_selected))
        wormedit::ui::nuklear::tooltip::text(context, name != entry.label ? entry.label.c_str() : "Select this recipe");
    if (is_clicked && !is_selected)
        queue_recipe_input(view, *inspector.action, entry.id, WORM_UI_COMPOSE_INPUT_RECIPE_SELECT);
}

void stack_table_t::render_value(const std::string& label, const char* tooltip, double value, bool is_result) {
    using chrome::UiColor;
    nk_layout_row_dynamic(context, line_height, 1);
    begin_row(chrome::color(UiColor::background));
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID) return;
    auto cells = cells_t::from(bounds, 0.0f);
    cells.name.x += padding;
    cells.name.w -= padding;
    draw_cell_text(context, cells.name, label, NK_TEXT_LEFT, chrome::color(UiColor::text_muted));
    draw_cell_text(context, cells.factor, factor_text(value), NK_TEXT_RIGHT,
                   chrome::color(is_result ? UiColor::text_bright : UiColor::text));
    if (wormedit::ui::nuklear::tooltip::hovered(context, bounds)) wormedit::ui::nuklear::tooltip::text(context, tooltip);
}

void stack_table_t::render(std::span<const recipe_entry_t> entries,
                           const std::optional<wormedit::ui::compose_recipe_reading_view_t>& reading) {
    const auto entry_count = static_cast<std::size_t>(std::ranges::count_if(entries, &recipe_entry_t::overlaps_selection));
    row_count = entry_count + (reading ? 1 : 0) + (reading && reading->chart_value ? 1 : 0);
    const auto gap = context->style.window.spacing;
    nk_style_push_vec2(context, &context->style.window.spacing, nk_vec2(0.0f, 0.0f));
    for (const auto& entry : entries)
        if (entry.overlaps_selection) render_entry(entry);
    if (reading && reading->chart_value)
        render_value("Chart's own value", "The recipes multiply the value the chart already has here",
                     *reading->chart_value, false);
    if (reading)
        render_value("Result at " + reading->place, "Read under the pointer in the chart, otherwise at the cursor",
                     reading->result, true);
    nk_stroke_rect(canvas, nk_rect(first_row.x, first_row.y, first_row.w, static_cast<float>(row_count) * line_height),
                   metrics::radius_control, 1.0f, chrome::color(chrome::UiColor::border));
    nk_layout_row_dynamic(context, gap.y, 1);
    nk_spacer(context);
    nk_style_pop_vec2(context);
}

// Speeds only: SV recipes multiply to the same result in any order.
void render_order_buttons(const ComposeInspectorContext& inspector) {
    const auto& entries = inspector.view->recipe_entries;
    if (const auto last = std::ranges::find_if(entries, &recipe_entry_t::sets_transition); last != entries.end()) {
        const auto text = "Transition from " + last->label;
        nk_layout_row_dynamic(inspector.context, row_height, 1);
        hint_label(inspector.context, text.c_str(), "The last recipe that is on sets the transition for all of them");
    }
    const auto selected = inspector.view->recipe_form->recipe_id;
    begin_field_row(inspector.context, {fill, fill});
    hint_label(inspector.context, "Order", "For Speeds the last recipe that is on sets the transition");
    if (chrome::Button{.label = "Earlier", .tooltip = "Move this recipe earlier in the order",
                       .enabled = entries.front().id != selected}.render(inspector.context))
        queue_command(inspector, recipe_command_t::earlier);
    if (chrome::Button{.label = "Later", .tooltip = "Move this recipe later in the order",
                       .enabled = entries.back().id != selected}.render(inspector.context))
        queue_command(inspector, recipe_command_t::later);
}

// Shown after a drag puts the recipe over another one, which may not have been meant.
void render_overlap_note(const ComposeInspectorContext& inspector) {
    const auto& form = *inspector.view->recipe_form;
    if (form.overlap_note.empty()) return;
    nk_layout_row_dynamic(inspector.context, 36.0f, 1);
    nk_label_colored_wrap(inspector.context, form.overlap_note.c_str(), nk_rgb(240, 198, 116));
    if (!form.can_trim_overlap) return;
    const auto label = "Trim " + std::string{form.name} + " to touch";
    nk_layout_row_dynamic(inspector.context, row_height, 1);
    if (chrome::Button{.label = label.c_str(), .tooltip = "Cut this recipe back to where the other one starts or ends"}
            .render(inspector.context))
        queue_command(inspector, recipe_command_t::trim_overlap);
}

// The recipes sharing these rows, which multiply together, and what they come to.
void render_stack(const ComposeInspectorContext& inspector) {
    const auto& view = *inspector.view;
    auto* context = inspector.context;
    render_overlap_note(inspector);
    const bool is_speeds = view.recipe_form->form.output == wormedit::sv_recipe_output_t::speeds;
    if (const auto count = std::ranges::count_if(view.recipe_entries, &recipe_entry_t::overlaps_selection); count > 1) {
        label_row(context, "Stack", "Overlapping recipes multiply where they share rows");
        const auto note = std::to_string(count) + " recipes multiply here";
        nk_label_colored(context, note.c_str(), NK_TEXT_LEFT, chrome::color(chrome::UiColor::text_muted));
        stack_table_t{inspector}.render(view.recipe_entries, view.recipe_form->reading);
        if (is_speeds) render_order_buttons(inspector);
    }
    nk_layout_row_dynamic(context, row_height, 1);
    if (chrome::Button{.label = "+ Stack another recipe here",
                       .tooltip = "Add a recipe over the same span; the two multiply"}.render(context))
        queue_command(inspector, recipe_command_t::stack);
}

// ---- Output, curve and shape -------------------------------------------------------------------

// Segment order; the enum's values are stored numbers, not positions.
constexpr std::array<wormedit::sv_recipe_output_t, 2> outputs{wormedit::sv_recipe_output_t::sv,
                                                              wormedit::sv_recipe_output_t::speeds};
constexpr std::array<const char*, 2> output_labels{"SV", "Speeds"};
constexpr std::array<const char*, 5> curve_labels{"Constant", "Linear", "Exponential", "Bump", "Lua function"};
static_assert(curve_labels.size() == static_cast<std::size_t>(wormedit::sv_recipe_curve_t::lua_expression) + 1);

// The curve and, for a Lua one, which: what the Curve list offers.
struct curve_choice_t {
    wormedit::sv_recipe_curve_t curve{};
    wormedit::sv_curve_preset_t preset{};
    bool teleport{};
    auto operator==(const curve_choice_t&) const -> bool = default;
};

// Where a bump starts when it ends with its span.
auto last_bump_start(const form_t& form) -> std::optional<wormedit::signed_rational_t> {
    const auto length = wormedit::parse_exact_rational(form.bump_length.text);
    if (!length || length->numerator < 0 || static_cast<std::uint64_t>(length->numerator) > length->denominator)
        return std::nullopt;
    return wormedit::signed_rational_t{static_cast<std::int64_t>(length->denominator) - length->numerator,
                                       length->denominator};
}

using bump_end_t = wormedit::ui::timing_recipe_bump_end_t;

// Teleport is a repeating bump at either end of its span whose jump is solved, so every repeat covers
// its usual distance.
auto is_teleport(const form_t& form) -> bool {
    return form.curve == wormedit::sv_recipe_curve_t::bump &&
           form.repeat != wormedit::sv_recipe_repeat_kind_t::none && form.postprocess.size() == 1 &&
           form.postprocess.front().kind == wormedit::sv_recipe_postprocess_kind_t::balance_bump &&
           form.postprocess.front().solve == wormedit::sv_recipe_bump_solve_t::x &&
           form.bump_end != bump_end_t::neither;
}

// Freezes at 0.1x and jumps to the next note at up to 10x, the range osu! allows.
void set_teleport(form_t& form) {
    form.bump_end = bump_end_t::first;
    set_rational(form.bump_start, "0");
    set_rational(form.bump_length, "1/11");
    set_rational(form.bump_x, "10");
    set_rational(form.bump_y, "0.1");
    form.repeat = wormedit::sv_recipe_repeat_kind_t::note_to_note;
    form.impulses.clear();
    form.postprocess = {{.kind = wormedit::sv_recipe_postprocess_kind_t::balance_bump,
                         .solve = wormedit::sv_recipe_bump_solve_t::x}};
    set_rational(form.postprocess.front().value, "1");
}

void default_grid_step(const wormedit::ui::compose_recipe_form_view_t& view, form_t& form);
void set_grid_points(const wormedit::ui::compose_recipe_form_view_t& view, form_t& form);

// A ready-made curve starts from its own values. It repeats, so it needs a point on each grid line.
void choose_curve(const wormedit::ui::compose_recipe_form_view_t& view, curve_choice_t choice, form_t& form) {
    const bool had_preset = form.lua_preset != wormedit::sv_curve_preset_t::custom;
    if (is_teleport(form)) {
        form.postprocess.clear();
        form.repeat = wormedit::sv_recipe_repeat_kind_t::none;
    }
    form.curve = choice.curve;
    form.lua_preset = choice.preset;
    if (choice.teleport) set_teleport(form);
    const auto* preset = wormedit::sv_curve_preset_definition_t::find(choice.preset);
    if (!preset && !had_preset) return;
    form.lua_source_reference[0] = form.lua_entry_point[0] = '\0';
    form.lua_mode = wormedit::sv_recipe_lua_mode_t::pure;
    form.lua_parameters.clear();
    form.lua_cycles.clear();
    if (!preset) return;
    // The ready-made curves time their own repeats.
    form.repeat = wormedit::sv_recipe_repeat_kind_t::none;
    std::snprintf(form.lua_entry_point, sizeof(form.lua_entry_point), "%.*s",
                  static_cast<int>(preset->entry_point.size()), preset->entry_point.data());
    for (const auto& parameter : preset->parameters) {
        auto& field = form.lua_parameters.emplace_back();
        std::snprintf(field.name, sizeof(field.name), "%.*s", static_cast<int>(parameter.name.size()), parameter.name.data());
        std::snprintf(field.value.text, sizeof(field.value.text), "%s",
                      wormedit::format_exact_rational(parameter.value).c_str());
    }
    set_grid_points(view, form);
}

// The built-in curves, the ready-made ones, then the user's own Lua.
auto curve_combo(nk_context* context, const wormedit::ui::compose_recipe_form_view_t& view, form_t& form) -> edit_t {
    using curve_t = wormedit::sv_recipe_curve_t;
    static const auto choices = [] {
        std::vector<std::pair<const char*, curve_choice_t>> list;
        for (std::size_t index = 0; index + 1 < curve_labels.size(); ++index)
            list.push_back({curve_labels[index], {.curve = static_cast<curve_t>(index)}});
        list.push_back({"Teleport", {.curve = curve_t::bump, .teleport = true}});
        for (const auto& preset : wormedit::sv_curve_preset_definition_t::all())
            list.push_back({preset.label, {.curve = curve_t::lua_expression, .preset = preset.id}});
        list.push_back({curve_labels.back(), {.curve = curve_t::lua_expression}});
        return list;
    }();
    static const auto names = [] {
        std::vector<const char*> list;
        for (const auto& choice : choices) list.push_back(choice.first);
        return list;
    }();
    const curve_choice_t current{.curve = form.curve,
        .preset = form.curve == curve_t::lua_expression ? form.lua_preset : wormedit::sv_curve_preset_t::custom,
        .teleport = is_teleport(form)};
    const auto selected = static_cast<int>(
        std::ranges::find(choices, current, &std::pair<const char*, curve_choice_t>::second) - choices.begin());
    const auto picked = chrome::safe_combo(context, names.data(), static_cast<int>(names.size()), selected,
                                           static_cast<int>(row_height), nk_vec2(nk_widget_width(context), 320));
    if (picked == selected) return {};
    choose_curve(view, choices[static_cast<std::size_t>(picked)].second, form);
    return edit_t::picked(true);
}

auto render_output_and_curve(nk_context* context, const wormedit::ui::compose_recipe_form_view_t& view, form_t& form)
    -> edit_t {
    label_row(context, "Output",
              "SV scales the chart's scroll speed (osu! SV, StepMania #SCROLLS); Speeds writes StepMania #SPEEDS");
    const auto current = static_cast<int>(std::ranges::find(outputs, form.output) - outputs.begin());
    const auto output = chrome::Segmented{.labels = output_labels.data(), .count = static_cast<int>(output_labels.size()),
        .selected = current, .focused = &state.recipe_editor.recipe_output_focused}.render(context);
    auto edit = edit_t::picked(output != current);
    form.output = outputs[static_cast<std::size_t>(std::clamp(output, 0, static_cast<int>(outputs.size()) - 1))];
    label_row(context, "Curve", "How the value changes across the span");
    return edit | curve_combo(context, view, form);
}

using shape_role_t = wormedit::ui::compose_recipe_shape_role_t;

auto shape_color(shape_role_t role, const wormedit::ui::compose_recipe_form_view_t& view) -> nk_color {
    const bool has_result = view.shape_lines.size() > 1;
    switch (role) {
    case shape_role_t::other: return nk_rgb(132, 147, 200);
    case shape_role_t::selected:
        if (view.previewing) return nk_rgb(255, 196, 98);
        return has_result ? nk_rgb(74, 222, 128) : nk_rgb(214, 226, 255);
    case shape_role_t::result: break;
    }
    return nk_rgb(255, 255, 255);
}

constexpr float shape_gutter = 44.0f;
constexpr nk_color reading_color{240, 198, 116, 255};

struct shape_plot_t {
    nk_context* context;
    nk_command_buffer* canvas;
    struct nk_rect plot;
    const wormedit::ui::compose_recipe_form_view_t& view;

    void draw_line(const wormedit::ui::compose_recipe_shape_line_view_t& line) const;
    void draw_scale(bool is_stack) const;
    void draw_reading() const;

  private:
    [[nodiscard]] auto x_of(double position) const -> float { return plot.x + static_cast<float>(position) * plot.w; }
    [[nodiscard]] auto y_of(double normalized) const -> float {
        return plot.y + (1.0f - static_cast<float>(normalized)) * plot.h;
    }
    [[nodiscard]] auto y_of_value(double value) const -> float {
        const auto span = view.shape_maximum - view.shape_minimum;
        return y_of(span > 0.0 ? (value - view.shape_minimum) / span : 0.5);
    }
    void draw_tick(double value, bool has_line) const;
};

void shape_plot_t::draw_line(const wormedit::ui::compose_recipe_shape_line_view_t& line) const {
    const auto color = shape_color(line.role, view);
    static std::vector<SDL_FPoint> path, piece;
    path.clear();
    for (const auto& point : std::span{view.shape_points}.subspan(line.first, line.count))
        path.push_back({x_of(point.position), y_of(point.value)});
    wormedit::ui::blend_small_steps(path, wormedit::ui::curve_time_axis_t::horizontal);
    const auto stroke = [&](std::span<const SDL_FPoint> points) {
        wormedit::ui::nuklear::stroke_smooth_line(canvas, points, line.role == shape_role_t::result ? 2.5f : 1.5f, color);
    };
    if (line.role == shape_role_t::other) wormedit::ui::for_each_dash(path, piece, stroke);
    else stroke(path);
}

void shape_plot_t::draw_tick(double value, bool has_line) const {
    const auto y = y_of_value(value);
    if (has_line)
        nk_stroke_line(canvas, plot.x, y, plot.x + plot.w, y, 1.0f,
                       value == 1.0 ? chrome::text_faint() : chrome::color(chrome::UiColor::border));
    char text[32]{};
    std::snprintf(text, sizeof(text), "%.3g×", value);
    draw_cell_text(context, nk_rect(plot.x - shape_gutter, y - 8.0f, shape_gutter - metrics::gap_medium, 16.0f), text,
                   NK_TEXT_RIGHT, chrome::color(chrome::UiColor::text_muted));
}

// A stack gets lines at round values; the small plot of one recipe only names its range.
void shape_plot_t::draw_scale(bool is_stack) const {
    const auto minimum = view.shape_minimum, maximum = view.shape_maximum;
    if (is_stack && maximum > minimum) {
        const auto step = wormedit::ui::round_scale_step((maximum - minimum) / 2.0);
        for (auto tick = std::ceil(minimum / step - 1e-6); tick * step <= maximum + step * 1e-6; ++tick)
            draw_tick(tick * step, true);
        return;
    }
    draw_tick(maximum, false);
    if (maximum != minimum) draw_tick(minimum, false);
}

// Where the stack is being read, and the result there.
void shape_plot_t::draw_reading() const {
    if (view.shape_lines.size() < 2 || !view.reading || !view.reading->position) return;
    const auto x = x_of(*view.reading->position);
    nk_stroke_line(canvas, x, plot.y, x, plot.y + plot.h, 1.0f, reading_color);
    const auto y = std::clamp(y_of_value(view.reading->result), plot.y, plot.y + plot.h);
    nk_fill_circle(canvas, nk_rect(x - 4.0f, y - 4.0f, 8.0f, 8.0f), reading_color);
}

// The color of each kind of line, from the left like the labels above it.
void shape_key(nk_context* context, const wormedit::ui::compose_recipe_form_view_t& view) {
    static constexpr std::array<std::pair<std::string_view, shape_role_t>, 3> keys{{{"Result", shape_role_t::result},
        {"This recipe", shape_role_t::selected}, {"Others", shape_role_t::other}}};
    constexpr float swatch = 16.0f;
    nk_layout_row_dynamic(context, metrics::row_text, 1);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID) return;
    auto x = bounds.x;
    const auto y = bounds.y + bounds.h * 0.5f;
    for (const auto& [label, role] : keys) {
        nk_stroke_line(nk_window_get_canvas(context), x, y, x + swatch, y, 2.0f, shape_color(role, view));
        x += swatch + 6.0f;
        const auto width = chrome::text_width(context->style.font, label);
        draw_cell_text(context, nk_rect(x, bounds.y, width + 1.0f, bounds.h), label, NK_TEXT_LEFT,
                       chrome::color(chrome::UiColor::text_muted));
        x += width + metrics::gap_large;
    }
}

// The whole span's values, left to right, with their range labeled. In a stack it also shows the
// other recipes and the result, all on one scale.
void render_shape(nk_context* context, const wormedit::ui::compose_recipe_form_view_t& view) {
    if (view.shape_points.size() < 2) return;
    const bool is_stack = view.shape_lines.size() > 1;
    nk_layout_row_dynamic(context, is_stack ? 116.0f : 48.0f, 1);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID) return;
    auto* canvas = nk_window_get_canvas(context);
    nk_fill_rect(canvas, bounds, metrics::radius_control, chrome::color(chrome::UiColor::surface));
    const shape_plot_t shape{.context = context, .canvas = canvas,
        .plot = nk_rect(bounds.x + shape_gutter, bounds.y + 10.0f, std::max(0.0f, bounds.w - shape_gutter - 10.0f),
                        bounds.h - 20.0f),
        .view = view};
    shape.draw_scale(is_stack);
    for (const auto& line : view.shape_lines) shape.draw_line(line);
    shape.draw_reading();
    if (is_stack) shape_key(context, view);
}

constexpr std::array<const char*, 2> jump_labels{"First", "Last"};

auto teleport_values(nk_context* context, form_t& form) -> edit_t {
    const auto was_last = form.bump_end == bump_end_t::last ? 1 : 0;
    auto edit = labeled_rational(context, "Freeze", "The speed between jumps; lower looks more frozen",
                                 form.bump_y, value_step);
    edit |= labeled_rational(context, "Jump lasts",
        "The jump's share of each repeat, from 0 to 1. Shorter is snappier but faster; 1/11 at a 0.1 freeze needs 10x",
        form.bump_length, span_step);
    label_row(context, "Jump", "First: leaps off each note, then freezes. Last: freezes, then leaps to the next note");
    const auto is_last = chrome::Segmented{.labels = jump_labels.data(), .count = static_cast<int>(jump_labels.size()),
                                           .selected = was_last}.render(context);
    edit |= edit_t::picked(is_last != was_last);
    form.bump_end = is_last ? bump_end_t::last : bump_end_t::first;
    const auto start = is_last ? last_bump_start(form) : wormedit::signed_rational_t{0, 1};
    if (edit.changed && start)
        set_rational(form.bump_start, wormedit::format_exact_rational(*start).c_str());
    return edit;
}

constexpr std::array<const char*, 4> repeat_labels{"Off", "Every few beats", "Note to note", "From each note"};
static_assert(repeat_labels.size() == static_cast<std::size_t>(wormedit::sv_recipe_repeat_kind_t::each_note) + 1);
constexpr auto repeat_hint =
    "Runs the whole curve again and again. The note choices use every note in the recipe's area and follow your edits";

auto repeats_by_itself(const form_t& form) -> bool {
    return form.curve == wormedit::sv_recipe_curve_t::lua_expression &&
           form.lua_preset != wormedit::sv_curve_preset_t::custom;
}

// Impulses and repeats exclude each other, so only one of them is offered.
auto repeat_values(nk_context* context, const wormedit::ui::compose_recipe_form_view_t& view, form_t& form)
    -> edit_t {
    if (repeats_by_itself(form) || !form.impulses.empty()) return {};
    label_row(context, "Repeat", repeat_hint);
    const auto current = static_cast<int>(form.repeat);
    const auto picked = chrome::safe_combo(context, repeat_labels.data(), static_cast<int>(repeat_labels.size()),
                                           current, static_cast<int>(row_height), nk_vec2(nk_widget_width(context), 160));
    auto edit = edit_t::picked(picked != current);
    if (edit.changed && form.repeat == wormedit::sv_recipe_repeat_kind_t::none) set_grid_points(view, form);
    form.repeat = static_cast<wormedit::sv_recipe_repeat_kind_t>(picked);
    if (form.repeat == wormedit::sv_recipe_repeat_kind_t::beats || form.repeat == wormedit::sv_recipe_repeat_kind_t::each_note)
        edit |= labeled_rational(context, "Length (beats)",
            "How long one repeat lasts; from a note, it stops early at the next note", form.repeat_beats, length_step);
    return edit;
}

auto curve_values(nk_context* context, form_t& form) -> edit_t {
    if (is_teleport(form)) return teleport_values(context, form);
    switch (form.curve) {
    case wormedit::sv_recipe_curve_t::constant:
        return labeled_rational(context, "Value", "The multiplier across the whole span", form.value_from, value_step);
    case wormedit::sv_recipe_curve_t::linear:
        return phrase_rationals(context, "From", "to", "The value at the start and at the end of the span",
                                form.value_from, form.value_to, value_step);
    case wormedit::sv_recipe_curve_t::exponential: {
        auto edit = phrase_rationals(context, "From", "to", "The value at the start and at the end of the span",
                                     form.value_from, form.value_to, value_step);
        edit |= labeled_rational(context, "Bend",
            "0 is a straight line; above 0 starts slow and ends fast, below 0 the reverse", form.shape, bend_step);
        return edit;
    }
    case wormedit::sv_recipe_curve_t::bump: {
        auto edit = labeled_rational(context, "Bump value", "The value inside the bump", form.bump_x, value_step);
        edit |= labeled_rational(context, "Base value", "The value everywhere else", form.bump_y, value_step);
        edit |= phrase_rationals(context, "Bump at", "for",
            "Where the bump starts and how long it lasts, as fractions of the span (0 to 1)",
            form.bump_start, form.bump_length, span_step);
        return edit;
    }
    case wormedit::sv_recipe_curve_t::lua_expression:
        break;
    }
    return {};
}

constexpr std::array<const char*, 2> after_end_labels{"Chart SV", "Keep last"};
static_assert(after_end_labels.size() == static_cast<std::size_t>(wormedit::sv_recipe_after_end_t::keep_last) + 1);

auto after_end_values(nk_context* context, form_t& form) -> edit_t {
    label_row(context, "After end",
              "Chart SV: the chart's own speed returns. Keep last: the recipe's last value stays until the next recipe or SV event");
    const auto current = static_cast<int>(form.after_end);
    const auto chosen = chrome::Segmented{.labels = after_end_labels.data(),
        .count = static_cast<int>(after_end_labels.size()), .selected = current}.render(context);
    form.after_end = static_cast<wormedit::sv_recipe_after_end_t>(chosen);
    return edit_t::picked(chosen != current);
}

// ---- Points ------------------------------------------------------------------------------------

enum class points_mode_t { count, grid, automatic };
constexpr std::array<const char*, 3> points_labels{"Count", "Grid", "Auto"};

auto points_mode(const form_t& form) -> points_mode_t {
    if (form.sampling_mode == wormedit::sv_recipe_sampling_mode_t::adaptive) return points_mode_t::automatic;
    return form.fixed_extent == wormedit::ui::timing_recipe_fixed_extent_t::step_rows ? points_mode_t::grid
                                                                                     : points_mode_t::count;
}

void set_points_mode(form_t& form, points_mode_t mode) {
    form.sampling_mode = mode == points_mode_t::automatic ? wormedit::sv_recipe_sampling_mode_t::adaptive
                                                          : wormedit::sv_recipe_sampling_mode_t::fixed;
    form.fixed_extent = mode == points_mode_t::grid ? wormedit::ui::timing_recipe_fixed_extent_t::step_rows
                                                    : wormedit::ui::timing_recipe_fixed_extent_t::point_count;
}

// "Every 1/16": the chart's snap grids, plus the stored step when it is none of them.
auto grid_points(nk_context* context, const wormedit::ui::compose_recipe_form_view_t& view, form_t& form) -> edit_t {
    label_row(context, "Every", "One point on each line of this grid");
    static std::vector<std::array<char, 32>> labels;
    static std::vector<const char*> names;
    static std::vector<std::uint64_t> rows;
    labels.clear();
    rows.clear();
    const auto current_rows = wormedit::parse_integer<std::uint64_t>(form.fixed_step_rows).value_or(0);
    for (const auto& option : view.spacing_options) {
        auto& label = labels.emplace_back();
        std::snprintf(label.data(), label.size(), "1/%llu", static_cast<unsigned long long>(option.denominator));
        rows.push_back(option.rows);
    }
    if (std::ranges::find(rows, current_rows) == rows.end()) {
        auto& label = labels.emplace_back();
        std::snprintf(label.data(), label.size(), "%llu rows", static_cast<unsigned long long>(current_rows));
        rows.push_back(current_rows);
    }
    names.clear();
    for (const auto& label : labels) names.push_back(label.data());
    const auto current = static_cast<int>(std::ranges::find(rows, current_rows) - rows.begin());
    const auto choice = chrome::safe_combo(context, names.data(), static_cast<int>(names.size()), current,
                                           static_cast<int>(row_height), nk_vec2(nk_widget_width(context), 200));
    if (choice == current) return {};
    std::snprintf(form.fixed_step_rows, sizeof(form.fixed_step_rows), "%llu",
                  static_cast<unsigned long long>(rows[static_cast<std::size_t>(choice)]));
    return edit_t::picked(true);
}

// Switching to Grid starts on a sixteenth (or the first grid) unless the stored step is a grid.
void default_grid_step(const wormedit::ui::compose_recipe_form_view_t& view, form_t& form) {
    const auto rows = wormedit::parse_integer<std::uint64_t>(form.fixed_step_rows).value_or(0);
    const auto& options = view.spacing_options;
    if (options.empty() || std::ranges::find(options, rows, &wormedit::ui::compose_recipe_spacing_view_t::rows) != options.end())
        return;
    const auto sixteenth = std::ranges::find(options, 16, &wormedit::ui::compose_recipe_spacing_view_t::denominator);
    const auto& chosen = sixteenth != options.end() ? *sixteenth : options.front();
    std::snprintf(form.fixed_step_rows, sizeof(form.fixed_step_rows), "%llu", static_cast<unsigned long long>(chosen.rows));
}

void set_grid_points(const wormedit::ui::compose_recipe_form_view_t& view, form_t& form) {
    set_points_mode(form, points_mode_t::grid);
    default_grid_step(view, form);
}

auto automatic_points(nk_context* context, form_t& form) -> edit_t {
    auto edit = labeled_rational(context, "Max error",
        "Points are added where the curve bends until the result stays this close to it",
        form.tolerance, tolerance_step);
    label_row(context, "Max points", "The most points Auto may use");
    edit |= count_input(context, form.adaptive_max_points, sizeof(form.adaptive_max_points), 2, 8,
                        "The most points Auto may use");
    return edit;
}

auto points_values(nk_context* context, const wormedit::ui::compose_recipe_form_view_t& view, form_t& form) -> edit_t {
    // A repeating step curve needs a point only where its value changes.
    if (form.repeat != wormedit::sv_recipe_repeat_kind_t::none &&
        (form.curve == wormedit::sv_recipe_curve_t::constant || form.curve == wormedit::sv_recipe_curve_t::bump))
        return {};
    label_row(context, "Points",
              "Count: evenly spaced points. Grid: one per grid line. Auto: as many as the curve needs");
    const auto mode = static_cast<int>(points_mode(form));
    const auto chosen = chrome::Segmented{.labels = points_labels.data(), .count = static_cast<int>(points_labels.size()),
        .selected = mode, .focused = &state.recipe_editor.recipe_points_focused}.render(context);
    auto edit = edit_t::picked(chosen != mode);
    set_points_mode(form, static_cast<points_mode_t>(chosen));
    if (edit.changed && points_mode(form) == points_mode_t::grid) default_grid_step(view, form);
    switch (points_mode(form)) {
    case points_mode_t::count:
        label_row(context, "Count", "Evenly spaced points across the span, ends included");
        edit |= count_input(context, form.fixed_point_count, sizeof(form.fixed_point_count), 2, 1,
                            "Evenly spaced points across the span, ends included");
        break;
    case points_mode_t::grid: edit |= grid_points(context, view, form); break;
    case points_mode_t::automatic: edit |= automatic_points(context, form); break;
    }
    return edit;
}

constexpr std::array<const char*, 2> transition_units{"Beats", "Seconds"};

auto transition_values(nk_context* context, form_t& form) -> edit_t {
    if (form.output != wormedit::sv_recipe_output_t::speeds) return {};
    begin_field_row(context, {fill, fill});
    hint_label(context, "Transition", "How long each speed change takes to reach its value");
    auto edit = rational_input(context, form.transition_duration, length_step,
                               "How long each speed change takes to reach its value");
    const auto unit = chrome::Segmented{.labels = transition_units.data(), .count = 2,
        .selected = form.transition_is_seconds ? 1 : 0}.render(context);
    edit |= edit_t::picked(unit != (form.transition_is_seconds ? 1 : 0));
    form.transition_is_seconds = unit == 1;
    return edit;
}

// ---- Adjust (postprocess stages) ---------------------------------------------------------------

using postprocess_kind_t = wormedit::sv_recipe_postprocess_kind_t;
constexpr std::array<const char*, 3> normalization_labels{"Displacement", "Distance", "Average"};
constexpr std::array<const char*, 2> balance_labels{"Inside", "Outside"};

auto stage_label(postprocess_kind_t kind) -> const char* {
    switch (kind) {
    case postprocess_kind_t::multiply: return "Multiply by";
    case postprocess_kind_t::normalize: return "Normalize to";
    case postprocess_kind_t::balance_bump: return "Balance to";
    }
    return "";
}

auto stage_tooltip(postprocess_kind_t kind) -> const char* {
    switch (kind) {
    case postprocess_kind_t::multiply: return "Scales every value by this factor";
    case postprocess_kind_t::normalize:
        return "Scales the curve so the span travels this many times as far as it would without the recipe";
    case postprocess_kind_t::balance_bump:
        return "Sets the inside or outside value so the span travels this many times as far as it would without the recipe";
    }
    return "";
}

// The stage's setting under its value: what Normalize keeps, or which side Balance solves.
auto stage_option(nk_context* context, wormedit::ui::timing_recipe_postprocess_form_t& stage) -> edit_t {
    if (stage.kind == postprocess_kind_t::multiply) return {};
    const bool normalize = stage.kind == postprocess_kind_t::normalize;
    label_row(context, normalize ? "Measure" : "Solve",
              normalize ? "Distance counts reversed travel as forward; Displacement and Average keep its sign"
                        : "Which value Balance changes");
    if (normalize) {
        const auto mode = chrome::safe_combo(context, normalization_labels.data(), 3, static_cast<int>(stage.mode),
                                             static_cast<int>(row_height), nk_vec2(nk_widget_width(context), 120));
        const auto edit = edit_t::picked(mode != static_cast<int>(stage.mode));
        stage.mode = static_cast<wormedit::sv_recipe_normalization_t>(mode);
        return edit;
    }
    // Solving x changes the bump's own value (inside); y the base value (outside).
    const auto current = stage.solve == wormedit::sv_recipe_bump_solve_t::x ? 0 : 1;
    const auto side = chrome::Segmented{.labels = balance_labels.data(), .count = 2, .selected = current}.render(context);
    stage.solve = side == 0 ? wormedit::sv_recipe_bump_solve_t::x : wormedit::sv_recipe_bump_solve_t::y;
    return edit_t::picked(side != current);
}

// One stage: its value with a remove button, then its option. True in `removed` when removed.
auto stage_fields(nk_context* context, wormedit::ui::timing_recipe_postprocess_form_t& stage, bool& removed) -> edit_t {
    nk_layout_row_template_begin(context, row_height);
    nk_layout_row_template_push_static(context, 90.0f);
    nk_layout_row_template_push_dynamic(context);
    chrome::IconButton::layout_columns(context, 1, 28.0f);
    nk_layout_row_template_end(context);
    hint_label(context, stage_label(stage.kind), stage_tooltip(stage.kind));
    auto edit = rational_input(context, stage.value, value_step, stage_tooltip(stage.kind));
    removed = chrome::IconButton{.glyph = wormedit::ui::lucide::Glyph::x, .tooltip = "Remove this adjustment"}.render(context);
    edit |= edit_t::picked(removed);
    if (!removed) edit |= stage_option(context, stage);
    return edit;
}

auto add_stage_menu(nk_context* context, form_t& form) -> edit_t {
    if (form.postprocess.size() >= wormedit::maximum_sv_recipe_postprocess_stages) return {};
    const bool bump = form.curve == wormedit::sv_recipe_curve_t::bump;
    if (!chrome::safe_combo_begin_label(context, "Add…", nk_vec2(nk_widget_width(context), (bump ? 3.0f : 2.0f) * 28.0f + 16.0f)))
        return {};
    nk_layout_row_dynamic(context, metrics::menu_item_height, 1);
    std::optional<postprocess_kind_t> added;
    if (chrome::menu_item(context, "Multiply", nullptr, false, true)) added = postprocess_kind_t::multiply;
    if (chrome::menu_item(context, "Normalize", nullptr, false, true)) added = postprocess_kind_t::normalize;
    if (bump && chrome::menu_item(context, "Balance bump", nullptr, false, true)) added = postprocess_kind_t::balance_bump;
    chrome::safe_combo_end(context);
    if (!added) return {};
    auto& stage = form.postprocess.emplace_back(wormedit::ui::timing_recipe_postprocess_form_t{.kind = *added});
    set_rational(stage.value, "1");
    return edit_t::picked(true);
}

auto adjust_values(nk_context* context, form_t& form) -> edit_t {
    label_row(context, "Adjust", "Steps applied to the sampled values, top to bottom");
    auto edit = add_stage_menu(context, form);
    for (std::size_t index = 0; index < form.postprocess.size();) {
        bool removed = false;
        edit |= stage_fields(context, form.postprocess[index], removed);
        if (removed) form.postprocess.erase(form.postprocess.begin() + static_cast<std::ptrdiff_t>(index));
        else ++index;
    }
    return edit;
}

// ---- Impulses ------------------------------------------------------------------------------------

auto impulse_row(nk_context* context, wormedit::ui::timing_recipe_impulse_form_t& impulse, bool& removed) -> edit_t {
    nk_layout_row_template_begin(context, row_height);
    nk_layout_row_template_push_static(context, 22.0f);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_push_static(context, 34.0f);
    nk_layout_row_template_push_dynamic(context);
    chrome::IconButton::layout_columns(context, 1, 28.0f);
    nk_layout_row_template_end(context);
    hint_label(context, "At", "Where the impulse sits, as a fraction of the span (0 to 1)");
    auto edit = rational_input(context, impulse.at, span_step, "Where the impulse sits, as a fraction of the span (0 to 1)");
    hint_label(context, "Area", "The signed jump in distance, in spans at value 1");
    edit |= rational_input(context, impulse.area, value_step, "The signed jump in distance, in spans at value 1");
    removed = chrome::IconButton{.glyph = wormedit::ui::lucide::Glyph::x, .tooltip = "Remove this impulse"}.render(context);
    return edit | edit_t::picked(removed);
}

auto impulse_values(nk_context* context, form_t& form) -> edit_t {
    if (form.repeat != wormedit::sv_recipe_repeat_kind_t::none) return {};
    char title[48]{};
    std::snprintf(title, sizeof(title), "Impulses (%zu)", form.impulses.size());
    static constexpr char key[] = "recipe-impulses";
    if (!nk_tree_push_hashed(context, NK_TREE_TAB, title, NK_MINIMIZED, key, sizeof(key) - 1, 0)) return {};
    edit_t edit;
    for (std::size_t index = 0; index < form.impulses.size();) {
        bool removed = false;
        edit |= impulse_row(context, form.impulses[index], removed);
        if (removed) form.impulses.erase(form.impulses.begin() + static_cast<std::ptrdiff_t>(index));
        else ++index;
    }
    edit |= labeled_rational(context, "Box width (ms)", "Each impulse is written as a short box this wide",
                             form.finite_box_width_milliseconds, length_step);
    nk_layout_row_dynamic(context, row_height, 1);
    if (chrome::Button{.label = "Add impulse",
                       .enabled = form.impulses.size() < wormedit::maximum_sv_recipe_impulses}.render(context)) {
        auto& impulse = form.impulses.emplace_back();
        set_rational(impulse.at, "0");
        set_rational(impulse.area, "1");
        edit |= edit_t::picked(true);
    }
    nk_tree_pop(context);
    return edit;
}

// ---- Lua ---------------------------------------------------------------------------------------

auto text_field(nk_context* context, const char* label, char* buffer, int capacity) -> edit_t {
    label_row(context, label, nullptr);
    const std::string before{buffer};
    const auto flags = chrome::worm_ui_nuklear_text_field(context, edit_flags, buffer,
                                                          capacity, nk_filter_default);
    return {.changed = before != buffer, .settled = (flags & (NK_EDIT_COMMITED | NK_EDIT_DEACTIVATED)) != 0};
}

wormedit::ui::file_dialog_slot_t module_picker;
struct module_picker_origin_t { std::uint64_t project{}, chart{}, revision{}, recipe{}; };
module_picker_origin_t module_picker_origin;
std::string module_picker_error;

void SDLCALL module_picked(void* userdata, const char* const* paths, int) {
    const auto generation = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(userdata));
    const bool cancelled = paths && !paths[0];
    module_picker.complete(generation, paths && paths[0] ? std::string{paths[0]} : std::string{},
        paths ? std::string{} : std::string{SDL_GetError()}, cancelled);
}

void open_module_picker(const wormedit::ui::compose_view_t& view) {
    const auto generation = module_picker.begin();
    if (!generation) return;
    module_picker_origin = {view.project_id.value, view.chart_id.value, view.document_revision,
                            view.recipe_form->recipe_id.value};
    static constexpr SDL_DialogFileFilter filter{"Lua modules", "lua"};
    wormedit::platform::show_open_file_dialog(module_picked, reinterpret_cast<void*>(static_cast<std::uintptr_t>(*generation)),
        SDL_GetKeyboardFocus(), &filter, 1, nullptr, false);
}

auto take_picked_module(const wormedit::ui::compose_view_t& view, form_t& form) -> edit_t {
    auto picked = module_picker.take();
    if (!picked || module_picker_origin.project != view.project_id.value ||
        module_picker_origin.chart != view.chart_id.value || module_picker_origin.revision != view.document_revision ||
        module_picker_origin.recipe != view.recipe_form->recipe_id.value)
        return {};
    if (!*picked) {
        module_picker_error = picked->error().message;
        return {};
    }
    if (picked->value().canceled) return {};
    std::snprintf(form.lua_source_reference, sizeof(form.lua_source_reference), "%s", picked->value().path.c_str());
    form.lua_reload = true;
    module_picker_error.clear();
    return edit_t::picked(true);
}

auto module_file(nk_context* context, const wormedit::ui::compose_view_t& view, form_t& form) -> edit_t {
    auto edit = text_field(context, "Module file", form.lua_source_reference, sizeof(form.lua_source_reference));
    nk_layout_row_dynamic(context, row_height, 2);
    if (chrome::Button{.label = "Choose module…"}.render(context)) open_module_picker(view);
    if (chrome::Button{.label = "Reload", .tooltip = "Read the module file again"}.render(context)) {
        form.lua_reload = true;
        edit |= edit_t::picked(true);
    }
    edit |= take_picked_module(view, form);
    if (!module_picker_error.empty()) {
        nk_layout_row_dynamic(context, 36, 1);
        nk_label_wrap(context, module_picker_error.c_str());
    }
    return edit;
}

auto lua_parameter_row(nk_context* context, wormedit::ui::timing_recipe_lua_parameter_form_t& parameter,
                       bool& removed) -> edit_t {
    nk_layout_row_template_begin(context, row_height);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_push_dynamic(context);
    chrome::IconButton::layout_columns(context, 1, 28.0f);
    nk_layout_row_template_end(context);
    const std::string before{parameter.name};
    const auto flags = chrome::worm_ui_nuklear_text_field(context, edit_flags, parameter.name,
                                                          sizeof(parameter.name), nk_filter_default);
    edit_t edit{.changed = before != parameter.name,
                .settled = (flags & (NK_EDIT_COMMITED | NK_EDIT_DEACTIVATED)) != 0};
    edit |= rational_input(context, parameter.value, value_step, "The parameter's value");
    removed = chrome::IconButton{.glyph = wormedit::ui::lucide::Glyph::x, .tooltip = "Remove this parameter"}.render(context);
    return edit | edit_t::picked(removed);
}

auto lua_parameter_fields(nk_context* context, form_t& form) -> edit_t {
    edit_t edit;
    for (std::size_t index = 0; index < form.lua_parameters.size();) {
        bool removed = false;
        edit |= lua_parameter_row(context, form.lua_parameters[index], removed);
        if (removed) form.lua_parameters.erase(form.lua_parameters.begin() + static_cast<std::ptrdiff_t>(index));
        else ++index;
    }
    nk_layout_row_dynamic(context, row_height, 1);
    if (chrome::Button{.label = "Add parameter", .enabled = form.lua_parameters.size() < 64}.render(context)) {
        auto& parameter = form.lua_parameters.emplace_back();
        std::snprintf(parameter.name, sizeof(parameter.name), "parameter%zu", form.lua_parameters.size());
        set_rational(parameter.value, "0");
        edit |= edit_t::picked(true);
    }
    return edit;
}

auto lua_cycle_fields(nk_context* context, form_t& form) -> edit_t {
    edit_t edit;
    for (auto& count : form.lua_cycles) {
        int value = static_cast<int>(count);
        nk_layout_row_dynamic(context, row_height, 1);
        nk_property_int(context, "Cycle emissions", 1, &value, 4096, 1, 1);
        edit |= edit_t::picked(value != static_cast<int>(count));
        count = static_cast<std::uint32_t>(value);
    }
    nk_layout_row_dynamic(context, row_height, 2);
    if (chrome::Button{.label = "Add cycle", .enabled = form.lua_cycles.size() < 4096}.render(context)) {
        form.lua_cycles.push_back(1);
        edit |= edit_t::picked(true);
    }
    if (chrome::Button{.label = "Remove cycle", .enabled = !form.lua_cycles.empty()}.render(context)) {
        form.lua_cycles.pop_back();
        edit |= edit_t::picked(true);
    }
    return edit;
}

constexpr std::array<const char*, 2> lua_mode_labels{"Pure", "Ordered"};

// A ready-made curve shows its values like a built-in one.
auto preset_fields(nk_context* context, const wormedit::sv_curve_preset_definition_t& preset, form_t& form) -> edit_t {
    edit_t edit;
    for (auto& field : form.lua_parameters) {
        const auto parameter = std::ranges::find(preset.parameters, std::string_view{field.name},
                                                 &wormedit::sv_curve_preset_parameter_t::name);
        if (parameter != preset.parameters.end())
            edit |= labeled_rational(context, parameter->label, parameter->hint, field.value, value_step);
    }
    return edit;
}

auto lua_fields(nk_context* context, const wormedit::ui::compose_view_t& view, form_t& form) -> edit_t {
    if (const auto* preset = wormedit::sv_curve_preset_definition_t::find(form.lua_preset))
        return preset_fields(context, *preset, form);
    auto edit = module_file(context, view, form);
    edit |= text_field(context, "Entry point", form.lua_entry_point, sizeof(form.lua_entry_point));
    label_row(context, "Seed", "Seeds the module's random numbers");
    edit |= count_input(context, form.lua_seed, sizeof(form.lua_seed), 0, 1, "Seeds the module's random numbers");
    label_row(context, "Execution", "Pure: each point on its own. Ordered: points in sequence, in cycles");
    const auto mode = static_cast<int>(form.lua_mode);
    const auto chosen = chrome::Segmented{.labels = lua_mode_labels.data(), .count = 2, .selected = mode}.render(context);
    edit |= edit_t::picked(chosen != mode);
    form.lua_mode = static_cast<wormedit::sv_recipe_lua_mode_t>(chosen);
    edit |= lua_parameter_fields(context, form);
    if (form.lua_mode == wormedit::sv_recipe_lua_mode_t::ordered) edit |= lua_cycle_fields(context, form);
    return edit;
}

// ---- Feedback and commit -----------------------------------------------------------------------

// Keep the edit buffers on the selected recipe: reload them when the selection changes, and when
// the document moved on after an apply or while nothing was being edited.
void synchronize_buffers(const wormedit::ui::compose_view_t& view) {
    auto& editor = state.recipe_editor;
    const auto& stored = *view.recipe_form;
    const bool selection_changed = editor.recipe_edit_id != stored.recipe_id.value;
    const bool revision_changed = editor.recipe_edit_revision != view.document_revision;
    if (selection_changed || (revision_changed && (!editor.recipe_edit_dirty || editor.recipe_edit_apply_pending))) {
        editor.recipe_edit_form = stored.form;
        editor.recipe_edit_dirty = false;
        editor.recipe_edit_apply_pending = false;
        editor.recipe_edit_commit_pending = false;
    }
    editor.recipe_edit_id = stored.recipe_id.value;
    editor.recipe_edit_revision = view.document_revision;
}

void revert(const ComposeInspectorContext& inspector) {
    auto& editor = state.recipe_editor;
    editor.recipe_edit_form = inspector.view->recipe_form->form;
    editor.recipe_edit_dirty = false;
    editor.recipe_edit_apply_pending = false;
    editor.recipe_edit_commit_pending = false;
    queue(*inspector.view, *inspector.action, WORM_UI_COMPOSE_ACTION_CLEAR_SV_RECIPE_PREVIEW);
}

// Edits preview as they happen and apply, as one undo step, once they settle and the preview of
// the settled values is ready.
void commit_edit(const ComposeInspectorContext& inspector, edit_t edit) {
    const auto& view = *inspector.view;
    auto& editor = state.recipe_editor;
    if (edit.changed) {
        editor.recipe_edit_dirty = true;
        queue(view, *inspector.action, WORM_UI_COMPOSE_ACTION_PREVIEW_SV_RECIPE_FORM);
        editor.recipe_edit_form.lua_reload = false;
    }
    if (edit.settled && editor.recipe_edit_dirty) editor.recipe_edit_commit_pending = true;
    if (!editor.recipe_edit_commit_pending || edit.changed || view.recipe_form->evaluation_busy ||
        editor.recipe_number_drag.dragging || inspector.action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE)
        return;
    editor.recipe_edit_commit_pending = false;
    editor.recipe_edit_apply_pending = true;
    queue(view, *inspector.action, WORM_UI_COMPOSE_ACTION_APPLY_SV_RECIPE_FORM);
}

// One line saying where the edit stands, with Revert while unapplied values are rejected.
void render_status(const ComposeInspectorContext& inspector) {
    const auto& view = *inspector.view;
    auto* context = inspector.context;
    const auto& editor = state.recipe_editor;
    const bool rejected = !view.recipe_form->status_text.empty();
    if (view.recipe_form->evaluation_busy || editor.recipe_edit_commit_pending) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_label_colored(context, editor.recipe_edit_commit_pending ? "Applying…" : "Evaluating…", NK_TEXT_LEFT,
                         chrome::color(chrome::UiColor::text_muted));
    } else if (rejected && editor.recipe_edit_dirty) {
        nk_layout_row_dynamic(context, 36, 1);
        nk_label_colored_wrap(context, view.recipe_form->status_text.data(), wormedit::ui::chrome::destructive_text());
        nk_layout_row_dynamic(context, row_height, 2);
        nk_spacing(context, 1);
        if (chrome::Button{.label = "Revert", .tooltip = "Go back to the stored values"}.render(context))
            revert(inspector);
    } else if (editor.recipe_edit_dirty) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_label_colored(context, "Press Enter or leave the field to apply", NK_TEXT_LEFT,
                         chrome::color(chrome::UiColor::text_muted));
    }
}

void render_lua_preview(nk_context* context, const wormedit::ui::compose_view_t& view, bool lua) {
    if (!lua || view.recipe_form->sampled_points.empty()) return;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_labelf(context, NK_TEXT_LEFT, "%zu points; %zu after combining", view.recipe_form->sampled_points.size(),
              view.recipe_form->composed_point_count);
    if (nk_tree_push(context, NK_TREE_TAB, "Sampled points", NK_MINIMIZED)) {
        for (const auto& point : view.recipe_form->sampled_points) {
            nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
            nk_labelf(context, NK_TEXT_LEFT, "Row %llu: %.8g", static_cast<unsigned long long>(point.absolute_row),
                      point.value);
        }
        nk_tree_pop(context);
    }
}

void render_impulse_preview(nk_context* context, const wormedit::ui::compose_view_t& view) {
    if (view.recipe_form->impulse_boxes.empty()) return;
    if (nk_tree_push(context, NK_TREE_TAB, "Compiled impulse boxes", NK_MINIMIZED)) {
        for (const auto& box : view.recipe_form->impulse_boxes) {
            nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
            nk_labelf(context, NK_TEXT_LEFT, "Rows %llu to %llu (%.6g ms)",
                static_cast<unsigned long long>(box.entry_row), static_cast<unsigned long long>(box.exit_row),
                box.width_milliseconds);
            nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
            nk_labelf(context, NK_TEXT_LEFT, "Area %.8g; error %.3g", box.area, box.area_error);
        }
        nk_tree_pop(context);
    }
}

auto render_values(const ComposeInspectorContext& inspector, form_t& form) -> edit_t {
    const auto& view = *inspector.view;
    auto* context = inspector.context;
    auto edit = render_output_and_curve(context, *view.recipe_form, form);
    render_shape(context, *view.recipe_form);
    const bool lua = form.curve == wormedit::sv_recipe_curve_t::lua_expression;
    edit |= lua ? lua_fields(context, view, form) : curve_values(context, form);
    edit |= after_end_values(context, form);
    edit |= repeat_values(context, *view.recipe_form, form);
    edit |= points_values(context, *view.recipe_form, form);
    edit |= transition_values(context, form);
    edit |= adjust_values(context, form);
    edit |= impulse_values(context, form);
    return edit;
}

} // namespace

auto is_compose_recipe_form_visible(const wormedit::ui::compose_view_t& view) -> bool {
    return view.recipe_form->visible;
}

void render_compose_recipe_form(const ComposeInspectorContext& inspector) {
    const auto& view = *inspector.view;
    auto* context = inspector.context;
    if (!view.recipe_form->visible) {
        state.recipe_editor.recipe_edit_id = 0;
        state.recipe_editor.recipe_edit_dirty = false;
        state.recipe_editor.recipe_edit_commit_pending = false;
        return;
    }
    synchronize_buffers(view);
    render_header(inspector);
    render_stack(inspector);
    auto& form = state.recipe_editor.recipe_edit_form;
    commit_edit(inspector, render_values(inspector, form));
    render_status(inspector);
    render_lua_preview(context, view, form.curve == wormedit::sv_recipe_curve_t::lua_expression);
    render_impulse_preview(context, view);
}
