#include "ui/nuklear/compose/compose_layers_panel.h"

#include "ui/frontend/compose_semantic_layers_view.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/color.h"
#include "ui/nuklear/chrome/content_layout.h"
#include "ui/nuklear/chrome/dialog.h"
#include "ui/nuklear/chrome/pointer_press.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"
#include "ui/nuklear/chrome/scroll_group.h"
#include "ui/nuklear/chrome/text_field.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/compose/compose_layers_state.h"
#include "ui/nuklear/render/lucide_icons.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/render/vector_icons.h"
#include "wormedit/nuklear_config.h"

#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "ui/frontend/compose_semantic_layer_view.h"

namespace {

using wormedit::ui::chrome::color;
using wormedit::ui::chrome::IconButton;
using wormedit::ui::lucide::Glyph;
using wormedit::ui::theme::UiColor;
constexpr float row_height = 38.0f;

struct LayersPanel {
    nk_context* context;
    const wormedit::ui::compose_semantic_layers_view_t& view;
    const wormedit::ui::nuklear::compose_layers_frame_t& frame;
    compose_layers_state_t& state;
    wormedit::ui::nuklear::compose_layers_actions_t& actions;
};

using wormedit::ui::nuklear::layer_command_t;

auto layer_menu_blocks_row_input(const LayersPanel& panel) -> bool {
    return wormedit::ui::chrome::context_menu_owns_input(panel.state.layers_menu) ||
           panel.state.layers_menu_input_consumed ||
           panel.state.delete_notes_confirmation_visible ||
           panel.state.unlink_dialog_open;
}

enum class LayerEntryRole { plain, delete_notes, merge_into_first, merge_into_this };

struct LayerMenuEntry {
    const char* label;
    layer_command_t command;
    bool needs_unlocked;
    bool needs_idle;
    LayerEntryRole role{LayerEntryRole::plain};
};

constexpr LayerMenuEntry layer_menu_entries[]{
    {"Rename…", layer_command_t::rename, true, true},
    {"Color…", layer_command_t::set_color, true, true},
    {"", layer_command_t::toggle_visibility, false, true},
    {"Solo", layer_command_t::toggle_solo, false, false},
    {"", layer_command_t::toggle_lock, false, true},
    {"Select notes", layer_command_t::select_notes, false, true},
    {"Add/remove selected notes", layer_command_t::toggle_selected_notes, true, true},
    {"Stop targeting this layer", layer_command_t::clear_target, false, false},
    {"Require filter", layer_command_t::toggle_required_filter, true, false},
    {"Exclude filter", layer_command_t::toggle_excluded_filter, true, false},
    {"Move up", layer_command_t::move_up, true, true},
    {"Move down", layer_command_t::move_down, true, true},
    {"Delete", layer_command_t::delete_layer, true, true},
    {"Delete + unlink", layer_command_t::delete_and_unlink, true, true},
    {"Delete notes in layer…", layer_command_t::delete_notes, true, true,
     LayerEntryRole::delete_notes},
    {"", layer_command_t::merge, true, true, LayerEntryRole::merge_into_first},
    {"", layer_command_t::merge, true, true, LayerEntryRole::merge_into_this},
};

auto selected_layer_count(const LayersPanel& panel) -> std::size_t {
    return panel.state.multi_selected_layers.size();
}

auto layer_is_multi_selected(const LayersPanel& panel, std::uint64_t id) -> bool {
    const auto& picked = panel.state.multi_selected_layers;
    return id != 0 && std::ranges::binary_search(picked, id);
}

// Merging is offered on a row that is part of a pick of two or more layers.
auto merge_entry_visible(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                         const LayerMenuEntry& entry) -> bool {
    if (entry.role != LayerEntryRole::merge_into_first && entry.role != LayerEntryRole::merge_into_this)
        return true;
    return selected_layer_count(panel) >= 2 && layer_is_multi_selected(panel, layer.layer_id.value);
}

auto layer_entry_count(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer) -> float {
    return static_cast<float>(std::ranges::count_if(layer_menu_entries, [&](const LayerMenuEntry& entry) {
        return merge_entry_visible(panel, layer, entry);
    }));
}

auto captured_layer(const LayersPanel& panel) -> const wormedit::ui::compose_semantic_layer_view_t* {
    auto& state = panel.state;
    if (state.layers_menu_layer.layer_id.value == 0) return nullptr;
    state.layers_menu_layer.name = state.layers_menu_layer_name.c_str();
    return &state.layers_menu_layer;
}


auto layer_capture_current(const LayersPanel& panel) -> bool {
    return wormedit::ui::chrome::popup_context_matches(
        panel.state.layers_menu.stamp,
        wormedit::ui::chrome::PopupContextStamp::from(panel.frame.stamp, panel.state.layers_menu.stamp.object_id));
}

// Row clicks and buttons act while a scene is open and no modal, popup or dialog covers the dock.
auto row_input_enabled(const LayersPanel& panel) -> bool {
    return panel.frame.scene_available && panel.frame.input_available && !layer_menu_blocks_row_input(panel);
}

void draw_layer_row_text(const LayersPanel& panel,
                         const wormedit::ui::compose_semantic_layer_view_t& layer,
                         struct nk_rect bounds) {
    auto* context = panel.context;
    auto* canvas = nk_window_get_canvas(context);
    const auto text_color = color(layer.selected ? UiColor::selected_text : UiColor::text);
    char label[256];
    std::snprintf(label, sizeof(label), "%s", layer.name.data());
    nk_draw_text(canvas, nk_rect(bounds.x + 20, bounds.y + 3,
                                 std::max(1.0f, bounds.w - 24), 15), label,
                 static_cast<int>(std::strlen(label)), context->style.font,
                 nk_rgba(0, 0, 0, 0), text_color);
    std::snprintf(label, sizeof(label), "%zu objects", layer.assigned_note_count + layer.assigned_bgm_count);
    nk_draw_text(canvas, nk_rect(bounds.x + 20, bounds.y + 20,
                                 std::max(1.0f, bounds.w - 24), 15), label,
                 static_cast<int>(std::strlen(label)), context->style.font,
                 nk_rgba(0, 0, 0, 0), color(UiColor::text_muted));
}

void open_layer_menu(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                      std::size_t index, struct nk_rect bounds) {
    auto* context = panel.context;
    if (layer.layer_id.value == 0 || !row_input_enabled(panel) ||
        wormedit::ui::chrome::popup_panel(context)) return;
    const bool keyboard_open = layer.layer_id.value == wormedit::ui::chrome::context_menu_focused_object() &&
        wormedit::ui::chrome::context_menu_take_open_request(wormedit::ui::chrome::KeyboardContextTarget::layers);
    const bool pointer_open = nk_input_is_mouse_pressed(&context->input, NK_BUTTON_RIGHT) &&
        nk_input_is_mouse_hovering_rect(&context->input, bounds);
    if (!keyboard_open && !pointer_open) return;
    if (!panel.actions.command(layer_command_t::select, layer.layer_id)) return;
    auto& state = panel.state;
    wormedit::ui::chrome::context_menu_open(
        state.layers_menu, keyboard_open ? nk_vec2(bounds.x, bounds.y + bounds.h) : context->input.mouse.pos,
        wormedit::ui::chrome::PopupContextStamp::from(panel.frame.stamp, layer.layer_id.value), keyboard_open);
    state.layers_menu_input_consumed = true;
    state.layers_menu_layer = layer;
    state.layers_menu_layer_name = layer.name.data();
    state.layers_menu_row_index = index;
    state.semantic_layer_name_editor_visible = false;
    state.semantic_layer_color_editor_visible = false;
}

auto layer_entry_reason(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                        const LayerMenuEntry& entry) -> const char* {
    if (!panel.frame.scene_available) return "Open a Compose chart";
    if (entry.needs_idle && panel.view.gesture_active)
        return "Finish or cancel the active Compose gesture";
    if (entry.needs_unlocked && layer.locked) return "Layer is locked";
    if (entry.command == layer_command_t::toggle_selected_notes && !panel.frame.has_selected_objects)
        return "Select notes or BGM events first";
    if (entry.command == layer_command_t::delete_layer &&
        (layer.assigned_note_count || layer.assigned_bgm_count))
        return "Layer has assigned objects; use Delete + unlink";
    if (entry.command == layer_command_t::move_up &&
        panel.state.layers_menu_row_index == 0) return "Layer is already first";
    if (entry.command == layer_command_t::move_down &&
        panel.state.layers_menu_row_index + 1 >= panel.view.catalog_count)
        return "Layer is already last";
    if (entry.role == LayerEntryRole::delete_notes &&
        layer.assigned_note_count + layer.assigned_bgm_count - layer.assigned_bgm_with_sound_count == 0)
        return "Layer has no notes to delete";
    if ((entry.role == LayerEntryRole::merge_into_first || entry.role == LayerEntryRole::merge_into_this) &&
        std::ranges::any_of(panel.view.rows, [&](const auto& row) {
            return row.locked && layer_is_multi_selected(panel, row.layer_id.value); }))
        return "A selected layer is locked";
    return nullptr;
}

// The menu's captured layer, as the id a request names. It is acted on only while the capture
// still matches the frame's document.
auto captured_layer_id(const LayersPanel& panel) -> wormedit::layer_id_t {
    return wormedit::layer_id_t{panel.state.layers_menu.stamp.object_id};
}

auto raise_captured(const LayersPanel& panel, layer_command_t command) -> bool {
    return layer_capture_current(panel) && panel.actions.command(command, captured_layer_id(panel));
}

void start_layer_editor(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                         layer_command_t command) {
    auto& state = panel.state;
    if (command == layer_command_t::rename) {
        state.semantic_layer_name.fill('\0');
        std::snprintf(state.semantic_layer_name.data(), state.semantic_layer_name.size(), "%s", layer.name.data());
        state.semantic_layer_name_editor_visible = true;
        state.semantic_layer_name_focus_pending = true;
    } else {
        const auto value = nk_color_cf(nk_rgba(layer.red, layer.green, layer.blue, layer.alpha));
        state.semantic_layer_color = {value.r, value.g, value.b, value.a};
        state.semantic_layer_color_editor_visible = true;
    }
}

auto layer_entry_label(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                       const LayerMenuEntry& entry) -> const char* {
    static char merge_label[64];
    if (entry.role == LayerEntryRole::merge_into_first || entry.role == LayerEntryRole::merge_into_this) {
        std::snprintf(merge_label, sizeof(merge_label), "Merge %zu into %s", selected_layer_count(panel),
                      entry.role == LayerEntryRole::merge_into_first ? "the first" : "this layer");
        return merge_label;
    }
    if (entry.command == layer_command_t::toggle_visibility)
        return layer.visible ? "Hide" : "Show";
    if (entry.command == layer_command_t::toggle_lock)
        return layer.locked ? "Unlock" : "Lock";
    if (entry.command == layer_command_t::toggle_solo &&
        panel.view.target.layer_id.value == layer.layer_id.value &&
        panel.view.solo_active) return "Solo: On";
    return entry.label;
}

void open_delete_notes_confirmation(const LayersPanel& panel) {
    panel.state.delete_notes_confirmation_visible = true;
    panel.state.layer_action_dialog = {};
}

// The destination is the clicked layer, or zero for the first picked layer in chart order.
void raise_merge(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                 bool into_this) {
    auto& editor = panel.state;
    if (!layer_capture_current(panel) ||
        !panel.actions.merge(captured_layer_id(panel), editor.multi_selected_layers,
                             into_this ? layer.layer_id : wormedit::layer_id_t{})) return;
    editor.multi_selected_layers.clear();
    editor.multi_selection_anchor = 0;
}

void render_layer_menu_entry(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                             const LayerMenuEntry& entry) {
    if (!wormedit::ui::chrome::context_menu_item(panel.state.layers_menu, panel.context,
                                                 layer_entry_label(panel, layer, entry),
                                                 layer_entry_reason(panel, layer, entry)))
        return;
    if (entry.command == layer_command_t::rename ||
        entry.command == layer_command_t::set_color)
        start_layer_editor(panel, layer, entry.command);
    else if (entry.role == LayerEntryRole::delete_notes)
        open_delete_notes_confirmation(panel);
    else if (entry.role == LayerEntryRole::plain)
        (void)raise_captured(panel, entry.command);
    else
        raise_merge(panel, layer, entry.role == LayerEntryRole::merge_into_this);
}

void render_layer_menu(const LayersPanel& panel) {
    auto* context = panel.context;
    auto& menu = panel.state.layers_menu;
    if (!menu.open || wormedit::ui::chrome::popup_panel(context)) return;
    const auto* layer = captured_layer(panel);
    if (!layer) {
        wormedit::ui::chrome::context_menu_close(menu, context);
        return;
    }
    const auto rows = layer_entry_count(panel, *layer);
    if (!wormedit::ui::chrome::context_menu_begin(
            menu, context, wormedit::ui::chrome::PopupContextStamp::from(panel.frame.stamp, menu.stamp.object_id),
            nk_vec2(wormedit::ui::chrome::context_menu_width,
                    wormedit::ui::chrome::context_menu_height(rows))))
        return;
    for (const auto& entry : layer_menu_entries)
        if (merge_entry_visible(panel, *layer, entry)) render_layer_menu_entry(panel, *layer, entry);
    wormedit::ui::chrome::context_menu_end(menu, context);
}

void close_layer_editors(compose_layers_state_t& state) {
    state.semantic_layer_name_editor_visible = false;
    state.semantic_layer_name_focus_pending = false;
    state.semantic_layer_color_editor_visible = false;
}

auto layer_editor_allowed(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer)
    -> bool {
    return panel.frame.scene_available && !layer.locked && !panel.view.gesture_active;
}

void render_layer_name_editor(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer) {
    auto* context = panel.context;
    auto& state = panel.state;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, "Rename layer", NK_TEXT_LEFT);
    const auto allowed = layer_editor_allowed(panel, layer);
    if (!allowed) nk_widget_disable_begin(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    (void)wormedit::ui::chrome::autofocus_text_field(context, static_cast<nk_flags>(NK_EDIT_FIELD) | NK_EDIT_AUTO_SELECT,
        state.semantic_layer_name.data(), static_cast<int>(state.semantic_layer_name.size()),
        nk_filter_default, state.semantic_layer_name_focus_pending);
    if (!allowed) nk_widget_disable_end(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    const auto valid = state.semantic_layer_name[0] != '\0';
    const auto apply = wormedit::ui::chrome::Button{.label = "Apply", .enabled = allowed && valid}.render(context);
    const auto cancel = wormedit::ui::chrome::button_label(context, "Cancel");
    if (apply && allowed && valid && layer_capture_current(panel) &&
        panel.actions.rename(captured_layer_id(panel), state.semantic_layer_name.data())) {
        close_layer_editors(state);
    } else if (cancel) close_layer_editors(state);
}


void render_layer_color_editor(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer) {
    auto* context = panel.context;
    auto& state = panel.state;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, "Layer color", NK_TEXT_LEFT);
    const auto allowed = layer_editor_allowed(panel, layer);
    if (!allowed) nk_widget_disable_begin(context);
    nk_layout_row_dynamic(context, 110, 1);
    const auto value = nk_color_picker(context, state.semantic_layer_color, NK_RGBA);
    state.semantic_layer_color = {value.r, value.g, value.b, value.a};
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    const auto apply = wormedit::ui::chrome::button_label(context, "Apply");
    if (!allowed) nk_widget_disable_end(context);
    const auto cancel = wormedit::ui::chrome::button_label(context, "Cancel");
    if (apply && allowed && layer_capture_current(panel) &&
        panel.actions.set_color(captured_layer_id(panel), wormedit::ui::chrome::unit_to_byte(value.r),
                                wormedit::ui::chrome::unit_to_byte(value.g),
                                wormedit::ui::chrome::unit_to_byte(value.b),
                                wormedit::ui::chrome::unit_to_byte(value.a))) {
        close_layer_editors(state);
    } else if (cancel) close_layer_editors(state);
}

void render_layer_editors(const LayersPanel& panel) {
    auto& state = panel.state;
    if (!state.semantic_layer_name_editor_visible && !state.semantic_layer_color_editor_visible) return;
    const auto* layer = captured_layer(panel);
    if (!layer_capture_current(panel) || !layer ||
        nk_input_is_key_pressed(&panel.context->input, NK_KEY_TEXT_RESET_MODE)) {
        close_layer_editors(state);
        return;
    }
    if (state.semantic_layer_name_editor_visible) render_layer_name_editor(panel, *layer);
    if (state.semantic_layer_color_editor_visible) render_layer_color_editor(panel, *layer);
}

auto filter_active(const LayersPanel& panel) -> bool { return !panel.view.filter.empty(); }

// The edit accepts at most the chart-object cap; preview and commit both use the view's limit.
auto threshold_in_range(const LayersPanel& panel, std::size_t threshold) -> bool {
    return threshold != 0 && threshold <= panel.view.unlink.threshold_limit;
}

auto parsed_threshold(const LayersPanel& panel) -> std::size_t {
    const std::string_view text{panel.state.unlink_threshold_text.data()};
    std::size_t value{};
    for (const char digit : text) {
        if (digit < '0' || digit > '9') return 0;
        value = value * 10 + static_cast<std::size_t>(digit - '0');
    }
    return value;
}

void open_unlink_dialog(const LayersPanel& panel) {
    auto& editor = panel.state;
    editor.unlink_dialog_open = true;
    editor.unlink_dialog_revision = panel.frame.stamp.document_revision;
    editor.layer_action_dialog = {};
    editor.unlink_threshold_text.fill('\0');
    std::snprintf(editor.unlink_threshold_text.data(), editor.unlink_threshold_text.size(), "2");
}

// Edits the name filter; the sys state owns the applied text, so a busy action slot just retries.
void render_filter_row(const LayersPanel& panel) {
    auto* context = panel.context;
    auto& editor = panel.state;
    nk_layout_row_template_begin(context, wormedit::ui::metrics::control_compact);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_push_static(context, 24);
    nk_layout_row_template_push_static(context, 76);
    nk_layout_row_template_end(context);
    const bool available = panel.frame.scene_available && !layer_menu_blocks_row_input(panel);
    if (!available) nk_widget_disable_begin(context);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(
        context, NK_EDIT_FIELD, editor.layers_filter_text.data(),
        static_cast<int>(editor.layers_filter_text.size()), nk_filter_default);
    const bool has_text = editor.layers_filter_text[0] != '\0';
    if (IconButton{Glyph::x, "Clear the layer filter", false, has_text}.render(context))
        editor.layers_filter_text.fill('\0');
    if (wormedit::ui::chrome::button_label(context, "Unlink…") && available) open_unlink_dialog(panel);
    if (!available) nk_widget_disable_end(context);
    if (panel.frame.scene_available && std::string_view{editor.layers_filter_text.data()} != panel.view.filter &&
        panel.actions.set_filter(editor.layers_filter_text.data())) {
        nk_group_set_scroll(context, "Compose layer list", 0, 0);
    }
}

void render_header(const LayersPanel& panel) {
    auto* context = panel.context;
    nk_layout_row_begin(context, NK_DYNAMIC, wormedit::ui::metrics::control_default, 2);
    nk_layout_row_push(context, 0.84f);
    if (filter_active(panel))
        nk_labelf(context, NK_TEXT_LEFT, "Layers  %zu of %zu", panel.view.total_count,
                  panel.view.catalog_count);
    else nk_labelf(context, NK_TEXT_LEFT, "Layers  %zu", panel.view.total_count);
    nk_layout_row_push(context, 0.16f);
    if (wormedit::ui::chrome::DrawnIconButton{wormedit::ui::vector_icons::plus, "Add layer",
        false, panel.frame.scene_available}
            .render(context))
        panel.state.layer_creation_request = {
            panel.frame.stamp.project_id.value, panel.frame.stamp.chart_id.value, panel.frame.stamp.document_revision};
    nk_layout_row_end(context);
    render_filter_row(panel);
}

// Ctrl/Cmd toggles one layer; Shift picks every row between the anchor and this one. Rows inside
// the loaded window resolve here; an end that has scrolled out is resolved by sys against the full
// filtered list (see sync_pending_range). Neither moves the paint target.
void pick_layer_row(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                    bool toggle) {
    auto& editor = panel.state;
    const auto id = layer.layer_id.value;
    if (toggle) {
        auto& picked = editor.multi_selected_layers;
        const auto found = std::ranges::lower_bound(picked, id);
        if (found == picked.end() || *found != id) picked.insert(found, id);
        else picked.erase(found);
        editor.multi_selection_anchor = id;
        return;
    }
    const auto& rows = panel.view.rows;
    const auto anchor = std::ranges::find(rows, editor.multi_selection_anchor,
                                          [](const auto& row) { return row.layer_id.value; });
    if (editor.multi_selection_anchor == 0) {
        editor.multi_selected_layers = {id};
        editor.multi_selection_anchor = id;
        return;
    }
    const auto clicked = std::ranges::find(rows, id, [](const auto& row) { return row.layer_id.value; });
    if (anchor == rows.end() || clicked == rows.end()) {
        editor.pending_range_anchor = editor.multi_selection_anchor;
        editor.pending_range_target = id;
        return;
    }
    editor.pending_range_anchor = editor.pending_range_target = 0;
    const auto [first, last] = std::minmax(anchor, clicked);
    editor.multi_selected_layers.clear();
    for (auto row = first; row <= last; ++row) editor.multi_selected_layers.push_back(row->layer_id.value);
    std::ranges::sort(editor.multi_selected_layers);
}

void render_row_name(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                      std::size_t index) {
    auto* context = panel.context;
    const auto hovered = nk_widget_is_hovered(context);
    const auto clicked = wormedit::ui::chrome::widget_is_clicked(context, NK_BUTTON_LEFT) &&
                         panel.frame.input_available && !layer_menu_blocks_row_input(panel);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID) return;
    if (clicked) {
        panel.actions.release_canvas_keyboard_focus();
        wormedit::ui::chrome::context_menu_focus(wormedit::ui::chrome::KeyboardContextTarget::layers, layer.layer_id.value);
    }
    open_layer_menu(panel, layer, index, bounds);
    auto* canvas = nk_window_get_canvas(context);
    if (layer_is_multi_selected(panel, layer.layer_id.value)) {
        nk_fill_rect(canvas, bounds, 3.0f, color(UiColor::surface_active));
        nk_stroke_rect(canvas, bounds, 3.0f, 1.0f, color(UiColor::accent));
    }
    if (layer.selected) nk_fill_rect(canvas, bounds, 3.0f, color(UiColor::selected));
    else if (hovered) nk_fill_rect(canvas, bounds, 3.0f, color(UiColor::surface_hover));
    nk_fill_circle(canvas, nk_rect(bounds.x + 5, bounds.y + (bounds.h - 8) * 0.5f, 8, 8),
                   nk_rgba(layer.red, layer.green, layer.blue, layer.alpha));
    draw_layer_row_text(panel, layer, bounds);
    if (hovered) wormedit::ui::nuklear::tooltip::text(context, layer.locked ? "Layer is locked; click to choose its target"
                              : !panel.view.paint_mode_active &&
                                    panel.frame.has_selected_objects
                               ? "Assign selected notes and BGM events to this layer"
                               : layer.name.data());
    const auto modifiers = SDL_GetModState();
    const auto toggle = (modifiers & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    const auto range = (modifiers & SDL_KMOD_SHIFT) != 0;
    if (clicked && panel.frame.scene_available && layer.layer_id.value != 0 && (toggle || range)) {
        pick_layer_row(panel, layer, toggle);
    } else if (clicked && panel.frame.scene_available && layer.layer_id.value == 0) {
        panel.state.multi_selected_layers.clear();
        (void)panel.actions.command(layer_command_t::select_none, layer.layer_id);
    } else if (clicked && panel.frame.scene_available) {
        panel.state.multi_selected_layers.clear();
        const auto assigns = panel.frame.has_selected_objects && !layer.locked && !panel.view.paint_mode_active;
        (void)panel.actions.command(assigns ? layer_command_t::apply_to_selection : layer_command_t::select,
                                    layer.layer_id);
    }
}

void render_row(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer) {
    auto* context = panel.context;
    nk_layout_row_template_begin(context, row_height);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_push_static(context, 24);
    nk_layout_row_template_push_static(context, 24);
    nk_layout_row_template_push_static(context, 24);
    nk_layout_row_template_end(context);
    render_row_name(panel, layer, layer.catalog_index);
    const auto row_enabled = row_input_enabled(panel);
    if (IconButton{Glyph::metronome, layer.assist_tick_enabled ? "Disable layer assist ticks"
                       : "Enable layer assist ticks", layer.assist_tick_enabled,
                   row_enabled && panel.view.assist_available}.render(context))
        (void)panel.actions.command(layer_command_t::toggle_assist_tick, layer.layer_id);
    if (IconButton{layer.visible ? Glyph::eye : Glyph::eye_off,
                   layer.visible ? "Hide layer" : "Show layer", false, row_enabled}.render(context))
        (void)panel.actions.command(layer_command_t::toggle_visibility, layer.layer_id);
    if (IconButton{layer.locked ? Glyph::lock : Glyph::lock_open,
                   layer.locked ? "Unlock layer" : "Lock layer", false, row_enabled}.render(context))
        (void)panel.actions.command(layer_command_t::toggle_lock, layer.layer_id);
}

void render_no_layer_row(const LayersPanel& panel) {
    const auto neutral = wormedit::ui::theme::compose(
        wormedit::ui::theme::ComposeColor::semantic_layer_none);
    const wormedit::ui::compose_semantic_layer_view_t layer{
        .layer_id = {0}, .name = "No layer", .red = neutral.r, .green = neutral.g,
        .blue = neutral.b, .alpha = neutral.a,
        .assigned_note_count = panel.view.unassigned_note_count,
        .visible = true, .locked = false, .selected = panel.view.target_none,
        .assigned_bgm_count = panel.view.unassigned_bgm_count};
    nk_layout_row_dynamic(panel.context, row_height, 1);
    render_row_name(panel, layer, 0);
}

void render_list_row(const LayersPanel& panel, int index) {
    if (index == 0) { render_no_layer_row(panel); return; }
    if (panel.view.total_count == 0) {
        nk_layout_row_dynamic(panel.context, row_height, 1);
        nk_label(panel.context, "No layers match the filter", NK_TEXT_CENTERED);
        return;
    }
    const auto offset = static_cast<std::size_t>(index - 1);
    if (offset < panel.view.first_row ||
        offset - panel.view.first_row >= panel.view.rows.size()) {
        nk_layout_row_dynamic(panel.context, row_height, 1);
        nk_label(panel.context, "", NK_TEXT_LEFT);
        return;
    }
    render_row(panel, panel.view.rows[offset - panel.view.first_row]);
}

void render_list(const LayersPanel& panel, float height) {
    auto* context = panel.context;
    // A filter that matches nothing leaves the No layer row and one empty-state row.
    const auto empty_state = filter_active(panel) && panel.view.total_count == 0;
    const auto total = static_cast<int>(panel.view.total_count) + 1 + (empty_state ? 1 : 0);
    nk_layout_row_dynamic(context, height, 1);
    struct nk_list_view list{};
    if (!wormedit::ui::chrome::scroll_list_view_begin(context, &list, "Compose layer list", NK_WINDOW_BORDER,
                            static_cast<int>(row_height), total)) return;
    for (int index = list.begin; index < std::min(list.end, total); ++index)
        render_list_row(panel, index);
    const auto first = static_cast<std::size_t>(std::max(0, list.begin - 1));
    const auto end = std::min(static_cast<std::size_t>(std::max(0, std::min(list.end, total) - 1)),
                              panel.view.total_count);
    const auto count = std::max<std::size_t>(1, end - first);
    if (!panel.state.layers_menu.open && panel.view.total_count &&
        (first != panel.view.first_row || count != panel.view.rows.size()))
        (void)panel.actions.set_window(first, count);
    wormedit::ui::chrome::scroll_list_view_end(&list);
}

void render_delete_notes_dialog(const LayersPanel& panel) {
    auto* context = panel.context;
    auto& editor = panel.state;
    if (!editor.delete_notes_confirmation_visible) return;
    const auto* layer = captured_layer(panel);
    if (!layer_capture_current(panel) || !layer || !panel.frame.scene_available) {
        editor.delete_notes_confirmation_visible = false;
        return;
    }
    const auto silent = layer->assigned_bgm_count - layer->assigned_bgm_with_sound_count;
    char text[384];
    std::snprintf(text, sizeof(text),
                  "Delete %zu notes and %zu BGM events without a sound from \"%s\"? "
                  "%zu BGM events with a sound stay. The layer stays, and you can Undo this.",
                  layer->assigned_note_count, silent, layer->name.data(), layer->assigned_bgm_with_sound_count);
    bool confirmed{};
    if (wormedit::ui::chrome::dialog_begin(editor.layer_action_dialog, context, "Delete notes in layer",
                                           "Delete notes in layer", {.enter_confirms = false})) {
        wormedit::ui::chrome::dialog_text(editor.layer_action_dialog, context, text, context->style.text.color);
        wormedit::ui::chrome::dialog_footer_begin(editor.layer_action_dialog, context, 2, true);
        confirmed = wormedit::ui::chrome::dialog_button(editor.layer_action_dialog, context, "Delete notes",
                                                        wormedit::ui::chrome::DialogButtonRole::destructive);
        (void)wormedit::ui::chrome::dialog_button(editor.layer_action_dialog, context, "Cancel",
                                                  wormedit::ui::chrome::DialogButtonRole::secondary);
    }
    const auto result = wormedit::ui::chrome::dialog_end(editor.layer_action_dialog, context);
    if (confirmed && raise_captured(panel, layer_command_t::delete_notes))
        editor.delete_notes_confirmation_visible = false;
    else if (result != wormedit::ui::chrome::DialogResult::none && !confirmed)
        editor.delete_notes_confirmation_visible = false;
}

struct UnlinkPreviewText {
    char summary[160]{};
    char skipped[64]{};
};

auto unlink_preview_text(const LayersPanel& panel, bool previewed) -> UnlinkPreviewText {
    UnlinkPreviewText text;
    const auto& view = panel.view;
    if (!previewed) {
        const auto limit = panel.view.unlink.threshold_limit;
        if (parsed_threshold(panel) > limit)
            std::snprintf(text.summary, sizeof(text.summary), "Enter a threshold of at most %zu.", limit);
        else std::snprintf(text.summary, sizeof(text.summary), "Enter a threshold of 1 or more.");
        return text;
    }
    std::snprintf(text.summary, sizeof(text.summary), "%zu layer(s), %zu element(s) will be unlinked.",
                  view.unlink.layer_count, view.unlink.element_count);
    if (view.unlink.locked_skipped)
        std::snprintf(text.skipped, sizeof(text.skipped), "%zu locked layer(s) skipped.",
                      view.unlink.locked_skipped);
    return text;
}

// Returns true when Unlink was pressed while it was allowed.
auto render_unlink_dialog_body(const LayersPanel& panel, bool previewed) -> bool {
    auto* context = panel.context;
    auto& editor = panel.state;
    auto& dialog = editor.layer_action_dialog;
    namespace chrome = wormedit::ui::chrome;
    const auto text = unlink_preview_text(panel, previewed);
    chrome::dialog_text(dialog, context,
        "Removes every unlocked layer with fewer elements than this (notes plus BGM events). "
        "The notes stay in the chart without a layer.", context->style.text.color);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    nk_label(context, "Fewer than", NK_TEXT_LEFT);
    (void)chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD, editor.unlink_threshold_text.data(),
        static_cast<int>(editor.unlink_threshold_text.size()), nk_filter_decimal);
    chrome::dialog_text(dialog, context, text.summary, context->style.text.color);
    if (text.skipped[0] != '\0') chrome::dialog_text(dialog, context, text.skipped, context->style.text.color);
    chrome::dialog_footer_begin(dialog, context, 2, true);
    const auto can_unlink = previewed && panel.view.unlink.layer_count != 0;
    const auto pressed = chrome::dialog_button(dialog, context, "Unlink", chrome::DialogButtonRole::destructive,
                                               can_unlink);
    (void)chrome::dialog_button(dialog, context, "Cancel", chrome::DialogButtonRole::secondary);
    return pressed && can_unlink;
}

void render_unlink_dialog(const LayersPanel& panel) {
    auto& editor = panel.state;
    if (!editor.unlink_dialog_open) return;
    if (!panel.frame.scene_available || editor.unlink_dialog_revision != panel.frame.stamp.document_revision) {
        editor.unlink_dialog_open = false;
        return;
    }
    const auto threshold = parsed_threshold(panel);
    const auto previewed = threshold != 0 && threshold_in_range(panel, threshold) &&
                           panel.view.unlink.threshold == threshold;
    const bool confirmed = wormedit::ui::chrome::dialog_begin(editor.layer_action_dialog, panel.context,
        "Unlink small layers", "Unlink small layers", {.enter_confirms = false}) &&
        render_unlink_dialog_body(panel, previewed);
    const auto result = wormedit::ui::chrome::dialog_end(editor.layer_action_dialog, panel.context);
    if (confirmed && panel.actions.unlink_small(threshold)) {
        editor.unlink_dialog_open = false;
    } else if (result != wormedit::ui::chrome::DialogResult::none && !confirmed) editor.unlink_dialog_open = false;
}

// The preview needs the threshold in sys state; send it whenever it differs, and 0 once closed.
void sync_unlink_threshold(const LayersPanel& panel) {
    const auto parsed = panel.state.unlink_dialog_open ? parsed_threshold(panel) : 0;
    const auto desired = threshold_in_range(panel, parsed) ? parsed : 0;
    if (desired != panel.view.unlink.threshold && panel.frame.scene_available)
        (void)panel.actions.set_unlink_threshold(desired);
}

// Applies a Shift-click range that reached past the loaded rows once sys has answered it.
void sync_pending_range(const LayersPanel& panel) {
    auto& editor = panel.state;
    if (editor.pending_range_anchor == 0 || !panel.frame.scene_available) return;
    const auto& view = panel.view;
    // An answer only counts for the revision it was computed at: any edit may have moved layers.
    if (view.range.anchor.value != editor.pending_range_anchor ||
        view.range.target.value != editor.pending_range_target ||
        view.range.revision != panel.frame.stamp.document_revision) {
        (void)panel.actions.select_range(wormedit::layer_id_t{editor.pending_range_anchor},
                                         wormedit::layer_id_t{editor.pending_range_target});
        return;
    }
    editor.multi_selected_layers.clear();
    for (const auto id : view.range.ids) editor.multi_selected_layers.push_back(id.value);
    std::ranges::sort(editor.multi_selected_layers);
    if (editor.multi_selected_layers.empty()) editor.multi_selected_layers = {editor.pending_range_target};
    editor.pending_range_anchor = editor.pending_range_target = 0;
}

void reveal_added_layer(const LayersPanel& panel) {
    auto& state = panel.state;
    const auto& view = panel.view;
    if (view.total_count > state.layers_panel_total_count && view.target.layer_id.value &&
        view.target_row >= state.layers_panel_total_count) {
        state.chip_reveal = compose_layer_chip_reveal_t{
            panel.frame.stamp.project_id.value, panel.frame.stamp.chart_id.value, view.target.layer_id.value};
    }
    state.layers_panel_total_count = view.total_count;
}

// A new chart or project starts the dock from the top with no picks or open dialogs.
void reset_for_document(const LayersPanel& panel) {
    auto& state = panel.state;
    state.layers_panel_total_count = panel.view.total_count;
    state.layers_panel_project_id = panel.frame.stamp.project_id.value;
    state.layers_panel_chart_id = panel.frame.stamp.chart_id.value;
    state.multi_selected_layers.clear();
    state.multi_selection_anchor = 0;
    state.pending_range_anchor = state.pending_range_target = 0;
    state.layers_filter_text.fill('\0');
    state.delete_notes_confirmation_visible = false;
    state.unlink_dialog_open = false;
    nk_group_set_scroll(panel.context, "Compose layer list", 0, 0);
}

// The Draw chip asked to show the paint target; scroll the list to it once.
void scroll_to_revealed_layer(const LayersPanel& panel) {
    auto& reveal = panel.state.chip_reveal;
    if (!reveal) return;
    if (panel.view.filter.empty() && reveal->project == panel.frame.stamp.project_id.value &&
        reveal->chart == panel.frame.stamp.chart_id.value && reveal->layer == panel.view.target.layer_id.value) {
        nk_group_set_scroll(panel.context, "Compose layer list", 0,
            static_cast<nk_uint>((panel.view.target_row + 1) *
                (row_height + panel.context->style.window.spacing.y)));
    }
    reveal.reset();
}

} // namespace

void worm_ui_nuklear_dismiss_layer_popup(struct nk_context* context, compose_layers_state_t& state) {
    wormedit::ui::chrome::context_menu_retire(state.layers_menu, context);
}

void worm_ui_nuklear_render_compose_layers(
    struct nk_context* context, const wormedit::ui::compose_semantic_layers_view_t& view,
    const wormedit::ui::nuklear::compose_layers_frame_t& frame, compose_layers_state_t& state,
    wormedit::ui::nuklear::compose_layers_actions_t& actions) {
    if (!context) return;
    const LayersPanel panel{context, view, frame, state, actions};
    if (state.layers_panel_chart_id != frame.stamp.chart_id.value ||
        state.layers_panel_project_id != frame.stamp.project_id.value)
        reset_for_document(panel);
    // Before rows: they open the menu, and the opening press must survive to its first begin.
    (void)wormedit::ui::chrome::context_menu_update(state.layers_menu, context);
    reveal_added_layer(panel);
    render_header(panel);
    render_layer_editors(panel);
    scroll_to_revealed_layer(panel);
    const auto height = wormedit::ui::layout::remaining_content_height(context,
        {.minimum = 60.0f, .include_spacing = true,
         .clamp_order = wormedit::ui::layout::content_height_clamp_order_t::available_first});
    render_list(panel, height);
    render_layer_menu(panel);
}

void worm_ui_nuklear_render_compose_layer_dialogs(
    struct nk_context* context, const wormedit::ui::compose_semantic_layers_view_t& view,
    const wormedit::ui::nuklear::compose_layers_frame_t& frame, compose_layers_state_t& state,
    wormedit::ui::nuklear::compose_layers_actions_t& actions) {
    if (!context) return;
    const LayersPanel panel{context, view, frame, state, actions};
    render_delete_notes_dialog(panel);
    render_unlink_dialog(panel);
    sync_unlink_threshold(panel);
    sync_pending_range(panel);
}
