#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/chrome/pointer_press.h"
#include "ui/nuklear/chrome/color.h"
#include "ui/nuklear/chrome/content_layout.h"
#include "ui/nuklear/compose/compose_layers_panel.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/compose/compose_action_stamp.h"
#include "ui/nuklear/render/lucide_icons.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/render/vector_icons.h"

#include "wormedit/nuklear_config.h"
#include "ui/nuklear/chrome/scroll_group.h"

#include "ui/nuklear/chrome/dialog.h"
#include "ui/nuklear/chrome/text_field.h"

#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>

namespace {

using wormedit::ui::chrome::color;
using wormedit::ui::chrome::IconButton;
using wormedit::ui::lucide::Glyph;
using wormedit::ui::theme::UiColor;
constexpr float row_height = 38.0f;

struct LayersPanel {
    nk_context* context;
    const wormedit::ui::compose_view_t* view;
    wormedit::ui::compose_request_t* compose;
    wormedit::ui::request_stamp_t* stamp;
    worm_ui_nuklear_compose_state_t* state;
};

auto raise(const LayersPanel& panel, WormUiComposeActionKind kind, std::uint64_t id = 0) -> bool {
    if (!wormedit::ui::raise_compose_action(*panel.compose, *panel.stamp, *panel.view, kind))
        return false;
    panel.compose->layer.id.value = id;
    return true;
}

auto layer_menu_blocks_row_input(const LayersPanel& panel) -> bool {
    return wormedit::ui::chrome::context_menu_owns_input(panel.state->layer_editor.layers_menu) ||
           panel.state->layer_editor.layers_menu_input_consumed ||
           panel.state->layer_editor.delete_notes_confirmation_visible ||
           panel.state->layer_editor.unlink_dialog_open;
}

enum class LayerEntryRole { plain, delete_notes, merge_into_first, merge_into_this };

struct LayerMenuEntry {
    const char* label;
    WormUiComposeActionKind kind;
    bool needs_unlocked;
    bool needs_idle;
    LayerEntryRole role{LayerEntryRole::plain};
};

constexpr LayerMenuEntry layer_menu_entries[]{
    {"Rename…", WORM_UI_COMPOSE_ACTION_RENAME_SEMANTIC_LAYER, true, true},
    {"Color…", WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_COLOR, true, true},
    {"", WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_VISIBILITY, false, true},
    {"Solo", WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_SOLO, false, false},
    {"", WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_LOCK, false, true},
    {"Select notes", WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER_NOTES, false, true},
    {"Add/remove selected notes", WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER, true, true},
    {"Stop targeting this layer", WORM_UI_COMPOSE_ACTION_CLEAR_SEMANTIC_LAYER, false, false},
    {"Require filter", WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_REQUIRE_FILTER, true, false},
    {"Exclude filter", WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_EXCLUDE_FILTER, true, false},
    {"Move up", WORM_UI_COMPOSE_ACTION_MOVE_SEMANTIC_LAYER_UP, true, true},
    {"Move down", WORM_UI_COMPOSE_ACTION_MOVE_SEMANTIC_LAYER_DOWN, true, true},
    {"Delete", WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER, true, true},
    {"Delete + unlink", WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER_WITH_MEMBERSHIPS, true, true},
    {"Delete notes in layer…", WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER_NOTES, true, true,
     LayerEntryRole::delete_notes},
    {"", WORM_UI_COMPOSE_ACTION_MERGE_SEMANTIC_LAYERS, true, true, LayerEntryRole::merge_into_first},
    {"", WORM_UI_COMPOSE_ACTION_MERGE_SEMANTIC_LAYERS, true, true, LayerEntryRole::merge_into_this},
};

auto selected_layer_count(const LayersPanel& panel) -> std::size_t {
    return panel.state->layer_editor.multi_selected_layers.size();
}

auto layer_is_multi_selected(const LayersPanel& panel, std::uint64_t id) -> bool {
    const auto& picked = panel.state->layer_editor.multi_selected_layers;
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
    auto& state = *panel.state;
    if (state.layer_editor.layers_menu_layer.layer_id.value == 0) return nullptr;
    state.layer_editor.layers_menu_layer.name = state.layer_editor.layers_menu_layer_name.c_str();
    return &state.layer_editor.layers_menu_layer;
}


auto layer_capture_current(const LayersPanel& panel) -> bool {
    return wormedit::ui::chrome::popup_context_matches(panel.state->layer_editor.layers_menu.stamp,
                                                       wormedit::ui::chrome::PopupContextStamp::from(*panel.view, panel.state->layer_editor.layers_menu.stamp.object_id));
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
    if (layer.layer_id.value == 0 || layer_menu_blocks_row_input(panel) ||
        wormedit::ui::nuklear::frontend::is_compose_input_occluded(*panel.view) || !panel.view->scene_available ||
        wormedit::ui::chrome::popup_panel(context)) return;
    const bool keyboard_open = layer.layer_id.value == wormedit::ui::chrome::context_menu_focused_object() &&
        wormedit::ui::chrome::context_menu_take_open_request(wormedit::ui::chrome::KeyboardContextTarget::layers);
    const bool pointer_open = nk_input_is_mouse_pressed(&context->input, NK_BUTTON_RIGHT) &&
        nk_input_is_mouse_hovering_rect(&context->input, bounds);
    if (!keyboard_open && !pointer_open) return;
    if (!raise(panel, WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER, layer.layer_id.value)) return;
    auto& state = *panel.state;
    wormedit::ui::chrome::context_menu_open(
        state.layer_editor.layers_menu, keyboard_open ? nk_vec2(bounds.x, bounds.y + bounds.h) : context->input.mouse.pos,
        {panel.view->project_id.value, panel.view->chart_id.value, panel.view->document_revision,
         layer.layer_id.value}, keyboard_open);
    state.layer_editor.layers_menu_input_consumed = true;
    state.layer_editor.layers_menu_layer = layer;
    state.layer_editor.layers_menu_layer_name = layer.name.data();
    state.layer_editor.layers_menu_row_index = index;
    state.layer_editor.semantic_layer_name_editor_visible = false;
    state.layer_editor.semantic_layer_color_editor_visible = false;
}

auto layer_entry_reason(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                        const LayerMenuEntry& entry) -> const char* {
    if (!panel.view->scene_available) return "Open a Compose chart";
    if (entry.needs_idle && panel.view->semantic_layer_gesture_active)
        return "Finish or cancel the active Compose gesture";
    if (entry.needs_unlocked && layer.locked) return "Layer is locked";
    if (entry.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER &&
        panel.view->selected_note_count == 0 && panel.view->selected_bgm_event_count == 0)
        return "Select notes or BGM events first";
    if (entry.kind == WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER &&
        (layer.assigned_note_count || layer.assigned_bgm_count))
        return "Layer has assigned objects; use Delete + unlink";
    if (entry.kind == WORM_UI_COMPOSE_ACTION_MOVE_SEMANTIC_LAYER_UP &&
        panel.state->layer_editor.layers_menu_row_index == 0) return "Layer is already first";
    if (entry.kind == WORM_UI_COMPOSE_ACTION_MOVE_SEMANTIC_LAYER_DOWN &&
        panel.state->layer_editor.layers_menu_row_index + 1 >= panel.view->semantic_layer_catalog_count)
        return "Layer is already last";
    if (entry.role == LayerEntryRole::delete_notes &&
        layer.assigned_note_count + layer.assigned_bgm_count - layer.assigned_bgm_with_sound_count == 0)
        return "Layer has no notes to delete";
    if ((entry.role == LayerEntryRole::merge_into_first || entry.role == LayerEntryRole::merge_into_this) &&
        std::ranges::any_of(panel.view->semantic_layers, [&](const auto& row) {
            return row.locked && layer_is_multi_selected(panel, row.layer_id.value); }))
        return "A selected layer is locked";
    return nullptr;
}

auto raise_captured(const LayersPanel& panel, WormUiComposeActionKind kind) -> bool {
    if (!layer_capture_current(panel) ||
        !raise(panel, kind, panel.state->layer_editor.layers_menu.stamp.object_id)) return false;
    panel.stamp->chart_id.value = panel.state->layer_editor.layers_menu.stamp.chart_id;
    panel.stamp->document_revision = panel.state->layer_editor.layers_menu.stamp.revision;
    return true;
}

void start_layer_editor(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                         WormUiComposeActionKind kind) {
    auto& state = *panel.state;
    if (kind == WORM_UI_COMPOSE_ACTION_RENAME_SEMANTIC_LAYER) {
        state.layer_editor.semantic_layer_name.fill('\0');
        std::snprintf(state.layer_editor.semantic_layer_name.data(), state.layer_editor.semantic_layer_name.size(), "%s", layer.name.data());
        state.layer_editor.semantic_layer_name_editor_visible = true;
        state.layer_editor.semantic_layer_name_focus_pending = true;
    } else {
        const auto value = nk_color_cf(nk_rgba(layer.red, layer.green, layer.blue, layer.alpha));
        state.layer_editor.semantic_layer_color = {value.r, value.g, value.b, value.a};
        state.layer_editor.semantic_layer_color_editor_visible = true;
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
    if (entry.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_VISIBILITY)
        return layer.visible ? "Hide" : "Show";
    if (entry.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_LOCK)
        return layer.locked ? "Unlock" : "Lock";
    if (entry.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_SOLO &&
        panel.view->semantic_layer_target.layer_id.value == layer.layer_id.value &&
        panel.view->semantic_layer_solo_active) return "Solo: On";
    return entry.label;
}

void open_delete_notes_confirmation(const LayersPanel& panel) {
    panel.state->layer_editor.delete_notes_confirmation_visible = true;
    panel.state->layer_editor.layer_action_dialog = {};
}

// The destination is the clicked layer, or zero for the first picked layer in chart order.
void raise_merge(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                 bool into_this) {
    auto& editor = panel.state->layer_editor;
    if (!raise_captured(panel, WORM_UI_COMPOSE_ACTION_MERGE_SEMANTIC_LAYERS)) return;
    panel.compose->layer.merge_ids.clear();
    for (const auto id : editor.multi_selected_layers)
        panel.compose->layer.merge_ids.push_back(wormedit::layer_id_t{id});
    panel.compose->layer.merge_destination = into_this ? layer.layer_id : wormedit::layer_id_t{};
    editor.multi_selected_layers.clear();
    editor.multi_selection_anchor = 0;
}

void render_layer_menu_entry(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                             const LayerMenuEntry& entry) {
    if (!wormedit::ui::chrome::context_menu_item(panel.state->layer_editor.layers_menu, panel.context,
                                                 layer_entry_label(panel, layer, entry),
                                                 layer_entry_reason(panel, layer, entry)))
        return;
    if (entry.kind == WORM_UI_COMPOSE_ACTION_RENAME_SEMANTIC_LAYER ||
        entry.kind == WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_COLOR)
        start_layer_editor(panel, layer, entry.kind);
    else if (entry.role == LayerEntryRole::delete_notes)
        open_delete_notes_confirmation(panel);
    else if (entry.role == LayerEntryRole::plain)
        (void)raise_captured(panel, entry.kind);
    else
        raise_merge(panel, layer, entry.role == LayerEntryRole::merge_into_this);
}

void render_layer_menu(const LayersPanel& panel) {
    auto* context = panel.context;
    auto& menu = panel.state->layer_editor.layers_menu;
    if (!menu.open || wormedit::ui::chrome::popup_panel(context)) return;
    const auto* layer = captured_layer(panel);
    if (!layer) {
        wormedit::ui::chrome::context_menu_close(menu, context);
        return;
    }
    const auto rows = layer_entry_count(panel, *layer);
    if (!wormedit::ui::chrome::context_menu_begin(
            menu, context, wormedit::ui::chrome::PopupContextStamp::from(*panel.view, panel.state->layer_editor.layers_menu.stamp.object_id),
            nk_vec2(wormedit::ui::chrome::context_menu_width,
                    wormedit::ui::chrome::context_menu_height(rows))))
        return;
    for (const auto& entry : layer_menu_entries)
        if (merge_entry_visible(panel, *layer, entry)) render_layer_menu_entry(panel, *layer, entry);
    wormedit::ui::chrome::context_menu_end(menu, context);
}

void close_layer_editors(worm_ui_nuklear_compose_state_t& state) {
    state.layer_editor.semantic_layer_name_editor_visible = false;
    state.layer_editor.semantic_layer_name_focus_pending = false;
    state.layer_editor.semantic_layer_color_editor_visible = false;
}

auto layer_editor_allowed(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer)
    -> bool {
    return panel.view->scene_available && !layer.locked && !panel.view->semantic_layer_gesture_active;
}

void render_layer_name_editor(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer) {
    auto* context = panel.context;
    auto& state = *panel.state;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, "Rename layer", NK_TEXT_LEFT);
    const auto allowed = layer_editor_allowed(panel, layer);
    if (!allowed) nk_widget_disable_begin(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    (void)wormedit::ui::chrome::autofocus_text_field(context, static_cast<nk_flags>(NK_EDIT_FIELD) | NK_EDIT_AUTO_SELECT,
        state.layer_editor.semantic_layer_name.data(), static_cast<int>(state.layer_editor.semantic_layer_name.size()),
        nk_filter_default, state.layer_editor.semantic_layer_name_focus_pending);
    if (!allowed) nk_widget_disable_end(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    const auto valid = state.layer_editor.semantic_layer_name[0] != '\0';
    if (!allowed || !valid) nk_widget_disable_begin(context);
    const auto apply = wormedit::ui::chrome::button_label(context, "Apply");
    if (!allowed || !valid) nk_widget_disable_end(context);
    const auto cancel = wormedit::ui::chrome::button_label(context, "Cancel");
    if (apply && allowed && valid && raise_captured(panel, WORM_UI_COMPOSE_ACTION_RENAME_SEMANTIC_LAYER)) {
        panel.compose->layer.name = state.layer_editor.semantic_layer_name.data();
        close_layer_editors(state);
    } else if (cancel) close_layer_editors(state);
}


void render_layer_color_editor(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer) {
    auto* context = panel.context;
    auto& state = *panel.state;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, "Layer color", NK_TEXT_LEFT);
    const auto allowed = layer_editor_allowed(panel, layer);
    if (!allowed) nk_widget_disable_begin(context);
    nk_layout_row_dynamic(context, 110, 1);
    const auto value = nk_color_picker(context, state.layer_editor.semantic_layer_color, NK_RGBA);
    state.layer_editor.semantic_layer_color = {value.r, value.g, value.b, value.a};
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    const auto apply = wormedit::ui::chrome::button_label(context, "Apply");
    if (!allowed) nk_widget_disable_end(context);
    const auto cancel = wormedit::ui::chrome::button_label(context, "Cancel");
    if (apply && allowed && raise_captured(panel, WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_COLOR)) {
        panel.compose->layer.red = wormedit::ui::chrome::unit_to_byte(value.r);
        panel.compose->layer.green = wormedit::ui::chrome::unit_to_byte(value.g);
        panel.compose->layer.blue = wormedit::ui::chrome::unit_to_byte(value.b);
        panel.compose->layer.alpha = wormedit::ui::chrome::unit_to_byte(value.a);
        close_layer_editors(state);
    } else if (cancel) close_layer_editors(state);
}

void render_layer_editors(const LayersPanel& panel) {
    auto& state = *panel.state;
    if (!state.layer_editor.semantic_layer_name_editor_visible && !state.layer_editor.semantic_layer_color_editor_visible) return;
    const auto* layer = captured_layer(panel);
    if (!layer_capture_current(panel) || !layer ||
        nk_input_is_key_pressed(&panel.context->input, NK_KEY_TEXT_RESET_MODE)) {
        close_layer_editors(state);
        return;
    }
    if (state.layer_editor.semantic_layer_name_editor_visible) render_layer_name_editor(panel, *layer);
    if (state.layer_editor.semantic_layer_color_editor_visible) render_layer_color_editor(panel, *layer);
}

auto filter_active(const LayersPanel& panel) -> bool { return !panel.view->semantic_layer_filter.empty(); }

// The edit accepts at most the chart-object cap; preview and commit both use the view's limit.
auto threshold_in_range(const LayersPanel& panel, std::size_t threshold) -> bool {
    return threshold != 0 && threshold <= panel.view->semantic_layer_unlink_threshold_limit;
}

auto parsed_threshold(const LayersPanel& panel) -> std::size_t {
    const std::string_view text{panel.state->layer_editor.unlink_threshold_text.data()};
    std::size_t value{};
    for (const char digit : text) {
        if (digit < '0' || digit > '9') return 0;
        value = value * 10 + static_cast<std::size_t>(digit - '0');
    }
    return value;
}

void open_unlink_dialog(const LayersPanel& panel) {
    auto& editor = panel.state->layer_editor;
    editor.unlink_dialog_open = true;
    editor.unlink_dialog_revision = panel.view->document_revision;
    editor.layer_action_dialog = {};
    editor.unlink_threshold_text.fill('\0');
    std::snprintf(editor.unlink_threshold_text.data(), editor.unlink_threshold_text.size(), "2");
}

// Edits the name filter; the sys state owns the applied text, so a busy action slot just retries.
void render_filter_row(const LayersPanel& panel) {
    auto* context = panel.context;
    auto& editor = panel.state->layer_editor;
    nk_layout_row_template_begin(context, wormedit::ui::metrics::control_compact);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_push_static(context, 24);
    nk_layout_row_template_push_static(context, 76);
    nk_layout_row_template_end(context);
    const bool available = panel.view->scene_available && !layer_menu_blocks_row_input(panel);
    if (!available) nk_widget_disable_begin(context);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(
        context, NK_EDIT_FIELD, editor.layers_filter_text.data(),
        static_cast<int>(editor.layers_filter_text.size()), nk_filter_default);
    const bool has_text = editor.layers_filter_text[0] != '\0';
    if (!has_text) nk_widget_disable_begin(context);
    if (IconButton{Glyph::x, "Clear the layer filter"}.render(context) && has_text)
        editor.layers_filter_text.fill('\0');
    if (!has_text) nk_widget_disable_end(context);
    if (wormedit::ui::chrome::button_label(context, "Unlink…") && available) open_unlink_dialog(panel);
    if (!available) nk_widget_disable_end(context);
    if (panel.view->scene_available && std::string_view{editor.layers_filter_text.data()} != panel.view->semantic_layer_filter &&
        raise(panel, WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_FILTER)) {
        panel.compose->layer.filter = editor.layers_filter_text.data();
        nk_group_set_scroll(context, "Compose layer list", 0, 0);
    }
}

void render_header(const LayersPanel& panel) {
    auto* context = panel.context;
    nk_layout_row_begin(context, NK_DYNAMIC, wormedit::ui::metrics::control_default, 2);
    nk_layout_row_push(context, 0.84f);
    if (filter_active(panel))
        nk_labelf(context, NK_TEXT_LEFT, "Layers  %zu of %zu", panel.view->semantic_layer_total_count,
                  panel.view->semantic_layer_catalog_count);
    else nk_labelf(context, NK_TEXT_LEFT, "Layers  %zu", panel.view->semantic_layer_total_count);
    nk_layout_row_push(context, 0.16f);
    if (!panel.view->scene_available) nk_widget_disable_begin(context);
    if (wormedit::ui::chrome::DrawnIconButton{wormedit::ui::vector_icons::plus, "Add layer"}
            .render(context) && panel.view->scene_available)
        panel.state->layer_editor.layer_creation_request = {
            panel.view->project_id.value, panel.view->chart_id.value, panel.view->document_revision};
    if (!panel.view->scene_available) nk_widget_disable_end(context);
    nk_layout_row_end(context);
    render_filter_row(panel);
}

// Ctrl/Cmd toggles one layer; Shift picks every row between the anchor and this one. Rows inside
// the loaded window resolve here; an end that has scrolled out is resolved by sys against the full
// filtered list (see sync_pending_range). Neither moves the paint target.
void pick_layer_row(const LayersPanel& panel, const wormedit::ui::compose_semantic_layer_view_t& layer,
                    bool toggle) {
    auto& editor = panel.state->layer_editor;
    const auto id = layer.layer_id.value;
    if (toggle) {
        auto& picked = editor.multi_selected_layers;
        const auto found = std::ranges::lower_bound(picked, id);
        if (found == picked.end() || *found != id) picked.insert(found, id);
        else picked.erase(found);
        editor.multi_selection_anchor = id;
        return;
    }
    const auto& rows = panel.view->semantic_layers;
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
                         !wormedit::ui::nuklear::frontend::is_compose_input_occluded(*panel.view) && !layer_menu_blocks_row_input(panel);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID) return;
    if (clicked) {
        panel.state->input_queue.keyboard_focus = false;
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
                              : !panel.view->semantic_layer_paint_mode_active &&
                                    (panel.view->selected_note_count || panel.view->selected_bgm_event_count)
                               ? "Assign selected notes and BGM events to this layer"
                               : layer.name.data());
    const auto modifiers = SDL_GetModState();
    const auto toggle = (modifiers & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0;
    const auto range = (modifiers & SDL_KMOD_SHIFT) != 0;
    if (clicked && panel.view->scene_available && layer.layer_id.value != 0 && (toggle || range)) {
        pick_layer_row(panel, layer, toggle);
    } else if (clicked && panel.view->scene_available && layer.layer_id.value == 0) {
        panel.state->layer_editor.multi_selected_layers.clear();
        (void)raise(panel, WORM_UI_COMPOSE_ACTION_SELECT_NO_SEMANTIC_LAYER);
    } else if (clicked && panel.view->scene_available) {
        panel.state->layer_editor.multi_selected_layers.clear();
        (void)raise(panel, (panel.view->selected_note_count ||
                            panel.view->selected_bgm_event_count) && !layer.locked &&
                            !panel.view->semantic_layer_paint_mode_active
                              ? WORM_UI_COMPOSE_ACTION_APPLY_SEMANTIC_LAYER
                              : WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER, layer.layer_id.value);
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
    const auto row_input_blocked = !panel.view->scene_available || wormedit::ui::nuklear::frontend::is_compose_input_occluded(*panel.view) ||
                                   layer_menu_blocks_row_input(panel);
    if (row_input_blocked) nk_widget_disable_begin(context);
    if (!panel.view->semantic_layer_assist_available) nk_widget_disable_begin(context);
    if (IconButton{Glyph::metronome, layer.assist_tick_enabled ? "Disable layer assist ticks"
                       : "Enable layer assist ticks", layer.assist_tick_enabled}.render(context))
        (void)raise(panel, WORM_UI_COMPOSE_ACTION_TOGGLE_LAYER_ASSIST_TICK, layer.layer_id.value);
    if (!panel.view->semantic_layer_assist_available) nk_widget_disable_end(context);
    if (IconButton{layer.visible ? Glyph::eye : Glyph::eye_off,
                   layer.visible ? "Hide layer" : "Show layer"}.render(context))
        (void)raise(panel, WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_VISIBILITY, layer.layer_id.value);
    if (IconButton{layer.locked ? Glyph::lock : Glyph::lock_open,
                   layer.locked ? "Unlock layer" : "Lock layer"}.render(context))
        (void)raise(panel, WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_LOCK, layer.layer_id.value);
    if (row_input_blocked) nk_widget_disable_end(context);
}

void render_no_layer_row(const LayersPanel& panel) {
    const auto neutral = wormedit::ui::theme::compose(
        wormedit::ui::theme::ComposeColor::semantic_layer_none);
    const wormedit::ui::compose_semantic_layer_view_t layer{
        .layer_id = {0}, .name = "No layer", .red = neutral.r, .green = neutral.g,
        .blue = neutral.b, .alpha = neutral.a,
        .assigned_note_count = panel.view->semantic_layer_unassigned_note_count,
        .visible = true, .locked = false, .selected = panel.view->semantic_layer_target_none,
        .assigned_bgm_count = panel.view->semantic_layer_unassigned_bgm_count};
    nk_layout_row_dynamic(panel.context, row_height, 1);
    render_row_name(panel, layer, 0);
}

void render_list_row(const LayersPanel& panel, int index) {
    if (index == 0) { render_no_layer_row(panel); return; }
    if (panel.view->semantic_layer_total_count == 0) {
        nk_layout_row_dynamic(panel.context, row_height, 1);
        nk_label(panel.context, "No layers match the filter", NK_TEXT_CENTERED);
        return;
    }
    const auto offset = static_cast<std::size_t>(index - 1);
    if (offset < panel.view->semantic_layer_first_row ||
        offset - panel.view->semantic_layer_first_row >= panel.view->semantic_layers.size()) {
        nk_layout_row_dynamic(panel.context, row_height, 1);
        nk_label(panel.context, "", NK_TEXT_LEFT);
        return;
    }
    render_row(panel, panel.view->semantic_layers[offset - panel.view->semantic_layer_first_row]);
}

void render_list(const LayersPanel& panel, float height) {
    auto* context = panel.context;
    // A filter that matches nothing leaves the No layer row and one empty-state row.
    const auto empty_state = filter_active(panel) && panel.view->semantic_layer_total_count == 0;
    const auto total = static_cast<int>(panel.view->semantic_layer_total_count) + 1 + (empty_state ? 1 : 0);
    nk_layout_row_dynamic(context, height, 1);
    struct nk_list_view list{};
    if (!wormedit::ui::chrome::scroll_list_view_begin(context, &list, "Compose layer list", NK_WINDOW_BORDER,
                            static_cast<int>(row_height), total)) return;
    for (int index = list.begin; index < std::min(list.end, total); ++index)
        render_list_row(panel, index);
    const auto first = static_cast<std::size_t>(std::max(0, list.begin - 1));
    const auto end = std::min(static_cast<std::size_t>(std::max(0, std::min(list.end, total) - 1)),
                              panel.view->semantic_layer_total_count);
    const auto count = std::max<std::size_t>(1, end - first);
    if (!panel.state->layer_editor.layers_menu.open && panel.view->semantic_layer_total_count &&
        (first != panel.view->semantic_layer_first_row || count != panel.view->semantic_layers.size()) &&
        raise(panel, WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_WINDOW)) {
        panel.compose->layer.first_row = first;
        panel.compose->layer.row_count = count;
    }
    wormedit::ui::chrome::scroll_list_view_end(&list);
}

void render_delete_notes_dialog(const LayersPanel& panel) {
    auto* context = panel.context;
    auto& editor = panel.state->layer_editor;
    if (!editor.delete_notes_confirmation_visible) return;
    const auto* layer = captured_layer(panel);
    if (!layer_capture_current(panel) || !layer || !panel.view->scene_available) {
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
    if (confirmed && raise_captured(panel, WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER_NOTES))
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
    const auto& view = *panel.view;
    if (!previewed) {
        const auto limit = panel.view->semantic_layer_unlink_threshold_limit;
        if (parsed_threshold(panel) > limit)
            std::snprintf(text.summary, sizeof(text.summary), "Enter a threshold of at most %zu.", limit);
        else std::snprintf(text.summary, sizeof(text.summary), "Enter a threshold of 1 or more.");
        return text;
    }
    std::snprintf(text.summary, sizeof(text.summary), "%zu layer(s), %zu element(s) will be unlinked.",
                  view.semantic_layer_unlink_layer_count, view.semantic_layer_unlink_element_count);
    if (view.semantic_layer_unlink_locked_skipped)
        std::snprintf(text.skipped, sizeof(text.skipped), "%zu locked layer(s) skipped.",
                      view.semantic_layer_unlink_locked_skipped);
    return text;
}

// Returns true when Unlink was pressed while it was allowed.
auto render_unlink_dialog_body(const LayersPanel& panel, bool previewed) -> bool {
    auto* context = panel.context;
    auto& editor = panel.state->layer_editor;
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
    const auto can_unlink = previewed && panel.view->semantic_layer_unlink_layer_count != 0;
    const auto pressed = chrome::dialog_button(dialog, context, "Unlink", chrome::DialogButtonRole::destructive,
                                               can_unlink);
    (void)chrome::dialog_button(dialog, context, "Cancel", chrome::DialogButtonRole::secondary);
    return pressed && can_unlink;
}

void render_unlink_dialog(const LayersPanel& panel) {
    auto& editor = panel.state->layer_editor;
    if (!editor.unlink_dialog_open) return;
    if (!panel.view->scene_available || editor.unlink_dialog_revision != panel.view->document_revision) {
        editor.unlink_dialog_open = false;
        return;
    }
    const auto threshold = parsed_threshold(panel);
    const auto previewed = threshold != 0 && threshold_in_range(panel, threshold) &&
                           panel.view->semantic_layer_unlink_threshold == threshold;
    const bool confirmed = wormedit::ui::chrome::dialog_begin(editor.layer_action_dialog, panel.context,
        "Unlink small layers", "Unlink small layers", {.enter_confirms = false}) &&
        render_unlink_dialog_body(panel, previewed);
    const auto result = wormedit::ui::chrome::dialog_end(editor.layer_action_dialog, panel.context);
    if (confirmed && raise(panel, WORM_UI_COMPOSE_ACTION_UNLINK_SMALL_SEMANTIC_LAYERS)) {
        panel.compose->layer.minimum_elements = threshold;
        editor.unlink_dialog_open = false;
    } else if (result != wormedit::ui::chrome::DialogResult::none && !confirmed) editor.unlink_dialog_open = false;
}

// The preview needs the threshold in sys state; send it whenever it differs, and 0 once closed.
void sync_unlink_threshold(const LayersPanel& panel) {
    const auto parsed = panel.state->layer_editor.unlink_dialog_open ? parsed_threshold(panel) : 0;
    const auto desired = threshold_in_range(panel, parsed) ? parsed : 0;
    if (desired != panel.view->semantic_layer_unlink_threshold && panel.view->scene_available &&
        raise(panel, WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_UNLINK_THRESHOLD))
        panel.compose->layer.minimum_elements = desired;
}

// Applies a Shift-click range that reached past the loaded rows once sys has answered it.
void sync_pending_range(const LayersPanel& panel) {
    auto& editor = panel.state->layer_editor;
    if (editor.pending_range_anchor == 0 || !panel.view->scene_available) return;
    const auto& view = *panel.view;
    // An answer only counts for the revision it was computed at: any edit may have moved layers.
    if (view.semantic_layer_range_anchor.value != editor.pending_range_anchor ||
        view.semantic_layer_range_target.value != editor.pending_range_target ||
        view.semantic_layer_range_revision != view.document_revision) {
        if (raise(panel, WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER_RANGE)) {
            panel.compose->layer.range_anchor = wormedit::layer_id_t{editor.pending_range_anchor};
            panel.compose->layer.range_target = wormedit::layer_id_t{editor.pending_range_target};
        }
        return;
    }
    editor.multi_selected_layers.clear();
    for (const auto id : view.semantic_layer_range_ids) editor.multi_selected_layers.push_back(id.value);
    std::ranges::sort(editor.multi_selected_layers);
    if (editor.multi_selected_layers.empty()) editor.multi_selected_layers = {editor.pending_range_target};
    editor.pending_range_anchor = editor.pending_range_target = 0;
}

void reveal_added_layer(const LayersPanel& panel) {
    auto& state = *panel.state;
    const auto& view = *panel.view;
    if (view.semantic_layer_total_count > state.layer_editor.layers_panel_total_count &&
        view.semantic_layer_target.layer_id.value &&
        view.semantic_layer_target_row >= state.layer_editor.layers_panel_total_count) {
        state.pointer_capture.layer_chip_reveal_id = view.semantic_layer_target.layer_id.value;
        state.pointer_capture.chip_reveal_project = view.project_id.value;
        state.pointer_capture.chip_reveal_chart = view.chart_id.value;
    }
    state.layer_editor.layers_panel_total_count = view.semantic_layer_total_count;
}

} // namespace

void worm_ui_nuklear_dismiss_layer_popup(struct nk_context* context) {
    wormedit::ui::chrome::context_menu_retire(worm_ui_nuklear_compose_state().layer_editor.layers_menu, context);
}

void worm_ui_nuklear_render_compose_layers(struct nk_context* context,
                                           const wormedit::ui::compose_view_t* view,
                                           wormedit::ui::compose_request_t* compose, wormedit::ui::request_stamp_t* stamp,
                                           worm_ui_nuklear_compose_state_t* state) {
    if (!context || !view || !compose || !stamp || !state) return;
    if (state->layer_editor.layers_panel_chart_id != view->chart_id.value ||
        state->layer_editor.layers_panel_project_id != view->project_id.value) {
        state->layer_editor.layers_panel_total_count = view->semantic_layer_total_count;
        state->layer_editor.layers_panel_project_id = view->project_id.value;
        state->layer_editor.layers_panel_chart_id = view->chart_id.value;
        state->layer_editor.multi_selected_layers.clear();
        state->layer_editor.multi_selection_anchor = 0;
        state->layer_editor.pending_range_anchor = state->layer_editor.pending_range_target = 0;
        state->layer_editor.layers_filter_text.fill('\0');
        state->layer_editor.delete_notes_confirmation_visible = false;
        state->layer_editor.unlink_dialog_open = false;
        nk_group_set_scroll(context, "Compose layer list", 0, 0);
    }
    // Before rows: they open the menu, and the opening press must survive to its first begin.
    (void)wormedit::ui::chrome::context_menu_update(state->layer_editor.layers_menu, context);
    const LayersPanel panel{context, view, compose, stamp, state};
    reveal_added_layer(panel);
    render_header(panel);
    render_layer_editors(panel);
    if (view->semantic_layer_filter.empty() && state->pointer_capture.layer_chip_reveal_id &&
        state->pointer_capture.chip_reveal_project == view->project_id.value && state->pointer_capture.chip_reveal_chart == view->chart_id.value &&
        state->pointer_capture.layer_chip_reveal_id == view->semantic_layer_target.layer_id.value) {
        nk_group_set_scroll(context, "Compose layer list", 0,
            static_cast<nk_uint>((view->semantic_layer_target_row + 1) *
                (row_height + context->style.window.spacing.y)));
    }
    state->pointer_capture.layer_chip_reveal_id = 0;
    const auto height = wormedit::ui::layout::remaining_content_height(context,
        {.minimum = 60.0f, .include_spacing = true,
         .clamp_order = wormedit::ui::layout::content_height_clamp_order_t::available_first});
    render_list(panel, height);
    render_layer_menu(panel);
}

void worm_ui_nuklear_render_compose_layer_dialogs(struct nk_context* context,
                                                  const wormedit::ui::compose_view_t* view,
                                                  wormedit::ui::compose_ui_window_t* window,
                                                  worm_ui_nuklear_compose_state_t* state) {
    if (!context || !view || !window || !state) return;
    const LayersPanel panel{context, view, &window->compose, &window->stamp, state};
    render_delete_notes_dialog(panel);
    render_unlink_dialog(panel);
    sync_unlink_threshold(panel);
    sync_pending_range(panel);
}
