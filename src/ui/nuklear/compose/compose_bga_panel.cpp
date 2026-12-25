#include "common/file_dialog.h"
#include "ui/frontend/common.h"
#include "ui/frontend/compose_bga_catalog_view.h"
#include "ui/nuklear/chrome/catalog_chrome.h"
#include "ui/nuklear/chrome/catalog_confirmation.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/content_layout.h"
#include "ui/nuklear/chrome/pointer_press.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"
#include "ui/nuklear/chrome/scroll_group.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/nuklear/compose/compose_bga_stack_state.h"
#include "ui/nuklear/compose/compose_bga_panel.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/render/vector_icons.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <nuklear.h>
#include <span>
#include <string>
#include <unordered_map>
#include <wormedit/core/vocabulary.h>
#include "ui/frontend/compose_bga_event_view.h"
namespace {
using wormedit::ui::chrome::IconButton;
using wormedit::ui::chrome::DrawnIconButton;
using wormedit::ui::lucide::Glyph;
using wormedit::ui::theme::UiColor;
using wormedit::ui::compose_bga_catalog_view_t;
using wormedit::ui::nuklear::compose_bga_actions_t;
using wormedit::ui::nuklear::compose_bga_input_t;
namespace icons = wormedit::ui::vector_icons;
struct Texture { SDL_Texture* value{}; std::uint64_t content{}; wormedit::song_id_t project{}; };
SDL_Renderer* renderer{};
std::unordered_map<std::uint64_t, Texture> textures;

struct Picker { std::mutex mutex; bool open{}; wormedit::ui::chrome::PopupContextStamp origin; std::vector<std::string> paths; };
Picker picker;

// What every part of the dock draws from and acts through for one frame.
struct BgaPanel {
    nk_context* context;
    const compose_bga_catalog_view_t& view;
    compose_bga_catalog_state_t& state;
    compose_bga_actions_t& actions;
    compose_bga_input_t& input;
    bool input_available;
    [[nodiscard]] auto is_renumbering() const -> bool {
        return state.bga_renumber_confirmation_open || state.bga_renumber_release_pending;
    }
};

auto is_advance_eligible(std::span<const std::uint64_t> advance_ids, std::uint64_t resource_id) -> bool {
    return std::ranges::find(advance_ids, resource_id) != advance_ids.end();
}
void SDLCALL picked(void*, const char* const* paths, int) {
    std::lock_guard lock{picker.mutex};
    picker.open = false;
    for (std::size_t index = 0; paths && paths[index] && index < wormedit::ui::sound_drop_resource_limit; ++index)
        picker.paths.emplace_back(paths[index]);
}
void open_picker(wormedit::ui::chrome::PopupContextStamp origin) {
    { std::lock_guard lock{picker.mutex};
      if (picker.open) return;
      picker.open = true;
      picker.origin = origin;
      picker.paths.clear(); }
    static const SDL_DialogFileFilter filter{"Images", "png;jpg;jpeg;bmp;gif;tga;ppm"};
    wormedit::platform::show_open_file_dialog(picked, nullptr, SDL_GetKeyboardFocus(), &filter, 1, nullptr, true);
}
void import_picked(const BgaPanel& panel) {
    if (!panel.actions.is_available()) return;
    wormedit::ui::chrome::PopupContextStamp origin;
    std::vector<std::string> paths;
    { std::lock_guard lock{picker.mutex};
      if (picker.paths.empty()) return;
      paths = std::move(picker.paths); picker.paths.clear();
      origin = picker.origin; }
    if (!wormedit::ui::chrome::popup_context_matches(origin,
            wormedit::ui::chrome::PopupContextStamp::from(panel.view.stamp))) {
        return;
    }
    panel.actions.import_files(std::move(paths));
}
auto thumbnail(wormedit::song_id_t project, const wormedit::ui::compose_bga_row_view_t& row) -> SDL_Texture* {
    if (!renderer || row.rgba_pixels.empty() || !row.image_width || !row.image_height ||
        row.image_width > 32 || row.image_height > 32 ||
        row.rgba_pixels.size() != static_cast<std::size_t>(row.image_width) * row.image_height * 4)
        return nullptr;
    if (!textures.contains(row.resource_id.value) && textures.size() >= 128) {
        if (textures.begin()->second.value) SDL_DestroyTexture(textures.begin()->second.value);
        textures.erase(textures.begin());
    }
    auto& entry = textures[row.resource_id.value];
    if (entry.content == row.image_content_id && entry.project == project) return entry.value;
    if (entry.value) SDL_DestroyTexture(entry.value);
    entry = {};
    entry.value = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC,
                                     static_cast<int>(row.image_width), static_cast<int>(row.image_height));
    if (!entry.value) return nullptr;
    if (!SDL_UpdateTexture(entry.value, nullptr, row.rgba_pixels.data(), static_cast<int>(row.image_width * 4))) {
        SDL_DestroyTexture(entry.value); entry.value = nullptr; return nullptr;
    }
    SDL_SetTextureBlendMode(entry.value, SDL_BLENDMODE_BLEND);
    entry.content = row.image_content_id;
    entry.project = project;
    return entry.value;
}

void bga_lane_picker(const BgaPanel& panel, bool blocked) {
    auto* context = panel.context;
    if (blocked) nk_widget_disable_begin(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, "Show BGA lanes", NK_TEXT_LEFT);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    for (const auto& lane : wormedit::editor_bga_lanes) {
        nk_bool visible = panel.view.is_lane_shown(lane.kind);
        if (nk_selectable_text(context, lane.label.data(), static_cast<int>(lane.label.size()),
                               NK_TEXT_CENTERED, &visible))
            panel.input.set_lane_visible(lane.kind, visible);
        if (!blocked && nk_widget_is_hovered(context))
            wormedit::ui::nuklear::tooltip::text(context, lane.visibility_help);
    }
    if (blocked) nk_widget_disable_end(context);
}

void toolbar(const BgaPanel& panel) {
    auto* context = panel.context;
    auto& catalog = panel.state;
    const auto& view = panel.view;
    nk_layout_row_template_begin(context, 27);
    IconButton::layout_columns(context, view.ids_available ? 7 : 5);
    nk_layout_row_template_end(context);
    if (IconButton{Glyph::chevron_right, "Advance after place: arm the next available BGA shown",
                   catalog.bga_auto_increment_on_place}.render(context))
        catalog.bga_auto_increment_on_place = !catalog.bga_auto_increment_on_place;
    if (DrawnIconButton{icons::plus, "Add BGA images (or drop images here)"}.render(context))
        open_picker(wormedit::ui::chrome::PopupContextStamp::from(view.stamp));
    if (DrawnIconButton{icons::trash, "Remove unused BGA resources"}.render(context))
        panel.actions.remove_unused();
    if (DrawnIconButton{icons::select_all, "Select every BGA shown"}.render(context))
        worm_ui_keysound_select_all(catalog.bga_selection, view.matching_ids);
    if (IconButton{Glyph::x, "Clear BGA selection"}.render(context)) worm_ui_keysound_clear(catalog.bga_selection);
    if (view.ids_available) {
        if (IconButton{Glyph::chevrons_left, catalog.bga_sort_by_id ? "Sort by name" : "Sort by BMS ID",
                       catalog.bga_sort_by_id}.render(context)) catalog.bga_sort_by_id = !catalog.bga_sort_by_id;
        if (IconButton{Glyph::rotate_ccw, "Renumber BMS IDs by name"}.render(context))
        {
            wormedit::ui::nuklear::open_catalog_confirmation(
                wormedit::ui::nuklear::catalog_confirmation(catalog), view.stamp,
                catalog.bga_selection.selected);
        }
    }
}
void raise_bga_renumber(const BgaPanel& panel, bool all) {
    if (!panel.actions.renumber(panel.state.bga_renumber_resources, all)) return;
    wormedit::ui::nuklear::close_catalog_confirmation(
        wormedit::ui::nuklear::catalog_confirmation(panel.state));
}
void renumber_confirmation(const BgaPanel& panel) {
    const auto choice = wormedit::ui::nuklear::render_catalog_confirmation(panel.context, panel.view.stamp,
        wormedit::ui::nuklear::catalog_confirmation(panel.state), panel.view.ids_available);
    if (choice) raise_bga_renumber(panel, *choice);
}

constexpr float bga_row_height = 22.0f;

void draw_bga_resource_row(nk_context* context, wormedit::song_id_t project, bool ids_available,
                           const wormedit::ui::compose_bga_row_view_t& value, struct nk_rect bounds,
                           bool highlighted) {
    auto* canvas = nk_window_get_canvas(context);
    if (highlighted) nk_fill_rect(canvas, bounds, 3, wormedit::ui::chrome::color(UiColor::selected));
    const auto tint = wormedit::ui::chrome::color(value.missing ? UiColor::text_muted : UiColor::text);
    const auto clear = nk_rgba(0, 0, 0, 0);
    const auto text = [&](float x, float width, const char* label) {
        nk_draw_text(canvas, nk_rect(bounds.x + x, bounds.y + 3, width, bounds.h - 6),
            label, static_cast<int>(std::strlen(label)), context->style.font, clear, tint);
    };
    text(4, 30, ids_available && value.slot.c_str() ? value.slot.c_str() : "");
    const auto image_bounds = nk_rect(bounds.x + 40, bounds.y + 2, 18, 18);
    if (auto* image = thumbnail(project, value)) {
        const auto handle = nk_image_ptr(image);
        nk_draw_image(canvas, image_bounds, &handle, nk_rgb(255, 255, 255));
    } else nk_fill_rect(canvas, image_bounds, 2, nk_rgb(45, 48, 59));
    text(64, std::max(12.0f, bounds.w - 158), value.name.c_str());
    char uses[24];
    std::snprintf(uses, sizeof(uses), "%llu", static_cast<unsigned long long>(value.use_count));
    text(bounds.w - 86, 32, uses);
    text(bounds.w - 48, 48, value.missing ? "missing" : value.use_count ? "ok" : "unused");
}

void select_bga_row(const BgaPanel& panel, std::size_t index, const wormedit::ui::compose_bga_row_view_t& value) {
    auto& catalog = panel.state;
    const auto modifiers = SDL_GetModState();
    worm_ui_keysound_click(catalog.bga_selection, panel.view.matching_ids, index,
        (modifiers & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) != 0, (modifiers & SDL_KMOD_SHIFT) != 0);
    if (!nk_input_is_mouse_released(&panel.context->input, NK_BUTTON_DOUBLE) || value.missing ||
        !is_advance_eligible(panel.view.advance_ids, catalog.bga_selection.primary)) return;
    panel.input.arm_draw_bga(wormedit::resource_id_t{catalog.bga_selection.primary});
    if (!panel.view.has_shown_lanes())
        panel.input.set_lane_visible(wormedit::visual_event_kind_t::background, true);
}

void row(const BgaPanel& panel, std::size_t index) {
    auto* context = panel.context;
    const auto& view = panel.view;
    if (index < view.first_row || index - view.first_row >= view.rows.size()) return;
    const auto& value = view.rows[index - view.first_row];
    const auto width = nk_window_get_content_region(context).w;
    nk_layout_row_begin(context, NK_STATIC, bga_row_height, 2);
    nk_layout_row_push(context, std::max(32.0f, width - 22 - context->style.window.spacing.x));
    const bool available = panel.input_available && !panel.is_renumbering();
    const auto hovered = nk_widget_is_hovered(context);
    const auto clicked = wormedit::ui::chrome::widget_is_clicked(context, NK_BUTTON_LEFT) && available;
    struct nk_rect bounds{};
    const auto widget = nk_widget(&bounds, context);
    if (widget != NK_WIDGET_INVALID) {
        const auto selected = worm_ui_keysound_is_selected(panel.state.bga_selection, value.resource_id.value);
        draw_bga_resource_row(context, view.stamp.project_id, view.ids_available, value, bounds, selected || hovered);
        if (hovered && available) {
            const auto tip = std::string{value.source_path.c_str() ? value.source_path.c_str() : value.name.c_str()} + "\n" +
                std::to_string(value.use_count) + " stored references. " +
                (value.missing ? "File missing; cannot arm." : "Double-click to arm.");
            wormedit::ui::nuklear::tooltip::text(context, tip);
        }
        if (clicked) select_bga_row(panel, index, value);
    }
    nk_layout_row_push(context, 22);
    const auto tip = value.use_count == 0 ? std::string{"Delete unused resource; keep its file"}
        : "Cannot delete: " + std::to_string(value.use_count) + " stored references";
    const bool deleted = DrawnIconButton{icons::trash, available ? tip.c_str() : nullptr,
        false, available && value.use_count == 0}.render(context);
    if (deleted && available && value.use_count == 0) panel.actions.delete_row(value.resource_id);
    nk_layout_row_end(context);
}

void bga_use_filter(nk_context* context, compose_bga_catalog_state_t& catalog, bool blocked) {
    const auto chosen = wormedit::ui::nuklear::render_catalog_use_filter(context,
        catalog.bga_use_filter, blocked);
    if (chosen) {
        catalog.bga_use_filter = *chosen;
        catalog.bga_first_row = 0;
        nk_group_set_scroll(context, "Compose BGA list", 0, 0);
    }
}

auto is_row_on_page(const compose_bga_catalog_view_t& view, std::size_t index, wormedit::resource_id_t resource)
    -> bool {
    return index >= view.first_row && index - view.first_row < view.rows.size() &&
           view.rows[index - view.first_row].resource_id == resource;
}

void reveal_armed_bga(const BgaPanel& panel) {
    auto* context = panel.context;
    const auto& view = panel.view;
    auto& catalog = panel.state;
    if (!catalog.bga_reveal_primary) return;
    if (std::strcmp(view.search.c_str(), catalog.bga_search.data()) != 0) return;
    const auto matches = std::span(view.matching_ids);
    const auto found = std::ranges::find(matches, catalog.bga_selection.primary);
    if (found == matches.end()) return;
    const auto index = static_cast<std::size_t>(found - matches.begin());
    const auto y = index * static_cast<std::size_t>(bga_row_height + context->style.window.spacing.y);
    nk_group_set_scroll(context, "Compose BGA list", 0, static_cast<nk_uint>(y));
    if (catalog.chip_reveal) {
        if (!is_row_on_page(view, index, catalog.chip_reveal->resource)) return;
        catalog.chip_reveal.reset();
    }
    catalog.bga_reveal_primary = false;
}

void restore_chip_bga_selection(const compose_bga_catalog_view_t& view, compose_bga_catalog_state_t& catalog) {
    const auto& reveal = catalog.chip_reveal;
    if (!reveal) return;
    if (reveal->project != view.stamp.project_id || reveal->chart != view.stamp.chart_id ||
        view.draw_bga_resource != reveal->resource) {
        catalog.chip_reveal.reset();
        catalog.bga_reveal_primary = false;
        return;
    }
    catalog.bga_selection.primary = reveal->resource.value;
    catalog.bga_selection.selected = {reveal->resource.value};
    catalog.bga_reveal_primary = true;
}

void sync_bga_document(const BgaPanel& panel) {
    const auto& view = panel.view;
    auto& catalog = panel.state;
    const auto project = view.stamp.project_id.value;
    if (catalog.bga_project_id != project) {
        catalog.bga_selection = {}; catalog.bga_search.fill(0); catalog.bga_first_row = 0;
        catalog.bga_advance_ids.clear();
        catalog.bga_project_id = project; catalog.bga_chart_id = view.stamp.chart_id.value;
        catalog.bga_revision = view.stamp.document_revision;
        catalog.bga_use_filter = 0;
        catalog.find_uses_open = false;
        worm_ui_nuklear_bga_set_renderer(renderer);
    }
    catalog.bga_chart_id = view.stamp.chart_id.value;
    if (catalog.bga_revision != view.stamp.document_revision) {
        catalog.bga_revision = view.stamp.document_revision;
        const auto all = std::span(view.all_resource_ids);
        worm_ui_keysound_prune(catalog.bga_selection, all);
        if (catalog.armed_from_bga_dock && std::ranges::find(all, panel.input.armed_resource().value) == all.end())
            panel.input.clear_draw_source();
    }
}

void render_bga_usage_rows(const BgaPanel& panel) {
    auto* context = panel.context;
    const auto& uses = panel.view.usage;
    const auto& stamp = panel.view.stamp;
    const wormedit::resource_id_t selected_resource{panel.state.bga_selection.primary};
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    if (uses.song != stamp.project_id || uses.revision != stamp.document_revision || uses.resource != selected_resource) {
        nk_label(context, "Refreshing BGA uses…", NK_TEXT_LEFT);
        return;
    }
    if (!uses.valid) { nk_label(context, "BGA resource unavailable.", NK_TEXT_LEFT); return; }
    const auto summary = uses.truncated
        ? "Showing " + std::to_string(uses.rows.size()) + " of " + std::to_string(uses.total_matching) + " uses"
        : std::to_string(uses.total_matching) + " BGA uses";
    nk_label(context, summary.c_str(), NK_TEXT_LEFT);
    nk_layout_row_dynamic(context, 120, 1);
    struct nk_list_view list{};
    if (!wormedit::ui::chrome::scroll_list_view_begin(context, &list, "BGA resource uses", NK_WINDOW_BORDER, 26,
                            static_cast<int>(std::max<std::size_t>(1, uses.rows.size())))) return;
    for (auto index = list.begin; index < std::min(list.end, static_cast<int>(uses.rows.size())); ++index) {
        const auto& row = uses.rows[static_cast<std::size_t>(index)];
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        if (wormedit::ui::chrome::button_label(context, row.label.c_str()))
            panel.actions.activate_usage({uses.song, uses.revision, uses.resource, uses.asset, row.target});
        if (nk_widget_is_hovered(context)) wormedit::ui::nuklear::tooltip::text(context, row.label.c_str());
    }
    if (uses.rows.empty()) { nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1); nk_label(context, "No BGA uses.", NK_TEXT_LEFT); }
    wormedit::ui::chrome::scroll_list_view_end(&list);
}
void render_bga_usage(const BgaPanel& panel, bool blocked) {
    auto* context = panel.context;
    auto& catalog = panel.state;
    const auto available = (catalog.bga_selection.primary != 0 || catalog.find_uses_open) &&
                           !blocked && panel.input_available;
    if (!available) nk_widget_disable_begin(context);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    if (wormedit::ui::chrome::button_label(context, catalog.find_uses_open ? "Hide uses" : "Find uses") && available)
        catalog.find_uses_open = !catalog.find_uses_open;
    if (catalog.find_uses_open) render_bga_usage_rows(panel);
    if (!available) nk_widget_disable_end(context);
}

void render_bga_list(const BgaPanel& panel, float height) {
    auto* context = panel.context;
    const auto& view = panel.view;
    auto& catalog = panel.state;
    nk_layout_row_dynamic(context, height, 1);
    reveal_armed_bga(panel);
    struct nk_list_view list{};
    const auto matching = std::strcmp(view.search.c_str(), catalog.bga_search.data()) == 0;
    if (!wormedit::ui::chrome::scroll_list_view_begin(context, &list, "Compose BGA list", NK_WINDOW_BORDER, static_cast<int>(bga_row_height),
                          static_cast<int>(std::max<std::size_t>(view.total_matching, 1)))) return;
    catalog.bga_first_row = static_cast<std::size_t>(list.begin);
    catalog.bga_row_limit = static_cast<std::size_t>(std::max(1, list.end - list.begin + 1));
    if (matching) {
        for (auto index = list.begin; index < std::min(list.end, static_cast<int>(view.total_matching)); ++index)
            row(panel, static_cast<std::size_t>(index));
        if (!view.total_matching) { nk_layout_row_dynamic(context, 36, 1); nk_label(context, "No BGA matches. Add or drop images here.", NK_TEXT_LEFT); }
    }
    wormedit::ui::chrome::scroll_list_view_end(&list);
}
}
void worm_ui_nuklear_bga_set_renderer(SDL_Renderer* value) {
    for (const auto& [id, texture] : textures) if (texture.value) SDL_DestroyTexture(texture.value);
    textures.clear(); renderer = value;
}

void worm_ui_nuklear_render_compose_bga(nk_context* context, const compose_bga_catalog_view_t& view,
    compose_bga_catalog_state_t& state, compose_bga_actions_t& actions, compose_bga_input_t& input,
    bool input_available) {
    const BgaPanel panel{context, view, state, actions, input, input_available};
    sync_bga_document(panel);
    const auto bounds = nk_window_get_content_region(context);
    restore_chip_bga_selection(view, state);
    state.bga_list_valid = true;
    state.bga_list_x = bounds.x; state.bga_list_y = bounds.y;
    state.bga_list_width = bounds.w; state.bga_list_height = bounds.h;
    state.bga_shown = view.matching_ids;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, "BGA", NK_TEXT_LEFT);
    import_picked(panel);
    state.bga_advance_ids = view.advance_ids;
    toolbar(panel);
    bga_lane_picker(panel, panel.is_renumbering());
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD, state.bga_search.data(),
        static_cast<int>(state.bga_search.size()), nk_filter_default);
    bga_use_filter(context, state, !input_available || panel.is_renumbering());
    wormedit::ui::nuklear::render_catalog_header(context,
        wormedit::ui::nuklear::catalog_layout_t::bga);
    const auto height = wormedit::ui::layout::remaining_content_height(context,
        {.minimum = 60.0f, .reserved = (view.ids_available ? wormedit::ui::nuklear::catalog_capacity_height + 5.0f : 5.0f) + 30.0f +
                    (state.find_uses_open ? 148.0f : 0.0f)});
    const auto block_list_pointer = panel.is_renumbering();
    if (block_list_pointer) nk_widget_disable_begin(context);
    render_bga_list(panel, height);
    if (block_list_pointer) nk_widget_disable_end(context);
    render_bga_usage(panel, block_list_pointer);
    if (view.ids_available) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        if (wormedit::ui::chrome::button_label(context, "Next free BMP slot") != 0)
            actions.next_free_slot();
    }
    if (view.ids_available)
        wormedit::ui::nuklear::render_catalog_capacity(context,
            {.used = view.ids_used, .total = view.ids_total,
             .largest_free_run = view.largest_free_run});
    renumber_confirmation(panel);
}

namespace {
using wormedit::ui::compose_bga_stack_view_t;

auto is_in_stack(const compose_bga_stack_state_t& state, const wormedit::ui::compose_bga_event_view_t& event) -> bool {
    return event.canvas_row == state.row &&
           wormedit::editor_bga_lane_index(event.kind) ==
           wormedit::editor_bga_lane_index(static_cast<wormedit::visual_event_kind_t>(state.kind));
}

bool bga_stack_is_valid(const compose_bga_stack_view_t& view, const compose_bga_stack_state_t& state) {
    const auto expected = wormedit::ui::chrome::PopupContextStamp{
        state.project_id, state.chart_id, state.revision, 0};
    const auto current = wormedit::ui::chrome::PopupContextStamp::from(view.stamp);
    return view.lane_available &&
        wormedit::ui::chrome::popup_context_matches(expected, current) &&
        std::ranges::any_of(view.events, [&](const auto& event) {
            return is_in_stack(state, event) && event.overlap_count > WORM_UI_COMPOSE_BGA_OVERLAP_STACK_THRESHOLD;
        });
}

bool draw_bga_stack_row(nk_context* context, const wormedit::ui::compose_bga_event_view_t& event,
                        const compose_bga_stack_view_t& view, compose_bga_input_t& input, bool& stack_open) {
    char label[256];
    const auto kind = event.kind == wormedit::visual_event_kind_t::video
        ? "VIDEO" : "BACKGROUND";
    std::snprintf(label, sizeof(label), "#%llu · %s · %s · %s",
        static_cast<unsigned long long>(event.event_id.value),
        kind,
        !event.bmp_id.empty() ? event.bmp_id.data() : "No BMP ID",
        event.name.data() ? event.name.data() : "Missing resource");
    const auto clicked = wormedit::ui::chrome::button_label(context, label);
    if (nk_widget_is_hovered(context)) wormedit::ui::nuklear::tooltip::text(context, label);
    if (!clicked) return false;
    input.click_event(event.event_id, view.stamp);
    stack_open = false;
    return true;
}

void close_bga_stack(compose_bga_stack_state_t& state) {
    state.open = false;
    wormedit::ui::chrome::popup_arm_release(state.release_pending);
}

bool render_bga_stack_list(nk_context* context, const compose_bga_stack_view_t& view,
                           compose_bga_stack_state_t& state, compose_bga_input_t& input) {
    struct nk_list_view list{};
    const auto count = static_cast<int>(std::ranges::count_if(
        view.events, [&](const auto& event) { return is_in_stack(state, event); }));
    nk_layout_row_dynamic(context, 300, 1);
    bool selected_event = false;
    if (!wormedit::ui::chrome::scroll_list_view_begin(context, &list, "BGA overlap events", NK_WINDOW_BORDER, 30,
                           std::max(1, count))) return false;
    int row_index = 0;
    for (const auto& event : view.events) {
        if (!is_in_stack(state, event)) continue;
        if (row_index >= list.begin && row_index < list.end) {
            nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
            selected_event = draw_bga_stack_row(context, event, view, input, state.open) || selected_event;
        }
        ++row_index;
    }
    wormedit::ui::chrome::scroll_list_view_end(&list);
    return selected_event;
}
}

void worm_ui_nuklear_render_bga_stack_picker(nk_context* context, const compose_bga_stack_view_t& view,
    compose_bga_stack_state_t& state, compose_bga_input_t& input) {
    if (wormedit::ui::chrome::popup_update_release_pending(context, state.release_pending)) return;
    if (!state.open) return;
    const auto local_bounds = nk_rect(24, 48, 300, 360 + 2 * wormedit::ui::chrome::menu_padding);
    const auto screen_bounds = wormedit::ui::chrome::popup_screen_bounds(context, local_bounds);
    if (!bga_stack_is_valid(view, state) ||
        wormedit::ui::chrome::popup_dismiss_requested(context, screen_bounds)) {
        close_bga_stack(state);
        wormedit::ui::chrome::dismiss_popup(context, "BGA events at measure", local_bounds);
        return;
    }
    wormedit::ui::chrome::MenuSurface surface{};
    if (!wormedit::ui::chrome::surface_popup_begin(context, "BGA events at measure", local_bounds,
                                                   surface)) {
        close_bga_stack(state);
        return;
    }
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    nk_label(context, "Choose the event to select or edit", NK_TEXT_LEFT);
    const auto selected_event = render_bga_stack_list(context, view, state, input);
    if (selected_event) {
        nk_popup_close(context);
        wormedit::ui::chrome::popup_arm_release(state.release_pending);
    }
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    if (wormedit::ui::chrome::button_label(context, "Close")) {
        close_bga_stack(state);
        nk_popup_close(context);
    }
    wormedit::ui::chrome::surface_popup_end(context, surface);
}
