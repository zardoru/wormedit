#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/chrome/pointer_press.h"
#include "ui/nuklear/chrome/text_fit.h"
#include "ui/nuklear/compose/compose_menu_command.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/compose/compose_markers.h"
#include "ui/nuklear/compose/compose_bookmark_chooser.h"
#include "ui/nuklear/compose/compose_export_cuts.h"
#include "ui/nuklear/compose/compose_note_label_inline.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/render/lucide_icons.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/render/vector_icons.h"

#include <SDL3/SDL_timer.h>

#include "wormedit/nuklear_config.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <utility>

namespace {

struct compose_marker_state_t {
    std::uint64_t project_id{std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t chart_id{std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t document_revision{std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t bookmark_id{};
    std::uint64_t section_id{};
    std::uint64_t audio_bookmark_id{};
    std::uint64_t audio_section_id{};
    std::array<char, WORM_UI_COMPOSE_MARKER_LABEL_BYTES + 1> audio_bookmark_label{};
    std::array<char, WORM_UI_COMPOSE_MARKER_LABEL_BYTES + 1> audio_section_label{};
    std::array<char, WORM_UI_COMPOSE_MARKER_TIME_BYTES> audio_bookmark_time{};
    std::array<char, WORM_UI_COMPOSE_MARKER_TIME_BYTES> audio_section_begin{};
    std::array<char, WORM_UI_COMPOSE_MARKER_TIME_BYTES> audio_section_end{};
    std::array<char, WORM_UI_COMPOSE_MARKER_TIME_BYTES> preview_start{};
    std::array<char, WORM_UI_COMPOSE_MARKER_TIME_BYTES> preview_end{};
};

compose_marker_state_t state;

void copy_label(std::array<char, WORM_UI_COMPOSE_MARKER_LABEL_BYTES + 1>& destination,
                const char* source) {
    destination.fill('\0');
    if (!source) {
        return;
    }
    const auto length = std::min(std::strlen(source), destination.size() - 1);
    std::memcpy(destination.data(), source, length);
    destination[length] = '\0';
}

template <std::size_t capacity>
void copy_time(std::array<char, capacity>& destination, std::int64_t milliseconds) {
    destination.fill('\0');
    (void)std::snprintf(destination.data(), destination.size(), "%lld",
                        static_cast<long long>(milliseconds));
}

auto selected_bookmark(const wormedit::ui::compose_view_t& view) -> const wormedit::ui::compose_bookmark_view_t* {
    for (std::size_t index = 0; index < view.beat_bookmarks.size(); ++index) {
        if (view.beat_bookmarks[index].bookmark_id.value == state.bookmark_id) {
            return &view.beat_bookmarks[index];
        }
    }
    return nullptr;
}

auto selected_section(const wormedit::ui::compose_view_t& view) -> const wormedit::ui::compose_section_view_t* {
    for (std::size_t index = 0; index < view.beat_sections.size(); ++index) {
        if (view.beat_sections[index].section_id.value == state.section_id) {
            return &view.beat_sections[index];
        }
    }
    return nullptr;
}

auto selected_audio_bookmark(const wormedit::ui::compose_view_t& view)
    -> const wormedit::ui::compose_audio_bookmark_view_t* {
    for (std::size_t index = 0; index < view.audio_bookmarks.size(); ++index) {
        if (view.audio_bookmarks[index].bookmark_id.value == state.audio_bookmark_id) {
            return &view.audio_bookmarks[index];
        }
    }
    return nullptr;
}

auto selected_audio_section(const wormedit::ui::compose_view_t& view) -> const wormedit::ui::compose_audio_section_view_t* {
    for (std::size_t index = 0; index < view.audio_sections.size(); ++index) {
        if (view.audio_sections[index].section_id.value == state.audio_section_id) {
            return &view.audio_sections[index];
        }
    }
    return nullptr;
}

void synchronize(const wormedit::ui::compose_view_t& view) {
    if (state.project_id != view.project_id.value || state.chart_id != view.chart_id.value) {
        state = {};
    }
    if (state.project_id == view.project_id.value && state.chart_id == view.chart_id.value &&
        state.document_revision == view.document_revision) {
        return;
    }
    if (!selected_bookmark(view)) state.bookmark_id = 0;
    if (!selected_section(view)) state.section_id = 0;
    if (const auto* bookmark = selected_audio_bookmark(view)) {
        copy_label(state.audio_bookmark_label, bookmark->label.data());
        copy_time(state.audio_bookmark_time, bookmark->audio_milliseconds);
    } else {
        state.audio_bookmark_id = 0;
        state.audio_bookmark_label.fill('\0');
        copy_time(state.audio_bookmark_time, 0);
    }
    if (const auto* section = selected_audio_section(view)) {
        copy_label(state.audio_section_label, section->label.data());
        copy_time(state.audio_section_begin, section->begin_audio_milliseconds);
        copy_time(state.audio_section_end, section->end_audio_milliseconds);
    } else {
        state.audio_section_id = 0;
        state.audio_section_label.fill('\0');
        copy_time(state.audio_section_begin, 0);
        copy_time(state.audio_section_end, 1'000);
    }
    copy_time(state.preview_start, view.preview_span.available ? view.preview_span.start_milliseconds : 0);
    state.preview_end.fill('\0');
    if (view.preview_span.has_length) copy_time(state.preview_end, view.preview_span.end_milliseconds);
    state.project_id = view.project_id.value;
    state.chart_id = view.chart_id.value;
    state.document_revision = view.document_revision;
}

// ---- Shared group chrome: a title with ‹ › + delete icon buttons, then a clickable list. ----

constexpr float header_height = 26.0f;
constexpr float row_height = 22.0f;
constexpr float row_text_inset = 8.0f;
constexpr std::uint32_t double_click_milliseconds = 400;

struct header_spec_t {
    const char* title;
    const char* previous_tip;
    const char* next_tip;
    const char* add_tip;
    const char* remove_tip;
    bool navigation_enabled;
    bool add_enabled;
    bool remove_enabled;
};

struct header_clicks_t {
    bool previous{};
    bool next{};
    bool add{};
    bool remove{};
};

template <typename Button>
auto render_header_button(struct nk_context* context, bool enabled, const Button& button) -> bool {
    if (!enabled) nk_widget_disable_begin(context);
    const auto clicked = button.render(context);
    if (!enabled) nk_widget_disable_end(context);
    return clicked && enabled;
}

// The title starts at the row-highlight edge and the buttons end flush with the opposite edge, so
// both sides of the header keep the same margin as the list below.
auto render_group_header(struct nk_context* context, const header_spec_t& spec) -> header_clicks_t {
    namespace chrome = wormedit::ui::chrome;
    namespace icons = wormedit::ui::vector_icons;
    using wormedit::ui::lucide::Glyph;
    const auto title_width = chrome::text_width(context->style.font, spec.title);
    const auto inline_title = title_width + 104 + 4 * context->style.window.spacing.x <=
        nk_window_get_content_region(context).w;
    if (!inline_title) {
        nk_layout_row_dynamic(context, header_height, 1);
        nk_label_colored(context, spec.title, NK_TEXT_LEFT,
                         wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text_bright));
    }
    nk_layout_row_template_begin(context, header_height);
    nk_layout_row_template_push_dynamic(context);
    chrome::IconButton::layout_columns(context, 4, 26.0f);
    nk_layout_row_template_end(context);
    if (inline_title)
        nk_label_colored(context, spec.title, NK_TEXT_LEFT,
                         wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text_bright));
    else nk_spacing(context, 1);
    header_clicks_t clicks;
    clicks.previous = render_header_button(context, spec.navigation_enabled,
        chrome::IconButton{Glyph::chevron_left, spec.previous_tip});
    clicks.next = render_header_button(context, spec.navigation_enabled,
        chrome::IconButton{Glyph::chevron_right, spec.next_tip});
    clicks.add = render_header_button(context, spec.add_enabled,
        chrome::DrawnIconButton{icons::plus, spec.add_tip});
    clicks.remove = render_header_button(context, spec.remove_enabled,
        chrome::DrawnIconButton{icons::trash, spec.remove_tip});
    return clicks;
}

struct row_spec_t {
    std::uint64_t key;  // Unique across lists, for double-click pairing.
    const char* label;
    const char* detail;
    bool selected;
    bool interactive;
};

struct row_result_t {
    bool clicked{};
    bool double_clicked{};
    struct nk_rect bounds{};
};

std::uint64_t last_click_key{};
std::uint32_t last_click_ticks{};

auto register_click(std::uint64_t key) -> bool {
    const auto now = SDL_GetTicks();
    const auto paired = last_click_key == key && now - last_click_ticks <= double_click_milliseconds;
    last_click_key = paired ? 0 : key;
    last_click_ticks = now;
    return paired;
}


auto render_list_row(struct nk_context* context, const row_spec_t& spec, bool occluded)
    -> row_result_t {
    nk_layout_row_dynamic(context, row_height, 1);
    row_result_t result;
    const auto hovered = nk_widget_is_hovered(context);
    const auto clicked = spec.interactive && !occluded &&
                         wormedit::ui::chrome::widget_is_clicked(context, NK_BUTTON_LEFT);
    if (nk_widget(&result.bounds, context) == NK_WIDGET_INVALID) return result;
    auto* canvas = nk_window_get_canvas(context);
    using wormedit::ui::theme::UiColor;
    if (spec.selected) nk_fill_rect(canvas, result.bounds, 4.0f, wormedit::ui::theme::ui(UiColor::selected));
    else if (hovered && spec.interactive)
        nk_fill_rect(canvas, result.bounds, 4.0f, wormedit::ui::theme::ui(UiColor::surface_hover));
    worm_ui_nuklear_draw_marker_row_text(context, result.bounds, spec.label, spec.detail);
    if (!clicked) return result;
    result.clicked = true;
    result.double_clicked = register_click(spec.key);
    return result;
}

void render_empty_list(struct nk_context* context, const char* text) {
    nk_layout_row_dynamic(context, row_height, 1);
    nk_label_colored(context, text, NK_TEXT_LEFT,
                     wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text_muted));
}

auto row_center(const row_result_t& row) -> std::pair<float, float> {
    return {row.bounds.x + row.bounds.w * 0.5f, row.bounds.y + row.bounds.h * 0.5f};
}

constexpr std::uint64_t key_bookmark = 1ULL << 62U;
constexpr std::uint64_t key_section = 2ULL << 62U;
constexpr std::uint64_t key_audio_bookmark = 3ULL << 62U;

void stamp_action(wormedit::ui::compose_ui_window_t& action, const wormedit::ui::compose_view_t& view) {
    action.stamp = wormedit::ui::request_stamp_t::of(view);
}

auto raise_compose(wormedit::ui::compose_ui_window_t& action, WormUiComposeActionKind kind) -> bool {
    if (action.compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return false;
    action.compose.kind = kind;
    return true;
}

void request_marker_navigation(wormedit::ui::compose_ui_window_t& action, bool previous, bool next) {
    if (action.kind != WORM_UI_WORKSPACE_ACTION_NONE) return;
    if (previous) action.kind = WORM_UI_WORKSPACE_ACTION_NAVIGATE_PREVIOUS_MARKER;
    else if (next) action.kind = WORM_UI_WORKSPACE_ACTION_NAVIGATE_NEXT_MARKER;
}

// ---- Beat bookmarks ----

void handle_bookmark_row(const wormedit::ui::compose_view_t& view, wormedit::ui::compose_ui_window_t& action,
                         const wormedit::ui::compose_bookmark_view_t& bookmark, const row_result_t& row) {
    if (!row.clicked) return;
    state.bookmark_id = bookmark.bookmark_id.value;
    if (row.double_clicked) {
        const auto [x, y] = row_center(row);
        (void)begin_compose_bookmark_rename_anchored(worm_ui_nuklear_compose_state().bookmark_ui.bookmark_rename,
                                                     view, bookmark.bookmark_id.value, x, y);
        return;
    }
    if (!raise_compose(action, WORM_UI_COMPOSE_ACTION_GO_TO_BOOKMARK)) return;
    action.compose.marker.bookmark_id.value = bookmark.bookmark_id.value;
    stamp_action(action, view);
}

void apply_bookmark_header(const wormedit::ui::compose_view_t& view, wormedit::ui::compose_ui_window_t& action,
                           const header_clicks_t& clicks) {
    request_marker_navigation(action, clicks.previous, clicks.next);
    if (clicks.add) {
        emit_compose_menu_command(action, view, "markers.add_bookmark");
        state.bookmark_id = 0;
    } else if (clicks.remove && selected_bookmark(view) &&
               raise_compose(action, WORM_UI_COMPOSE_ACTION_DELETE_BEAT_BOOKMARK)) {
        action.compose.marker.bookmark_id.value = state.bookmark_id;
    }
}

void handle_bookmark_list_activation(nk_context* context, const wormedit::ui::compose_view_t& view,
                                     wormedit::ui::compose_ui_window_t& action) {
    const auto id = action.compose.marker.bookmark_id;
    const auto bookmark = std::ranges::find(view.beat_bookmarks, id,
        &wormedit::ui::compose_bookmark_view_t::bookmark_id);
    if (bookmark != view.beat_bookmarks.end()) {
        const auto pointer = context->input.mouse.pos;
        const row_result_t row{.clicked = true, .double_clicked = register_click(key_bookmark | id.value),
            .bounds = nk_rect(pointer.x, pointer.y, 0, 0)};
        if (row.double_clicked) action.compose.kind = WORM_UI_COMPOSE_ACTION_NONE;
        handle_bookmark_row(view, action, *bookmark, row);
        return;
    }
    const auto audio = std::ranges::find(view.audio_bookmarks, id,
        &wormedit::ui::compose_audio_bookmark_view_t::bookmark_id);
    if (audio == view.audio_bookmarks.end()) return;
    state.audio_bookmark_id = id.value;
    copy_label(state.audio_bookmark_label, audio->label.data());
    copy_time(state.audio_bookmark_time, audio->audio_milliseconds);
}

void render_bookmarks(struct nk_context* context, const wormedit::ui::compose_view_t& view,
                      wormedit::ui::compose_ui_window_t& action) {
    const auto* selected = selected_bookmark(view);
    const auto editable = view.scene_available && !wormedit::ui::nuklear::frontend::is_compose_input_occluded(view);
    const header_spec_t spec{
        "Bookmarks", "Previous marker (bookmark or section edge)",
        "Next marker (bookmark or section edge)",
        editable ? "Add a bookmark at the cursor" : "Open a Compose chart to add bookmarks",
        selected ? "Delete the selected bookmark" : "Select a bookmark to delete it",
        view.scene_available && view.beat_marker_navigation_available, editable,
        editable && selected != nullptr};
    apply_bookmark_header(view, action, render_group_header(context, spec));
    const auto previous_action = action.compose.kind;
    if (wormedit::ui::nuklear::frontend::is_compose_input_occluded(view)) nk_widget_disable_begin(context);
    worm_ui_nuklear_render_bookmark_list(context, view.bookmark_chooser, &action.compose, &action.stamp,
        worm_ui_nuklear_compose_state().dock_layout.markers);
    if (wormedit::ui::nuklear::frontend::is_compose_input_occluded(view)) nk_widget_disable_end(context);
    if (previous_action == WORM_UI_COMPOSE_ACTION_NONE &&
        action.compose.kind == WORM_UI_COMPOSE_ACTION_GO_TO_BOOKMARK)
        handle_bookmark_list_activation(context, view, action);
    selected = selected_bookmark(view);
    if (!selected) return;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    if (!editable) nk_widget_disable_begin(context);
    const auto move = wormedit::ui::chrome::button_label(context, "Move selected bookmark to cursor");
    if (!editable) nk_widget_disable_end(context);
    if (move && editable && raise_compose(action, WORM_UI_COMPOSE_ACTION_SET_BEAT_BOOKMARK_POSITION))
        action.compose.marker.bookmark_id.value = selected->bookmark_id.value;
}

// ---- Beat sections ----

void format_section_range(char (&text)[64], const wormedit::ui::compose_section_view_t& section) {
    std::snprintf(text, sizeof(text), "m%llu-m%llu",
                  static_cast<unsigned long long>(section.begin_measure_number),
                  static_cast<unsigned long long>(section.end_measure_number));
}

void handle_section_row(const wormedit::ui::compose_view_t& view, const wormedit::ui::compose_section_view_t& section,
                        const row_result_t& row) {
    if (!row.clicked) return;
    state.section_id = section.section_id.value;
    if (!row.double_clicked) return;
    const auto [x, y] = row_center(row);
    (void)begin_compose_section_label_inline(worm_ui_nuklear_compose_state().bookmark_ui.bookmark_rename, view,
                                             section.section_id.value, x, y);
}

void apply_section_header(const wormedit::ui::compose_view_t& view, wormedit::ui::compose_ui_window_t& action,
                          const header_clicks_t& clicks) {
    request_marker_navigation(action, clicks.previous, clicks.next);
    if (clicks.add && raise_compose(action, WORM_UI_COMPOSE_ACTION_ADD_BEAT_SECTION)) {
        action.compose.marker.section_id.value = 0;
        action.compose.marker.label.clear();
        state.section_id = 0;
    } else if (clicks.remove && selected_section(view) &&
               raise_compose(action, WORM_UI_COMPOSE_ACTION_DELETE_BEAT_SECTION)) {
        action.compose.marker.section_id.value = state.section_id;
    }
}

void render_section_edge_buttons(struct nk_context* context, const wormedit::ui::compose_view_t& view,
                                 wormedit::ui::compose_ui_window_t& action,
                                 const wormedit::ui::compose_section_view_t& selected) {
    const auto editable = view.scene_available && !wormedit::ui::nuklear::frontend::is_compose_input_occluded(view);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    if (!editable) nk_widget_disable_begin(context);
    const auto set_begin = wormedit::ui::chrome::button_label(context, "Set start to cursor");
    const auto set_end = wormedit::ui::chrome::button_label(context, "Set end to cursor");
    if (!editable) nk_widget_disable_end(context);
    if (!editable || (!set_begin && !set_end)) return;
    const auto kind = set_begin ? WORM_UI_COMPOSE_ACTION_SET_BEAT_SECTION_BEGIN
                                : WORM_UI_COMPOSE_ACTION_SET_BEAT_SECTION_END;
    if (raise_compose(action, kind)) action.compose.marker.section_id.value = selected.section_id.value;
}

void render_sections(struct nk_context* context, const wormedit::ui::compose_view_t& view,
                     wormedit::ui::compose_ui_window_t& action) {
    const auto* selected = selected_section(view);
    const auto editable = view.scene_available && !wormedit::ui::nuklear::frontend::is_compose_input_occluded(view);
    const header_spec_t spec{
        "Sections", "Previous marker (bookmark or section edge)",
        "Next marker (bookmark or section edge)",
        !editable ? "Open a Compose chart to add sections"
        : view.beat_section_selection_span_available ? "Add a section from the selected span"
                                                     : "Add a one-snap section at the cursor",
        selected ? "Delete the selected section" : "Select a section to delete it",
        view.scene_available && view.beat_marker_navigation_available, editable,
        editable && selected != nullptr};
    apply_section_header(view, action, render_group_header(context, spec));
    if (view.beat_sections.size() == 0) render_empty_list(context, "No sections");
    for (std::size_t index = 0; index < view.beat_sections.size(); ++index) {
        const auto& section = view.beat_sections[index];
        char range[64]{};
        format_section_range(range, section);
        const auto row = render_list_row(context,
            {key_section | section.section_id.value, section.label.data() && section.label.data()[0] ? section.label.data() : "(unnamed)",
             range, section.section_id.value == state.section_id, true}, wormedit::ui::nuklear::frontend::is_compose_input_occluded(view));
        handle_section_row(view, section, row);
    }
    if (selected) render_section_edge_buttons(context, view, action, *selected);
}

// ---- Audio-time markers: the same grouping, with a compact form for the typed times. ----

void request_audio_navigation(wormedit::ui::compose_ui_window_t& action, bool previous, bool next) {
    if (action.compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    if (previous) action.compose.kind = WORM_UI_COMPOSE_ACTION_NAVIGATE_PREVIOUS_AUDIO_MARKER;
    else if (next) action.compose.kind = WORM_UI_COMPOSE_ACTION_NAVIGATE_NEXT_AUDIO_MARKER;
}

auto audio_navigation_tip(const wormedit::ui::compose_view_t& view, bool previous) -> const char* {
    if (!view.audio_marker_navigation_available) return "No audio-time bookmarks or section boundaries";
    if (!view.audio_marker_transport_available) return "Start preview once to compile its seekable timeline";
    return previous ? "Previous audio-time marker" : "Next audio-time marker";
}

void render_audio_form_fields(struct nk_context* context, bool bookmark) {
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    auto& label = bookmark ? state.audio_bookmark_label : state.audio_section_label;
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD, label.data(),
                                                           label.size(), nk_filter_default);
    if (bookmark) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
            state.audio_bookmark_time.data(), state.audio_bookmark_time.size(), nk_filter_default);
        return;
    }
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.audio_section_begin.data(), state.audio_section_begin.size(), nk_filter_default);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.audio_section_end.data(), state.audio_section_end.size(), nk_filter_default);
}

void fill_audio_bookmark_action(wormedit::ui::compose_ui_window_t& action, bool update) {
    action.compose.marker.bookmark_id.value = state.audio_bookmark_id;
    action.compose.marker.label = state.audio_bookmark_label.data();
    action.compose.marker.audio_begin = state.audio_bookmark_time.data();
    action.compose.kind = update ? WORM_UI_COMPOSE_ACTION_UPDATE_AUDIO_BOOKMARK
                                   : WORM_UI_COMPOSE_ACTION_ADD_AUDIO_BOOKMARK;
}

void fill_audio_section_action(wormedit::ui::compose_ui_window_t& action, bool update) {
    action.compose.marker.section_id.value = state.audio_section_id;
    action.compose.marker.label = state.audio_section_label.data();
    action.compose.marker.audio_begin = state.audio_section_begin.data();
    action.compose.marker.audio_end = state.audio_section_end.data();
    action.compose.kind = update ? WORM_UI_COMPOSE_ACTION_UPDATE_AUDIO_SECTION
                                   : WORM_UI_COMPOSE_ACTION_ADD_AUDIO_SECTION;
}

void render_audio_bookmarks(struct nk_context* context, const wormedit::ui::compose_view_t& view,
                            wormedit::ui::compose_ui_window_t& action) {
    const auto* selected = selected_audio_bookmark(view);
    const auto editable = view.scene_available;
    const auto navigation = view.audio_marker_navigation_available && view.audio_marker_transport_available;
    const header_spec_t spec{
        "Audio-time bookmarks", audio_navigation_tip(view, true), audio_navigation_tip(view, false),
        editable ? "Add a bookmark at the typed time" : "Open a Compose chart to add bookmarks",
        selected ? "Delete the selected bookmark" : "Select a bookmark to delete it",
        view.scene_available && navigation, editable, editable && selected != nullptr};
    const auto clicks = render_group_header(context, spec);
    request_audio_navigation(action, clicks.previous, clicks.next);
    if (view.audio_bookmarks.size() == 0) render_empty_list(context, "No audio-time bookmarks");
    for (std::size_t index = 0; index < view.audio_bookmarks.size(); ++index) {
        const auto& bookmark = view.audio_bookmarks[index];
        char time[48]{};
        std::snprintf(time, sizeof(time), "%lld ms", static_cast<long long>(bookmark.audio_milliseconds));
        const auto row = render_list_row(context,
            {key_audio_bookmark | bookmark.bookmark_id.value, bookmark.label.data() && bookmark.label.data()[0] ? bookmark.label.data() : "(unnamed)",
             time, bookmark.bookmark_id.value == state.audio_bookmark_id, true}, wormedit::ui::nuklear::frontend::is_compose_input_occluded(view));
        if (!row.clicked) continue;
        state.audio_bookmark_id = bookmark.bookmark_id.value;
        copy_label(state.audio_bookmark_label, bookmark.label.data());
        copy_time(state.audio_bookmark_time, bookmark.audio_milliseconds);
    }
    render_audio_form_fields(context, true);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    if (!editable || !selected) nk_widget_disable_begin(context);
    const auto apply = wormedit::ui::chrome::button_label(context, "Apply label and time");
    if (!editable || !selected) nk_widget_disable_end(context);
    if (action.compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    if (clicks.add && editable) fill_audio_bookmark_action(action, false);
    else if (apply && selected) fill_audio_bookmark_action(action, true);
    else if (clicks.remove && selected) {
        action.compose.marker.bookmark_id.value = selected->bookmark_id.value;
        action.compose.kind = WORM_UI_COMPOSE_ACTION_DELETE_AUDIO_BOOKMARK;
    }
}

void render_audio_sections(struct nk_context* context, const wormedit::ui::compose_view_t& view,
                           wormedit::ui::compose_ui_window_t& action) {
    const auto* selected = selected_audio_section(view);
    const auto editable = view.scene_available;
    const auto navigation = view.audio_marker_navigation_available && view.audio_marker_transport_available;
    const header_spec_t spec{
        "Audio-time sections", audio_navigation_tip(view, true), audio_navigation_tip(view, false),
        editable ? "Add a section from the typed times" : "Open a Compose chart to add sections",
        selected ? "Delete the selected section" : "Select a section to delete it",
        view.scene_available && navigation, editable, editable && selected != nullptr};
    const auto clicks = render_group_header(context, spec);
    request_audio_navigation(action, clicks.previous, clicks.next);
    if (view.audio_sections.size() == 0) render_empty_list(context, "No audio-time sections");
    for (std::size_t index = 0; index < view.audio_sections.size(); ++index) {
        const auto& section = view.audio_sections[index];
        char range[64]{};
        std::snprintf(range, sizeof(range), "%lld-%lld ms",
                      static_cast<long long>(section.begin_audio_milliseconds),
                      static_cast<long long>(section.end_audio_milliseconds));
        const auto row = render_list_row(context,
            {key_audio_bookmark | (1ULL << 61U) | section.section_id.value, section.label.data() && section.label.data()[0] ? section.label.data() : "(unnamed)",
             range, section.section_id.value == state.audio_section_id, true}, wormedit::ui::nuklear::frontend::is_compose_input_occluded(view));
        if (!row.clicked) continue;
        state.audio_section_id = section.section_id.value;
        copy_label(state.audio_section_label, section.label.data());
        copy_time(state.audio_section_begin, section.begin_audio_milliseconds);
        copy_time(state.audio_section_end, section.end_audio_milliseconds);
    }
    render_audio_form_fields(context, false);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
    if (!editable || !selected) nk_widget_disable_begin(context);
    const auto apply = wormedit::ui::chrome::button_label(context, "Apply label and times");
    if (!editable || !selected) nk_widget_disable_end(context);
    if (action.compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    if (clicks.add && editable) fill_audio_section_action(action, false);
    else if (apply && selected) fill_audio_section_action(action, true);
    else if (clicks.remove && selected) {
        action.compose.marker.section_id.value = selected->section_id.value;
        action.compose.kind = WORM_UI_COMPOSE_ACTION_DELETE_AUDIO_SECTION;
    }
}

void render_song_preview_buttons(struct nk_context* context, const wormedit::ui::compose_view_t& view,
                                 wormedit::ui::compose_ui_window_t& action) {
    const auto& span = view.preview_span;
    const auto button = [&](const char* label, bool enabled) {
        if (!enabled) nk_widget_disable_begin(context);
        const auto clicked = wormedit::ui::chrome::button_label(context, label);
        if (!enabled) nk_widget_disable_end(context);
        return clicked && enabled;
    };
    const auto columns = nk_window_get_content_region(context).w >= 280 ? 2 : 1;
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, columns);
    const auto apply = button("Apply typed times", view.scene_available);
    const auto cursor = button("Start at cursor", view.scene_available);
    const auto selection = button("From selection", view.preview_audio_range.available);
    const auto clear = button("Clear preview", span.available && !span.chart_override);
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, span.chart_override ? columns : 1);
    const auto song = span.chart_override && button("Use song preview", true);
    if (button("Export preview audio…", span.available))
        worm_ui_nuklear_compose_state().preview_audio.begin_from_preview(view);
    if (action.compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    if (apply) {
        action.compose.marker.audio_begin = state.preview_start.data();
        action.compose.marker.audio_end = state.preview_end.data();
        action.compose.kind = WORM_UI_COMPOSE_ACTION_SET_PREVIEW;
    } else if (cursor) action.compose.kind = WORM_UI_COMPOSE_ACTION_SET_PREVIEW_START_AT_CURSOR;
    else if (selection) action.compose.kind = WORM_UI_COMPOSE_ACTION_SET_PREVIEW_FROM_SELECTION;
    else if (clear) action.compose.kind = WORM_UI_COMPOSE_ACTION_CLEAR_PREVIEW;
    else if (song) action.compose.kind = WORM_UI_COMPOSE_ACTION_USE_SONG_PREVIEW;
}

// The song preview (open question 26): typed start and optional end in milliseconds.
// An empty end keeps the preview point-only.
void render_song_preview(struct nk_context* context, const wormedit::ui::compose_view_t& view,
                         wormedit::ui::compose_ui_window_t& action) {
    nk_layout_row_dynamic(context, header_height, 1);
    nk_label_colored(context, view.preview_span.chart_override ? "Song preview · this chart's own" : "Song preview",
                     NK_TEXT_LEFT, wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text_bright));
    if (!view.preview_span.available) render_empty_list(context, "No preview set");
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 2);
    nk_label(context, "Start (ms)", NK_TEXT_LEFT);
    const auto end_label = nk_widget_bounds(context);
    nk_label(context, "End (ms)", NK_TEXT_LEFT);
    if (wormedit::ui::nuklear::tooltip::hovered(context, end_label))
        wormedit::ui::nuklear::tooltip::text(context, "Leave the end empty for a point-only preview.");
    nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 2);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.preview_start.data(), state.preview_start.size(), nk_filter_decimal);
    (void)wormedit::ui::chrome::worm_ui_nuklear_text_field(context, NK_EDIT_FIELD,
        state.preview_end.data(), state.preview_end.size(), nk_filter_decimal);
    render_song_preview_buttons(context, view, action);
}

} // namespace

void worm_ui_nuklear_draw_marker_row_text(nk_context* context, struct nk_rect bounds,
                                         const char* text, const char* detail) {
    auto* canvas = nk_window_get_canvas(context);
    const auto* font = context->style.font;
    const auto detail_width = detail && font
        ? font->width(font->userdata, font->height, detail, static_cast<int>(std::strlen(detail)))
        : 0.0f;
    const auto text_color = wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text);
    const auto muted = wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text_muted);
    const auto label_width = std::max(0.0f, bounds.w - 3.0f * row_text_inset - detail_width);
    const auto label = wormedit::ui::chrome::fit_text_with_ellipsis(font, text, label_width,
        wormedit::ui::chrome::ellipsis_overflow_t::marker_bytes);
    nk_draw_text(canvas, nk_rect(bounds.x + row_text_inset, bounds.y + 3.0f, label_width, bounds.h - 3.0f),
                 label.c_str(), static_cast<int>(label.size()), font, nk_rgba(0, 0, 0, 0), text_color);
    if (!detail) return;
    nk_draw_text(canvas, nk_rect(bounds.x + bounds.w - row_text_inset - detail_width, bounds.y + 3.0f,
                                 detail_width + 1.0f, bounds.h - 3.0f),
                 detail, static_cast<int>(std::strlen(detail)), font, nk_rgba(0, 0, 0, 0), muted);
}

void worm_ui_nuklear_reset_compose_markers(void) {
    state = {};
}

void worm_ui_nuklear_render_compose_markers(struct nk_context* context,
                                            const wormedit::ui::compose_view_t* view,
                                            wormedit::ui::compose_ui_window_t* action) {
    if (!context || !view || !action) {
        return;
    }
    synchronize(*view);
    worm_ui_nuklear_render_compose_export_cuts(context, *view, action->compose, action->stamp);
    render_bookmarks(context, *view, *action);
    render_sections(context, *view, *action);
    render_audio_bookmarks(context, *view, *action);
    render_audio_sections(context, *view, *action);
    render_song_preview(context, *view, *action);
}
