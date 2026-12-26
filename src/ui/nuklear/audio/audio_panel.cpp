#include "core/text_util.h"
#include "ui/nuklear/chrome/content_layout.h"
#include "ui/field/rect.h"
#include "ui/nuklear/project/bmson_lane_mode_ui.h"
#include "ui/nuklear/audio/audio_panel.h"
#include "ui/nuklear/audio/audio_midi_guide.h"
#include "ui/nuklear/audio/audio_slicer_panel.h"
#include "ui/nuklear/audio/audio_sound_selection.h"
#include "ui/nuklear/audio/audio_sounds_dock.h"
#include "ui/nuklear/audio/audio_ui_window.h"
#include "ui/nuklear/audio/audio_waveform_panel.h"
#include "ui/frontend/metadata_audio.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/audio_view_limits.h"

#include <wormedit/core/rational.h>
#include <wormedit/core/catalogs.h>
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/chrome/chrome.h"

#include "wormedit/nuklear_config.h"
#include "ui/nuklear/chrome/scroll_group.h"
#include "ui/nuklear/app/sdl_backend.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using wormedit::text_util::ascii_lowercase;
using wormedit::ui::audition_sound;
using wormedit::ui::select_sound;

auto& audio = worm_ui_nuklear_audio_state();

struct audio_input_scope_t {
    nk_window* window;
    nk_flags saved_flags;
    nk_panel* panel;
    nk_flags saved_panel_flags;
    bool blocked;
    audio_input_scope_t(nk_context* context, bool allowed)
        : window{context->current}, saved_flags{window->flags}, panel{window->layout},
          saved_panel_flags{panel->flags}, blocked{!allowed} {
        if (blocked) {
            constexpr auto input_flags = static_cast<nk_flags>(NK_WINDOW_NO_INPUT) |
                                         static_cast<nk_flags>(NK_WINDOW_ROM);
            window->flags |= input_flags;
            panel->flags |= input_flags;
        }
    }
    ~audio_input_scope_t() {
        if (!blocked) return;
        window->flags = saved_flags;
        panel->flags = saved_panel_flags;
    }
};

auto sound_usage_view_valid(const wormedit::ui::audio_slices_view_t& view) -> bool {
    if ((view.usage_valid &&
         (view.usage_song_id.value == 0 || view.usage_document_revision == 0 ||
          view.usage_resource_id.value == 0 || view.usage_resource_id.value != view.selected_resource_id.value)))
        return false;
    for (std::size_t index = 0; index < view.usage_rows.size(); ++index) {
        const auto& row = view.usage_rows[index];
        if (row.chart_id.value == 0 || row.kind > wormedit::sound_usage_kind_t::sound_channel_source ||
            row.scope > wormedit::sound_usage_scope_t::shared_asset_reference ||
            (row.position_valid && row.measure_id.value == 0) ||
            (!row.position_valid && row.kind != wormedit::sound_usage_kind_t::sound_channel_source) ||
            !row.chart_label.c_str() || !row.position_label.c_str())
            return false;
    }
    return true;
}

} // namespace

namespace {
auto is_waveform_row_valid(const wormedit::ui::waveform_row_view_t& row) -> bool {
    if (!std::isfinite(row.y_pixels)) return false;
    return std::ranges::all_of(std::array{0, 1}, [&row](int channel) {
        return std::isfinite(row.absolute_peak[channel]) && std::isfinite(row.rms[channel]) &&
               std::isfinite(row.samples[channel]) && row.absolute_peak[channel] >= 0.0f && row.rms[channel] >= 0.0f;
    });
}
} // namespace

int worm_ui_nuklear_audio_slices_view_valid(const wormedit::ui::audio_slices_view_t* view) {
    if (!view || view->waveform_rows.size() > wormedit::ui::audio_waveform_row_limit ||
        !sound_usage_view_valid(*view) ||
        (view->has_selected_asset && view->selected_asset_id.value == 0) ||
        (view->analysis_pending && view->waveform_available) ||
        (!view->waveform_available && view->waveform_rows.size() != 0) ||
        (view->waveform_available && (view->waveform_rows.size() == 0 || view->total_frames == 0 ||
                                      view->sample_rate == 0 || !view->has_selected_asset)) ||
        (view->has_chart && (view->chart_id.value == 0 || view->offset_denominator == 0)) ||
        (view->offset_drag_active &&
         (!view->has_chart || !view->waveform_available || view->timing_locked || !view->selected_asset_is_song ||
          view->proposed_offset_denominator == 0))) {
        return 0;
    }
    for (std::size_t index = 0; index < view->asset_ids.size(); ++index) {
        if (view->asset_ids[index].value == 0) {
            return 0;
        }
    }
    if (!std::ranges::all_of(view->waveform_rows, is_waveform_row_valid)) return 0;
    return 1;
}

namespace {

auto sound_usage_kind_name(wormedit::sound_usage_kind_t kind) -> const char* {
    switch (kind) {
    case wormedit::sound_usage_kind_t::note:
        return "Note";
    case wormedit::sound_usage_kind_t::bgm:
        return "BGM";
    case wormedit::sound_usage_kind_t::sound_channel_event:
        return "Sound channel event";
    case wormedit::sound_usage_kind_t::sound_channel_source:
        return "Sound channel source";
    }
    return "Sound use";
}

auto sound_usage_scope_name(wormedit::sound_usage_scope_t scope) -> const char* {
    return scope == wormedit::sound_usage_scope_t::resource_reference ? "Resource" : "Shared asset";
}

auto row_matches(const wormedit::ui::sound_row_view_t& row, const std::string& needle) -> bool {
    if (needle.empty()) {
        return true;
    }
    return ascii_lowercase(row.name.c_str() ? row.name.c_str() : "").find(needle) != std::string::npos ||
           ascii_lowercase(row.tags_text.c_str() ? row.tags_text.c_str() : "").find(needle) != std::string::npos;
}

using sound_rows_t = std::vector<const wormedit::ui::sound_row_view_t*>;

auto filtered_sound_rows(const wormedit::ui::audio_slices_view_t& view) -> sound_rows_t {
    sound_rows_t rows;
    const auto needle = ascii_lowercase(audio.search_text);
    for (std::size_t index = 0; index < view.sound_rows.size(); ++index)
        if (row_matches(view.sound_rows[index], needle) && audio.matches_tags(view.sound_rows[index].tags))
            rows.push_back(&view.sound_rows[index]);
    return rows;
}

auto handle_sound_list_keys(nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                            const sound_rows_t& rows, wormedit::ui::audio_ui_window_t& action) -> int {
    const auto found = std::ranges::find_if(rows, [](const auto* row) {
        return row->resource_id.value == audio.selected_resource_id;
    });
    int selected = found == rows.end() ? -1 : static_cast<int>(found - rows.begin());
    if (!rows.empty() && audio.sound_list_focused) {
        if (audio.list_move_pending != 0) {
            selected = selected < 0 ? (audio.list_move_pending < 0 ? static_cast<int>(rows.size()) - 1 : 0)
                : std::clamp(selected + audio.list_move_pending, 0, static_cast<int>(rows.size()) - 1);
            (void)select_sound(view, rows[static_cast<std::size_t>(selected)]->resource_id, action);
            nk_group_set_scroll(context, "Sounds rows", 0,
                static_cast<nk_uint>(selected * (28 + context->style.window.spacing.y)));
        }
        if (audio.list_audition_pending && selected >= 0)
            audition_sound(view, rows[static_cast<std::size_t>(selected)]->resource_id, action);
    }
    audio.list_move_pending = 0;
    audio.list_audition_pending = false;
    return selected;
}

// How much the sound is used and how long it is, right-aligned where the name leaves room.
void draw_sound_row_detail(nk_context* context, struct nk_rect bounds, std::string_view label,
                           const wormedit::ui::sound_row_view_t& row, bool active) {
    std::array<char, 64> detail{};
    const auto uses = static_cast<unsigned long long>(row.use_count);
    int length = uses == 0 ? std::snprintf(detail.data(), detail.size(), "unused")
                           : std::snprintf(detail.data(), detail.size(), "%llu×", uses);
    if (row.sample_rate != 0)
        length += std::snprintf(detail.data() + length, detail.size() - static_cast<std::size_t>(length), "  %.2f s",
                                static_cast<double>(row.duration_frames) / row.sample_rate);
    const auto* font = context->style.font;
    const auto width = [&](std::string_view text) {
        return font->width(font->userdata, font->height, text.data(), static_cast<int>(text.size()));
    };
    const std::string_view text{detail.data(), static_cast<std::size_t>(length)};
    constexpr float inset = wormedit::ui::metrics::gap_medium;
    const auto detail_width = width(text);
    if (width(label) + detail_width + inset * 3.0f > bounds.w) return;
    nk_draw_text(nk_window_get_canvas(context),
                 nk_rect(bounds.x + bounds.w - inset - detail_width, bounds.y + (bounds.h - font->height) * 0.5f,
                         detail_width + 1.0f, font->height),
                 text.data(), length, font, nk_rgba(0, 0, 0, 0),
                 active ? context->style.selectable.text_normal_active : wormedit::ui::chrome::text_faint());
}

void render_sound_list_row(nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                           const wormedit::ui::sound_row_view_t& row, wormedit::ui::audio_ui_window_t& action) {
    nk_bool active = row.resource_id.value == audio.selected_resource_id ? nk_true : nk_false;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 1);
    const auto bounds = nk_widget_bounds(context);
    char label[320]{};
    std::snprintf(label, sizeof(label), "%s%s  ·  %s", row.missing ? "! " : "",
                  row.name.c_str() ? row.name.c_str() : "(unnamed)", view.sound_kinds.label(static_cast<wormedit::sound_kind_t>(row.kind), "Sound"));
    const bool was_active = active;
    if (nk_selectable_label(context, label, NK_TEXT_LEFT, &active)) (void)select_sound(view, row.resource_id, action);
    draw_sound_row_detail(context, bounds, label, row, was_active);
    if (!(context->current->flags & NK_WINDOW_NO_INPUT) &&
        nk_input_is_mouse_click_down_in_rect(&context->input, NK_BUTTON_DOUBLE, bounds, nk_true)) {
        (void)select_sound(view, row.resource_id, action);
        audition_sound(view, row.resource_id, action);
    }
}

void render_sound_list_header(nk_context* context, wormedit::ui::audio_ui_window_t& action) {
    nk_layout_row_template_begin(context, wormedit::ui::metrics::control_default);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_push_static(context, 112.0f);
    nk_layout_row_template_end(context);
    wormedit::ui::chrome::panel_header_cell(context, "Sounds");
    if (wormedit::ui::chrome::Button{.label = "Add sounds…",
            .tooltip = "You can also drop audio files anywhere on this tab"}.render(context))
        action.sound_import.pick_requested = true;
}

template <std::size_t Capacity>
void render_sound_filter(nk_context* context, const char* placeholder, char (&text)[Capacity]) {
    const auto bounds = nk_widget_bounds(context);
    const auto state = wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD, text,
        static_cast<int>(Capacity), nk_filter_default);
    if (!text[0] && !(state & NK_EDIT_ACTIVE)) wormedit::ui::chrome::field_placeholder(context, bounds, placeholder);
    if (nk_input_is_mouse_click_in_rect(&context->input, NK_BUTTON_LEFT, bounds)) audio.sound_list_focused = false;
}

void render_empty_sound_list(nk_context* context, bool has_sounds) {
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, has_sounds ? "No matches" : "No sounds yet", NK_TEXT_LEFT);
    if (!has_sounds) nk_label(context, "Drop audio files here to add them.", NK_TEXT_LEFT);
}

void render_sound_list_column(struct nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                              wormedit::ui::audio_ui_window_t& action) {
    render_sound_list_header(context, action);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 2);
    render_sound_filter(context, "Search names, tags", audio.search_text);
    render_sound_filter(context, "Filter by tag", audio.tag_filter);
    const auto rows = filtered_sound_rows(view);
    (void)handle_sound_list_keys(context, view, rows, action);
    nk_layout_row_dynamic(context, wormedit::ui::layout::remaining_content_height(context,
        {.minimum = 80.0f, .reserved = 28.0f}), 1);
    const auto bounds = nk_widget_bounds(context);
    audio.sound_list_x = bounds.x; audio.sound_list_y = bounds.y;
    audio.sound_list_width = bounds.w; audio.sound_list_height = bounds.h;
    audio.sound_list_valid = true;
    if (!(context->current->flags & NK_WINDOW_NO_INPUT) &&
        nk_input_is_mouse_pressed(&context->input, NK_BUTTON_LEFT))
        audio.sound_list_focused = nk_input_is_mouse_hovering_rect(&context->input, bounds);
    struct nk_list_view list{};
    if (wormedit::ui::chrome::scroll_list_view_begin(context, &list, "Sounds rows", 0, 28,
                            static_cast<int>(std::max<std::size_t>(1, rows.size())))) {
        if (rows.empty()) {
            render_empty_sound_list(context, !view.sound_rows.empty());
        } else {
            for (int index = list.begin; index < list.end && index < static_cast<int>(rows.size()); ++index)
                render_sound_list_row(context, view, *rows[static_cast<std::size_t>(index)], action);
        }
        wormedit::ui::chrome::scroll_list_view_end(&list);
    }
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_label(context, "↑/↓ Select · Space / double-click Play", NK_TEXT_LEFT);
}

auto selected_sound(const wormedit::ui::audio_slices_view_t& view) -> const wormedit::ui::sound_row_view_t* {
    if (audio.selected_resource_id != 0 && !view.sound_rows.empty()) {
        const auto rows =
            std::span<const wormedit::ui::sound_row_view_t>{view.sound_rows};
        const auto found =
            std::ranges::find(rows, wormedit::resource_id_t{audio.selected_resource_id}, &wormedit::ui::sound_row_view_t::resource_id);
        if (found != rows.end() && audio.selected_project_id == view.usage_song_id.value)
            return &*found;
    }
    for (std::size_t index = 0; index < view.sound_rows.size(); ++index) {
        if (view.has_selected_asset && view.sound_rows[index].asset_id.value == view.selected_asset_id.value) {
            audio.selected_project_id = view.usage_song_id.value;
            audio.selected_resource_id = view.sound_rows[index].resource_id.value;
            audio.selected_channel_id = 0;
            audio.selected_clip_id = 0;
            return &view.sound_rows[index];
        }
    }
    return nullptr;
}

void dispatch_sound_usage_activation(const wormedit::ui::audio_slices_view_t& view,
                                     const wormedit::ui::sound_usage_row_view_t& row,
                                     wormedit::ui::audio_ui_window_t& action) {
    if (action.kind != WORM_UI_WORKSPACE_ACTION_NONE || !view.usage_valid ||
        view.usage_song_id.value == 0 || view.usage_document_revision == 0 ||
        view.usage_resource_id.value == 0 || view.usage_resource_id.value != view.selected_resource_id.value)
        return;
    action.kind = WORM_UI_WORKSPACE_ACTION_SOUND_USAGE_ACTIVATE;
    action.stamp = {.project_id = view.usage_song_id, .document_revision = view.usage_document_revision};
    action.sound_usage = {
        .resource_id = {view.usage_resource_id.value},
        .asset_id = {view.usage_asset_id.value},
        .chart_id = {row.chart_id.value},
        .measure_id = {row.measure_id.value},
        .row = row.row,
        .object_id = {row.object_id.value},
        .channel_id = {row.channel_id.value},
        .clip_id = {row.clip_id.value},
        .referenced_resource_id = {row.referenced_resource_id.value},
        .referenced_asset_id = {row.referenced_asset_id.value},
        .kind = row.kind,
        .scope = row.scope,
        .position_valid = row.position_valid,
    };
}

void render_sound_usage_rows(struct nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                             wormedit::ui::audio_ui_window_t& action) {
    if (!view.usage_valid || view.usage_resource_id.value != view.selected_resource_id.value) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        nk_label(context, "Usage results are unavailable for this sound.", NK_TEXT_LEFT);
        return;
    }
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    nk_labelf(context, NK_TEXT_LEFT, "%zu use(s)%s", view.usage_total_count,
              view.usage_rows_truncated ? " · showing first 1,024" : "");
    if (view.usage_rows.size() == 0) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        nk_label(context, "This sound has no chart uses.", NK_TEXT_LEFT);
        return;
    }
    for (std::size_t index = 0; index < view.usage_rows.size(); ++index) {
        const auto& row = view.usage_rows[index];
        const char* chart_label = row.chart_label.c_str() ? row.chart_label.c_str() : "(unnamed chart)";
        const char* position_label = row.position_label.c_str() ? row.position_label.c_str() : "Source clip";
        nk_bool active = nk_false;
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        if (nk_selectable_label(context, chart_label, NK_TEXT_LEFT, &active))
            dispatch_sound_usage_activation(view, row, action);
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        if (nk_selectable_label(context, position_label, NK_TEXT_LEFT, &active))
            dispatch_sound_usage_activation(view, row, action);
        nk_layout_row_dynamic(context, 17, 1);
        nk_labelf(context, NK_TEXT_LEFT, "%s · %s", sound_usage_kind_name(row.kind),
                  sound_usage_scope_name(row.scope));
    }
}

auto sound_source_copy_available(const wormedit::ui::audio_slices_view_t& view, const wormedit::ui::sound_row_view_t& sound)
    -> bool {
    return view.has_chart && view.chart_id.value != 0 && view.document_revision != 0 &&
           sound.asset_id.value != 0 && !sound.missing && sound.source_path.c_str() && sound.source_path.c_str()[0];
}

void render_sound_source_copy_button(struct nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                                     const wormedit::ui::sound_row_view_t& sound,
                                     wormedit::ui::audio_ui_window_t& action) {
    const auto can_copy = sound_source_copy_available(view, sound);
    const auto clicked = wormedit::ui::chrome::Button{.label = "Copy into project",
                                                      .enabled = can_copy}.render(context);
    if (clicked) action.request_sound_source_copy(sound.asset_id, view.chart_id, view.document_revision);
}

void reset_sound_properties(const wormedit::ui::audio_slices_view_t& view, const wormedit::ui::sound_row_view_t& sound) {
    audio.properties_project_id = view.usage_song_id.value;
    audio.properties_resource_id = sound.resource_id.value;
    audio.properties_revision = view.document_revision;
    std::snprintf(audio.properties_name, sizeof(audio.properties_name), "%s", sound.name.c_str() ? sound.name.c_str() : "");
    audio.properties_kind = std::clamp(static_cast<int>(sound.kind), 0, 3);
    audio.new_tag[0] = '\0';
}

// The sound tab acts on the open song and its selected chart, if any.
void stamp_sound_properties_request(const wormedit::ui::audio_slices_view_t& view,
                                    wormedit::ui::audio_ui_window_t& action) {
    action.stamp = {.chart_id = view.has_chart ? view.chart_id : wormedit::chart_id_t{},
                    .project_id = view.usage_song_id, .document_revision = view.document_revision};
}

// Requests a change that leaves the name and kind as they are; `change` fills in the rest.
void submit_sound_change(const wormedit::ui::audio_slices_view_t& view, const wormedit::ui::sound_row_view_t& sound,
                         wormedit::ui::audio_ui_window_t& action, auto&& change) {
    if (action.sound_properties.apply) return;
    action.sound_properties.apply = true;
    stamp_sound_properties_request(view, action);
    action.sound_properties.resource_id = sound.resource_id;
    action.sound_properties.name = sound.name;
    action.sound_properties.kind = sound.kind;
    change(action.sound_properties);
}

void submit_sound_tags(const wormedit::ui::audio_slices_view_t& view, const wormedit::ui::sound_row_view_t& sound,
                       std::vector<std::string> tags, wormedit::ui::audio_ui_window_t& action) {
    submit_sound_change(view, sound, action, [&](auto& request) { request.tags = std::move(tags); });
}

constexpr float property_label_width = 44.0f;

void property_row(nk_context* context, const char* label) {
    nk_layout_row_template_begin(context, wormedit::ui::metrics::control_default);
    nk_layout_row_template_push_static(context, property_label_width);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_end(context);
    nk_label(context, label, NK_TEXT_LEFT);
}

void render_sound_tags(nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                       const wormedit::ui::sound_row_view_t& sound, wormedit::ui::audio_ui_window_t& action) {
    if (!sound.tags.empty()) nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    for (std::size_t index = 0; index < sound.tags.size(); ++index) {
        const auto label = std::string{sound.tags[index]} + "  ×";
        if (!wormedit::ui::chrome::Chip{.label = label.c_str(), .tooltip = "Remove tag"}.render(context)) continue;
        std::vector<std::string> tags(sound.tags.begin(), sound.tags.end());
        tags.erase(tags.begin() + static_cast<std::ptrdiff_t>(index));
        submit_sound_tags(view, sound, std::move(tags), action);
    }
    nk_layout_row_template_begin(context, wormedit::ui::metrics::control_default);
    nk_layout_row_template_push_static(context, property_label_width);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_push_static(context, 76.0f);
    nk_layout_row_template_end(context);
    nk_label(context, "Tags", NK_TEXT_LEFT);
    const auto edit = wormedit::ui::chrome::worm_ui_nuklear_text_field(context,
        static_cast<nk_flags>(NK_EDIT_FIELD) | NK_EDIT_SIG_ENTER,
        audio.new_tag, sizeof(audio.new_tag), nk_filter_default);
    const bool add = wormedit::ui::chrome::button_label(context, "Add tag") || (edit & NK_EDIT_COMMITED);
    if (add && audio.new_tag[0]) {
        std::vector<std::string> tags(sound.tags.begin(), sound.tags.end());
        tags.emplace_back(audio.new_tag);
        submit_sound_tags(view, sound, std::move(tags), action);
    }
}

void render_sound_kind_properties(nk_context* context, const wormedit::ui::kind_catalog_view_t<wormedit::sound_kind_t>& catalog) {
    std::array<const char*, wormedit::sound_kind_count> labels{};
    if (catalog.entries.size() == 0 || catalog.entries.size() > labels.size()) return;
    int current = 0;
    for (std::size_t index = 0; index < catalog.entries.size(); ++index) {
        labels[index] = catalog.entries[index].label.data();
        if (catalog.entries[index].id == static_cast<wormedit::sound_kind_t>(audio.properties_kind))
            current = static_cast<int>(index);
    }
    const auto selected = wormedit::ui::chrome::safe_combo(context, labels.data(),
        static_cast<int>(catalog.entries.size()), current, 26, nk_vec2(220, 160));
    audio.properties_kind = static_cast<int>(catalog.entries[static_cast<std::size_t>(selected)].id);
}

void render_editable_sound_properties(nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                                      const wormedit::ui::sound_row_view_t& sound, wormedit::ui::audio_ui_window_t& action) {
    if (audio.properties_project_id != view.usage_song_id.value ||
        audio.properties_resource_id != sound.resource_id.value ||
        audio.properties_revision != view.document_revision)
        reset_sound_properties(view, sound);
    property_row(context, "Name");
    wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        audio.properties_name, sizeof(audio.properties_name), nk_filter_default);
    property_row(context, "Kind");
    render_sound_kind_properties(context, view.sound_kinds);
    const bool changed = std::string_view{audio.properties_name} != (sound.name.c_str() ? sound.name.c_str() : "") ||
                         audio.properties_kind != static_cast<int>(sound.kind);
    const bool can_apply = changed && audio.properties_name[0] && view.usage_song_id.value &&
                           sound.resource_id.value && view.document_revision;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_default, 2);
    const auto apply = wormedit::ui::chrome::button_label(context, "Apply", wormedit::ui::chrome::ButtonKind::secondary, can_apply);
    if (apply && !action.sound_properties.apply) {
        action.sound_properties.apply = true;
        stamp_sound_properties_request(view, action);
        action.sound_properties.resource_id = sound.resource_id;
        action.sound_properties.name = audio.properties_name;
        action.sound_properties.kind = static_cast<wormedit::sound_kind_t>(audio.properties_kind);
    }
    if (wormedit::ui::chrome::button_label(context, "Revert", wormedit::ui::chrome::ButtonKind::secondary, changed))
        reset_sound_properties(view, sound);
}

void render_sound_export_setting(nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                                 const wormedit::ui::sound_row_view_t& sound, wormedit::ui::audio_ui_window_t& action) {
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    const bool is_on = sound.is_exported || sound.is_music;
    const wormedit::ui::chrome::Checkbox box{.label = "Export with charts",
        .state = is_on ? wormedit::ui::chrome::CheckState::on : wormedit::ui::chrome::CheckState::off,
        .tooltip = sound.is_music ? "The song's music is always exported."
            : "Off: the sound plays in the editor, but exported charts leave out the sound and its BGM. "
              "A chart with notes that play it still gets it.",
        .enabled = !sound.is_music};
    if (box.render(context))
        submit_sound_change(view, sound, action, [&](auto& request) { request.is_exported = !sound.is_exported; });
}

void render_sound_facts(nk_context* context, const wormedit::ui::sound_row_view_t& sound) {
    const auto muted = wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text_muted);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    const auto uses = static_cast<unsigned long long>(sound.use_count);
    const auto* unit = uses == 1 ? "time" : "times";
    if (sound.sample_rate != 0)
        nk_labelf_colored(context, NK_TEXT_LEFT, muted, "Used %llu %s · %.2f s · %u Hz", uses, unit,
                          static_cast<double>(sound.duration_frames) / sound.sample_rate, sound.sample_rate);
    else nk_labelf_colored(context, NK_TEXT_LEFT, muted, "Used %llu %s", uses, unit);
    if (!sound.source_path.empty() && sound.source_path != sound.name) nk_label_colored(context, sound.source_path.c_str(), NK_TEXT_LEFT, muted);
    if (sound.missing) nk_label_colored(context, "The audio file is missing.", NK_TEXT_LEFT, nk_rgb(255, 120, 120));
}

// Every use of the sound, with the whole column to itself.
void render_sound_uses_column(nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                              const wormedit::ui::sound_row_view_t& sound, wormedit::ui::audio_ui_window_t& action) {
    const auto title = "Uses of " + sound.name;
    wormedit::ui::chrome::panel_header(context, title.c_str());
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    if (wormedit::ui::chrome::button_label(context, "Hide uses")) audio.find_uses_open = false;
    render_sound_usage_rows(context, view, action);
}

void render_sound_properties_column(struct nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                                    wormedit::ui::audio_ui_window_t& action) {
    const auto* selected = selected_sound(view);
    if (selected && audio.find_uses_open) {
        render_sound_uses_column(context, view, *selected, action);
        return;
    }
    wormedit::ui::chrome::panel_header(context, "Properties");
    if (!selected) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        nk_label(context, "Select a sound to see its properties.", NK_TEXT_LEFT);
        return;
    }
    render_editable_sound_properties(context, view, *selected, action);
    if (selected->bmson_channel_id && view.has_chart && !view.timing_locked) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        const bool stem = selected->kind == wormedit::sound_kind_t::stem;
        if (wormedit::ui::chrome::button_label(context, stem ? "Pack into columns" : "Make stem"))
            request_bmson_lane_mode(action.compose, action.stamp, view.usage_song_id.value, view.chart_id.value, view.document_revision,
                selected->bmson_channel_id.value, !stem, selected->bmson_channel_continues, true);
    }
    render_sound_export_setting(context, view, *selected, action);
    render_sound_tags(context, view, *selected, action);
    render_sound_facts(context, *selected);
    if (view.selected_channel_id.value != 0 || view.selected_clip_id.value != 0) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_labelf(context, NK_TEXT_LEFT, "Source channel %llu · clip %llu",
                  static_cast<unsigned long long>(view.selected_channel_id.value),
                  static_cast<unsigned long long>(view.selected_clip_id.value));
    }
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    const bool find_uses = wormedit::ui::chrome::button_label(context, "Find uses");
    render_sound_source_copy_button(context, view, *selected, action);
    if (find_uses) {
        audio.selected_project_id = view.usage_song_id.value;
        audio.selected_resource_id = selected->resource_id.value;
        audio.find_uses_open = true;
    }
}

// Where the tab's panels go. Down the left side the sounds and, under them, the selected one's
// properties, unless they are folded away. Beside them the slicer's groups in one low strip, over a
// waveform that takes the rest.
struct audio_tab_layout_t {
    static auto from(nk_context* context, float height, const wormedit::ui::audio_slicer_form_t& slicer,
                     bool shows_list) -> audio_tab_layout_t {
        constexpr float minimum_waveform_height = 240.0f;
        constexpr float minimum_list_height = 300.0f;
        constexpr float properties_content_height = 312.0f;
        const auto width = nk_window_get_content_region(context).w;
        const auto list_width = std::clamp(width * 0.26f, 200.0f, 380.0f);
        const auto properties_height = std::clamp(height - minimum_list_height - gutter, 60.0f, properties_content_height);
        const auto list_height = std::max(1.0f, height - properties_height - gutter);
        audio_tab_layout_t layout{.sounds = {gutter, 0, list_width, list_height},
                                  .properties = {gutter, list_height + gutter, list_width, properties_height}};
        const auto left = shows_list ? gutter + list_width + gutter : gutter;
        const auto right_width = std::max(1.0f, width - left - gutter);
        layout.place_slicer(context, {left, 0, right_width, std::max(60.0f, height - minimum_waveform_height - gutter)}, slicer);
        const auto below = layout.source.h + gutter;
        layout.waveform = {left, below, right_width, std::max(1.0f, height - below)};
        return layout;
    }

    struct nk_rect sounds{}, properties{}, source{}, result{}, waveform{};
    // None in a narrow window: the options then follow the source in its panel.
    std::optional<struct nk_rect> options;

private:
    static constexpr float gutter = wormedit::ui::metrics::gap_medium;

    void place_slicer(nk_context* context, struct nk_rect area, const wormedit::ui::audio_slicer_form_t& slicer) {
        constexpr float side_by_side_width = 860.0f;
        const auto& style = context->style.window;
        const auto header = wormedit::ui::metrics::control_default + style.spacing.y;
        const auto frame = 2.0f * (style.group_padding.y + style.group_border);
        const auto rows = slicer.heights(context);
        if (area.w < side_by_side_width) {
            const auto width = (area.w - gutter) * 0.5f;
            const auto height = std::min(area.h, frame + header + std::max(rows.source + header + rows.options, rows.result));
            source = {area.x, 0, width, height};
            result = {area.x + width + gutter, 0, width, height};
            return;
        }
        // Notes to record have the longest options; a stem to cut has the longest button.
        const auto width = area.w - 2.0f * gutter;
        const auto source_width = width * 0.36f;
        const auto options_width = width * (slicer.records_notes() ? 0.34f : 0.26f);
        const auto height = std::min(area.h, frame + header + std::max({rows.source, rows.options, rows.result}));
        source = {area.x, 0, source_width, height};
        options = nk_rect(area.x + source_width + gutter, 0, options_width, height);
        result = {options->x + options_width + gutter, 0, width - source_width - options_width, height};
    }
};

// Compose's list of the chart's sounds. A project without a chart still has a catalog to browse.
void render_sounds_panel(nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                         wormedit::ui::audio_ui_window_t& action, const wormedit::ui::audio_sounds_dock_t* dock) {
    if (dock && dock->is_available()) {
        if (!nk_group_begin(context, "sound_list", NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR)) return;
        dock->render(context, view, action);
        nk_group_end(context);
        return;
    }
    if (!wormedit::ui::chrome::scroll_group_begin(context, "sound_list", NK_WINDOW_BORDER)) return;
    render_sound_list_column(context, view, action);
    wormedit::ui::chrome::scroll_group_end(context);
}

// Without a waveform the list stays: it is where a sound is chosen, and the button that unfolds it is
// above the waveform. A recording is chosen there too.
auto is_sound_list_folded(const wormedit::ui::audio_slices_view_t& view) -> bool {
    const bool awaits_recording = view.slicer.draft.cuts_recorded_notes() && wormedit::ui::needs_audio_midi_guide(view);
    return audio.sound_list_folded && !awaits_recording && view.has_selected_asset && (view.waveform_available || view.analysis_pending);
}

void render_slicer_group(nk_context* context, struct nk_rect bounds, const char* id, const char* title, auto&& render_rows) {
    nk_layout_space_push(context, bounds);
    if (!wormedit::ui::chrome::scroll_group_begin(context, id, NK_WINDOW_BORDER)) return;
    wormedit::ui::chrome::panel_header(context, title);
    render_rows();
    wormedit::ui::chrome::scroll_group_end(context);
}

void render_audio_tab(nk_context* context, const wormedit::ui::audio_slices_view_t& view,
                      wormedit::ui::audio_ui_window_t& action, const wormedit::ui::audio_sounds_dock_t* dock) {
    using namespace wormedit::ui;
    const auto height = layout::remaining_content_height(context, {.minimum = 80.0f, .reserved = 8.0f});
    // Also without a sound: the notes of a MIDI file are saved before there is a recording.
    auto slicer = audio_slicer_form_t::from(view);
    const bool shows_list = !is_sound_list_folded(view);
    const auto layout = audio_tab_layout_t::from(context, height, slicer, shows_list);
    nk_layout_space_begin(context, NK_STATIC, height, 6);
    if (shows_list) {
        nk_layout_space_push(context, layout.sounds);
        render_sounds_panel(context, view, action, dock);
        nk_layout_space_push(context, layout.properties);
        if (chrome::scroll_group_begin(context, "sound_properties", NK_WINDOW_BORDER)) {
            render_sound_properties_column(context, view, action);
            chrome::scroll_group_end(context);
        }
    } else {
        // Compose's list still says which sound is open, and is told.
        (void)selected_sound(view);
        if (dock && dock->is_available()) dock->follow_selection(view, action);
    }
    const auto* options_title = slicer.records_notes() ? "What to record" : "What to keep";
    render_slicer_group(context, layout.source, "slicer_source", "Where to cut", [&] {
        slicer.render_source(context, action);
        if (layout.options) return;
        chrome::panel_header(context, options_title);
        slicer.render_options(context);
    });
    if (layout.options)
        render_slicer_group(context, *layout.options, "slicer_options", options_title, [&] { slicer.render_options(context); });
    const auto& difficulty = view.slicer.placement.difficulty;
    const auto result_title = difficulty.empty() ? std::string{"Result"} : "Result in " + difficulty;
    render_slicer_group(context, layout.result, "slicer_result", result_title.c_str(), [&] { slicer.render_result(context, action); });
    nk_layout_space_push(context, layout.waveform);
    if (nk_group_begin(context, "sound_wave", NK_WINDOW_BORDER | NK_WINDOW_NO_SCROLLBAR)) {
        render_audio_waveform_panel(context, view, action, audio_waveform_host_t::audio_slices, view.waveform_rows);
        nk_group_end(context);
    }
    nk_layout_space_end(context);
}

} // namespace

void worm_ui_nuklear_render_audio_slices(struct nk_context* context,
                                         const wormedit::ui::audio_slices_view_t* view,
                                         wormedit::ui::audio_ui_window_t* action, bool show_asset_catalog,
                                         bool window_focused,
                                         std::span<const wormedit::ui::waveform_row_view_t> columns,
                                         const wormedit::ui::audio_sounds_dock_t* dock) {
    if (!context || !view || !action) {
        return;
    }
    if (view->usage_song_id.value != 0 && audio.selected_project_id != view->usage_song_id.value) {
        audio.selected_project_id = view->usage_song_id.value;
        audio.selected_resource_id = view->selected_resource_id.value;
        audio.selected_channel_id = view->selected_channel_id.value;
        audio.selected_clip_id = view->selected_clip_id.value;
        audio.find_uses_open = false;
        audio.sounds_before_guided_import.reset();
        audio.waveform_asset_id = 0;
        audio.sound_list_focused = false;
        audio.list_move_pending = 0;
        audio.list_audition_pending = false;
    }
    const bool input_allowed = window_focused && context->current &&
        !(context->current->flags & NK_WINDOW_NO_INPUT);
    if (!input_allowed || audio.sound_list_document_revision != view->document_revision) {
        audio.waveform_pan_active = false;
        audio.sound_list_focused = false;
        audio.list_move_pending = 0;
        audio.list_audition_pending = false;
    }
    if (!input_allowed) audio.offset_cancel_pending = true;
    wormedit::ui::cancel_stale_audio_offset_drag(*view, *action, input_allowed);
    const audio_input_scope_t input_scope{context, input_allowed};
    audio.sound_list_document_revision = view->document_revision;
    audio.sound_list_valid = false;
    audio.can_play_shown_sound = false;
    audio.import_drop_valid = false;
    if (show_asset_catalog) {
        const auto content = nk_window_get_content_region(context);
        const auto clip = nk_window_get_canvas(context)->clip;
        const auto overlap = wormedit::ui::rect_intersection(
            {content.x, content.y, content.w, content.h}, {clip.x, clip.y, clip.w, clip.h});
        audio.import_drop_x = overlap.x; audio.import_drop_y = overlap.y;
        audio.import_drop_width = overlap.w;
        audio.import_drop_height = overlap.h;
        audio.import_drop_valid = audio.import_drop_width > 0 && audio.import_drop_height > 0;
        render_audio_tab(context, *view, *action, dock);
        render_bmson_lane_mode_confirmation(context, action->compose, action->stamp, view->usage_song_id.value, view->chart_id.value,
            view->document_revision, window_focused, true);
        return;
    }
    wormedit::ui::render_audio_waveform_panel(context, *view, *action, wormedit::ui::audio_waveform_host_t::metadata,
        columns.empty() ? std::span<const wormedit::ui::waveform_row_view_t>{view->waveform_rows} : columns);
}

void worm_ui_frontend_sound_usage_request(wormedit::ui::sound_usage_request_t* request) {
    if (!request)
        return;
    const auto& state = worm_ui_nuklear_audio_state();
    request->selected_project_id = wormedit::song_id_t{state.selected_project_id};
    request->selected_resource_id = wormedit::resource_id_t{state.selected_resource_id};
    request->selected_channel_id = wormedit::object_id_t{state.selected_channel_id};
    request->selected_clip_id = wormedit::clip_id_t{state.selected_clip_id};
    request->find_uses_open = state.find_uses_open;
}

void worm_ui_frontend_select_sound_usage_source(std::uint64_t project_id, std::uint64_t resource_id,
                                                std::uint64_t channel_id, std::uint64_t clip_id) {
    auto& state = worm_ui_nuklear_audio_state();
    state.selected_project_id = project_id;
    state.selected_resource_id = resource_id;
    state.selected_channel_id = channel_id;
    state.selected_clip_id = clip_id;
}

void worm_ui_nuklear_audio_waveform_viewport_request(wormedit::ui::audio_waveform_viewport_request_t& request) noexcept {
    request = {};
    if (!audio.waveform_asset_id || !wormedit::audio::is_waveform_viewport_valid(audio.waveform_viewport)) return;
    const auto& viewport = audio.waveform_viewport;
    request.asset_id = wormedit::asset_id_t{audio.waveform_asset_id};
    request.total_frames = viewport.total_frames;
    request.begin_frame = viewport.begin_frame;
    request.frames_per_pixel = viewport.frames_per_pixel;
    request.pixel_width = viewport.pixel_width;
    request.valid = true;
}
