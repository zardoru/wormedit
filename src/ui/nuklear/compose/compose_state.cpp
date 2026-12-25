#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/nuklear/compose/compose_layers_state.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/frontend/setup_view.h"
#include "ui/field/rect.h"

#include <algorithm>
#include <wormedit/core/rational.h>
#include "core/text_util.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/export_cut_frames.h>
#include "ui/nuklear/compose/compose_resources.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"
#include "ui/nuklear/render/arrow_glyph.h"
#include "ui/nuklear/render/theme.h"
#include "wormedit/nuklear_config.h"

#include <wormedit/core/numeric_text.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <span>
#include <string_view>
#include <utility>


namespace wormedit::ui::chrome {

auto PopupContextStamp::from(const compose_view_t& view, std::uint64_t object) -> PopupContextStamp {
    return from(request_stamp_t::of(view), object);
}

auto PopupContextStamp::from(const setup_view_t& view, std::uint64_t chart) -> PopupContextStamp {
    return {view.song_id.value, view.session_generation, view.document_revision, chart};
}
} // namespace wormedit::ui::chrome

void reset_armed_resource(worm_ui_nuklear_compose_state_t& state,
                          compose_resource_reset_reason_t reason) {
    state.resource_picker.armed_resource_id = 0;
    state.sounds->catalog.armed_from_sounds_dock = state.bga_catalog->armed_from_bga_dock = false;
    state.pointer_capture.draw_source = {};
    state.resource_picker.resource_pointer_mode = worm_ui_nuklear_compose_resource_pointer_mode_t::off;
    if (reason != compose_resource_reset_reason_t::source_cleared) {
        state.resource_picker.resource_selection_chart_id = state.resource_picker.resource_selection_object_id =
            state.resource_picker.resource_selection_assigned_id = 0;
    }
}

auto armed_resource_origin(const worm_ui_nuklear_compose_state_t& state) -> compose_resource_origin_t {
    if (state.bga_catalog->armed_from_bga_dock) return compose_resource_origin_t::bga;
    return state.sounds->catalog.armed_from_sounds_dock ? compose_resource_origin_t::sounds : compose_resource_origin_t::selection;
}

void set_armed_resource(worm_ui_nuklear_compose_state_t& state, std::uint64_t id,
                        compose_resource_origin_t origin) {
    if (!id) {
        reset_armed_resource(state, compose_resource_reset_reason_t::source_cleared);
        return;
    }
    state.resource_picker.armed_resource_id = id;
    state.sounds->catalog.armed_from_sounds_dock = origin == compose_resource_origin_t::sounds;
    state.bga_catalog->armed_from_bga_dock = origin == compose_resource_origin_t::bga;
    if (origin == compose_resource_origin_t::sounds)
        state.resource_picker.resource_filter = worm_ui_nuklear_compose_resource_filter_t::sample;
    else if (origin == compose_resource_origin_t::bga)
        state.resource_picker.resource_filter = worm_ui_nuklear_compose_resource_filter_t::bga;
}

namespace {
template<class Note>
auto compose_layer_fill(const Note& note) -> nk_color {
    if (note.semantic_color_visible)
        return nk_rgba(note.semantic_red, note.semantic_green, note.semantic_blue,
                       note.semantic_alpha);
    return wormedit::ui::theme::compose(wormedit::ui::theme::ComposeColor::semantic_layer_none);
}
auto compose_kind_fill(const wormedit::ui::compose_note_view_t& note, nk_color color) -> nk_color {
    // Invisible notes remain editable, but their fill distinguishes them from visible notes.
    if (note.kind == wormedit::note_kind_t::invisible) color.a = static_cast<nk_byte>(static_cast<unsigned>(color.a) * 3 / 5);
    return color;
}
auto compose_snap_fill(std::uint8_t snap_class) -> nk_color {
    const auto color = wormedit::ui::arrow_snap_color(snap_class);
    return nk_rgb(color.r, color.g, color.b);
}
auto next_ordered_resource(std::span<const std::uint64_t> ids,
                           std::uint64_t placed_resource_id) -> std::uint64_t {
    const auto current = std::ranges::find(ids, placed_resource_id);
    return current != ids.end() && current + 1 != ids.end() ? *(current + 1) : 0;
}
}

auto compose_note_is_transient(const wormedit::ui::compose_view_t& view,
                               const wormedit::ui::compose_note_view_t& note) -> bool {
    return note.proposal_ghost || note.proposal_origin || note.paint_preview ||
        note.paint_erase_preview || note.paint_invalid_preview ||
        (view.hover_note_visible && note.note_id.value == view.hover_note_id.value);
}

auto compose_arrow_layer_outline_visible(worm_ui_nuklear_compose_color_view_t color_view,
    const wormedit::ui::compose_view_t& view, const wormedit::ui::compose_note_view_t& note) -> bool {
    return color_view == worm_ui_nuklear_compose_color_view_t::layer &&
           note.semantic_color_visible && !compose_note_is_transient(view, note);
}

auto compose_note_base_fill(worm_ui_nuklear_compose_color_view_t color_view,
                            const wormedit::ui::compose_note_view_t& note) -> nk_color {
    if (color_view == worm_ui_nuklear_compose_color_view_t::layer)
        return compose_kind_fill(note, compose_layer_fill(note));
    if (color_view == worm_ui_nuklear_compose_color_view_t::snap ||
        (note.glyph >= wormedit::lane_glyph_t::arrow_left && note.glyph <= wormedit::lane_glyph_t::arrow_right)) return compose_kind_fill(note, compose_snap_fill(note.snap_class));
    const auto colors=wormedit::ui::theme::compose_key_color(note.key_color, note.lane_id);
    return compose_kind_fill(note, note.kind == wormedit::note_kind_t::hold || note.kind == wormedit::note_kind_t::roll ? colors.long_note.value_or(colors.note) : colors.note);
}

auto compose_note_base_fill(worm_ui_nuklear_compose_color_view_t color_view,
                            const wormedit::ui::compose_hold_view_t& hold) -> nk_color {
    if (color_view == worm_ui_nuklear_compose_color_view_t::layer)
        return compose_layer_fill(hold);
    if (color_view == worm_ui_nuklear_compose_color_view_t::snap)
        return compose_snap_fill(hold.snap_class);
    return wormedit::ui::theme::compose_key_color(hold.key_color, hold.lane_id).hold_body;
}

static auto wheel_has_fraction(double value) -> bool {
    return std::abs(value - std::round(value)) > 1e-6;
}

auto worm_ui_nuklear_normalize_compose_wheel(double x, double y, double mouse_x,
    double mouse_y, std::uint16_t modifiers, bool flipped, bool fractional_is_smooth)
    -> std::optional<worm_ui_nuklear_compose_wheel_event_t> {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(mouse_x) ||
        !std::isfinite(mouse_y)) return std::nullopt;
    const auto sign = flipped ? 1.0 : -1.0;
    return worm_ui_nuklear_compose_wheel_event_t{
        .delta_x = x * sign, .delta_y = y * sign,
        .mouse_x = mouse_x, .mouse_y = mouse_y, .modifiers = modifiers,
        .coarse_steps = !(fractional_is_smooth && (wheel_has_fraction(x) || wheel_has_fraction(y)) &&
                          (!worm_ui_nuklear_wheel_smooth_below_one_unit ||
                           std::max(std::abs(x), std::abs(y)) < 1.0))};
}

auto worm_ui_nuklear_compose_canvas_input_available(const wormedit::ui::compose_view_t* view,
    bool window_focused, bool text_owned, bool ime_owned) -> bool {
    return view && view->visible && view->scene_available && window_focused &&
        !wormedit::ui::nuklear::frontend::is_compose_input_occluded(*view) && !text_owned && !ime_owned;
}

auto worm_ui_nuklear_begin_shift_range(worm_ui_nuklear_compose_state_t& state,
    std::uint8_t shift_keys) -> bool {
    if (shift_keys == 0 || state.range_selection.space_range_hold_active) return false;
    state.range_selection.shift_range_keys = shift_keys;
    state.range_selection.space_range_hold_active = true;
    state.range_selection.space_range_hold_moved = false;
    return true;
}

auto worm_ui_nuklear_release_shift_range(worm_ui_nuklear_compose_state_t& state,
    std::uint8_t released_key) -> bool {
    if (!state.range_selection.space_range_hold_active || state.range_selection.space_range_latched || released_key == 0) return false;
    state.range_selection.shift_range_keys &= static_cast<std::uint8_t>(~released_key);
    return state.range_selection.shift_range_keys == 0;
}

auto worm_ui_nuklear_alt_wheel_step(worm_ui_nuklear_compose_state_t& state,
    double delta, bool alt, std::uint64_t now_ms) -> int {
    if (!alt || delta == 0.0) {
        state.range_selection.alt_wheel_last_event_ms.reset();
        return 0;
    }
    if (!std::isfinite(delta)) return 0;
    const auto previous = state.range_selection.alt_wheel_last_event_ms;
    state.range_selection.alt_wheel_last_event_ms = now_ms;
    // SDL generally emits no terminating zero event: a quiet interval ends the burst.
    constexpr std::uint64_t quiet_interval_ms = 150;
    if (previous && now_ms >= *previous && now_ms - *previous < quiet_interval_ms) return 0;
    return delta > 0.0 ? 1 : -1;
}

namespace {

auto compose_file_dialog_state() -> wormedit::ui::file_dialog_slot_t& {
    static wormedit::ui::file_dialog_slot_t state;
    return state;
}

struct inline_timing_rational_t {
    std::int64_t numerator{};
    std::uint64_t denominator{1};
};

auto parse_timing_unsigned(std::string_view text) -> std::optional<std::uint64_t> {
    std::uint64_t value{};
    return wormedit::parse_integer(text, value) ? std::optional{value} : std::nullopt;
}

auto signed_timing_magnitude(std::uint64_t magnitude, bool negative)
    -> std::optional<std::int64_t> {
    constexpr auto maximum = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (magnitude > maximum + static_cast<std::uint64_t>(negative)) return std::nullopt;
    if (negative && magnitude == maximum + 1) return std::numeric_limits<std::int64_t>::min();
    const auto value = static_cast<std::int64_t>(magnitude);
    return negative ? -value : value;
}

auto parse_timing_fraction(std::string_view text, bool negative)
    -> std::optional<inline_timing_rational_t> {
    const auto slash = text.find('/');
    if (slash == std::string_view::npos || text.find('/', slash + 1) != std::string_view::npos)
        return std::nullopt;
    const auto magnitude = parse_timing_unsigned(wormedit::text_util::trim(text.substr(0, slash), wormedit::text_util::ascii_whitespace));
    const auto denominator = parse_timing_unsigned(wormedit::text_util::trim(text.substr(slash + 1), wormedit::text_util::ascii_whitespace));
    if (!magnitude || !denominator || *denominator == 0) return std::nullopt;
    const auto reduced = wormedit::rows_to_fraction(*magnitude, *denominator);
    const auto numerator = signed_timing_magnitude(reduced.numerator, negative);
    if (!numerator) return std::nullopt;
    return inline_timing_rational_t{*numerator, reduced.denominator};
}

auto parse_timing_scalar(std::string_view text) -> std::optional<inline_timing_rational_t> {
    text = wormedit::text_util::trim(text, wormedit::text_util::ascii_whitespace);
    if (text.find('/') == std::string_view::npos) {
        const auto parsed = wormedit::parse_exact_decimal(text);
        if (!parsed) return std::nullopt;
        return inline_timing_rational_t{parsed->numerator, parsed->denominator};
    }
    bool negative{};
    if (!text.empty() && (text.front() == '+' || text.front() == '-')) {
        negative = text.front() == '-';
        text.remove_prefix(1);
    }
    return parse_timing_fraction(text, negative);
}


auto timing_stage_primary_text(const wormedit::ui::timing_view_t& view) -> const char* {
    if (view.stage_lane == wormedit::timing_lane_kind_t::warp)
        return view.stage_secondary_numerator_text.c_str();
    return view.stage_primary_numerator_text.c_str();
}

auto inline_timing_number_allowed(wormedit::timing_lane_kind_t lane, inline_timing_rational_t value)
    -> bool {
    switch (lane) {
    case wormedit::timing_lane_kind_t::bpm: return value.numerator != 0; // The chart decides on a negative one.
    case wormedit::timing_lane_kind_t::speed:
    case wormedit::timing_lane_kind_t::stop:
    case wormedit::timing_lane_kind_t::delay: return value.numerator >= 0;
    case wormedit::timing_lane_kind_t::warp: return value.numerator > 0 && value.denominator == 1;
    case wormedit::timing_lane_kind_t::anchor: return value.numerator >= 0 && value.denominator == 1;
    case wormedit::timing_lane_kind_t::volume: return value.numerator >= 0 && value.numerator <= 100 && value.denominator == 1;
    case wormedit::timing_lane_kind_t::sample_set: return value.numerator >= 0 && value.numerator <= 3 && value.denominator == 1;
    case wormedit::timing_lane_kind_t::scroll: return true;
    case wormedit::timing_lane_kind_t::kiai: return false;
    }
    return false;
}

void set_inline_timing_number(wormedit::ui::timing_edit_request_t& timing, wormedit::timing_lane_kind_t lane,
                              inline_timing_rational_t value) {
    char numerator[64]{};
    char denominator[64]{};
    std::snprintf(numerator, sizeof(numerator), "%lld",
                  static_cast<long long>(value.numerator));
    std::snprintf(denominator, sizeof(denominator), "%llu",
                  static_cast<unsigned long long>(value.denominator));
    if (lane == wormedit::timing_lane_kind_t::warp) {
        timing.secondary_numerator_text = numerator;
        timing.secondary_denominator_text = denominator;
        timing.secondary_value = static_cast<double>(value.numerator);
    } else {
        timing.primary_numerator_text = numerator;
        timing.primary_denominator_text = denominator;
        timing.value = wormedit::to_double(value);
    }
}

} // namespace

auto worm_ui_nuklear_compose_file_dialog_begin() -> std::optional<std::uint64_t> {
    return compose_file_dialog_state().begin();
}

void worm_ui_nuklear_compose_file_dialog_complete(
    std::uint64_t generation, std::string path, std::string error, bool canceled) {
    compose_file_dialog_state().complete(generation, std::move(path), std::move(error), canceled);
}

auto worm_ui_nuklear_compose_file_dialog_take()
    -> std::optional<wormedit::ui::file_dialog_result_t> {
    return compose_file_dialog_state().take();
}

auto worm_ui_nuklear_compose_file_dialog_open() -> bool {
    return compose_file_dialog_state().open();
}

worm_ui_nuklear_compose_state_t::worm_ui_nuklear_compose_state_t() = default;
worm_ui_nuklear_compose_state_t::~worm_ui_nuklear_compose_state_t() = default;
worm_ui_nuklear_compose_state_t::worm_ui_nuklear_compose_state_t(const worm_ui_nuklear_compose_state_t&) = default;
worm_ui_nuklear_compose_state_t::worm_ui_nuklear_compose_state_t(worm_ui_nuklear_compose_state_t&&) noexcept = default;
auto worm_ui_nuklear_compose_state_t::operator=(const worm_ui_nuklear_compose_state_t&)
    -> worm_ui_nuklear_compose_state_t& = default;
auto worm_ui_nuklear_compose_state_t::operator=(worm_ui_nuklear_compose_state_t&&) noexcept
    -> worm_ui_nuklear_compose_state_t& = default;

auto worm_ui_nuklear_compose_state() noexcept -> worm_ui_nuklear_compose_state_t& {
    static worm_ui_nuklear_compose_state_t state;
    return state;
}

auto worm_ui_nuklear_update_bgm_column_count_input_owner(
    worm_ui_nuklear_compose_state_t& state, std::uint64_t chart_id,
    std::uint64_t revision, bool editable, bool field_clicked, bool edit_active,
    bool edit_finished) -> bool {
    auto& edit = state.inline_offset.bgm_column_count_edit;
    if (!editable || chart_id == 0) {
        edit = {};
        return false;
    }
    if (!edit.initialized || edit.chart_id != chart_id || edit.revision != revision) {
        edit = {};
        edit.chart_id = chart_id;
        edit.revision = revision;
        edit.initialized = true;
    }
    if (edit.release_pending) return edit.input_owned;
    if (edit_finished) {
        edit.input_owned = edit.input_owned || field_clicked || edit_active;
        edit.release_pending = edit.input_owned;
    } else if (field_clicked || edit_active) {
        edit.input_owned = true;
        edit.release_pending = false;
    } else if (edit.input_owned) {
        // Losing Nuklear's active flag can precede queued key dispatch too.
        // Keep ownership for this frame and release it on the next update.
        edit.release_pending = true;
    }
    return edit.input_owned;
}

void worm_ui_nuklear_retire_bgm_column_count_input_owner(
    worm_ui_nuklear_compose_state_t& state, const nk_context* context) {
    auto& edit = state.inline_offset.bgm_column_count_edit;
    if (!edit.release_pending) return;
    if (!wormedit::ui::chrome::popup_update_release_pending(
            context, edit.release_pending, wormedit::ui::chrome::PopupReleaseKeys::all))
        edit.input_owned = false;
}

void worm_ui_nuklear_update_compose_release_latches(
    worm_ui_nuklear_compose_state_t& state, const nk_context* context) {
    using namespace wormedit::ui::chrome;
    (void)popup_update_release_pending(context, state.bga_catalog->bga_renumber_release_pending);
    (void)popup_update_release_pending(context, state.sounds->slots.keysound_renumber_release_pending);
    (void)popup_update_release_pending(context, state.sounds->slots.keysound_slot_release_pending);
    (void)popup_update_release_pending(context, state.bookmark_ui.bookmark_chooser.release_pending, PopupReleaseKeys::all);
    (void)popup_update_release_pending(context, state.sound_picker_ui.sound_picker.release_pending, PopupReleaseKeys::all);
    (void)popup_update_release_pending(context, state.bookmark_ui.bookmark_rename.release_pending, PopupReleaseKeys::text);
    worm_ui_nuklear_retire_bgm_column_count_input_owner(state, context);
}

void worm_ui_nuklear_reset_draw_right_capture(worm_ui_nuklear_compose_state_t& state) {
    state.pointer_capture.draw_right_candidate = state.pointer_capture.draw_erase_pointer_active = false;
    state.pointer_capture.draw_right_press_pending = state.pointer_capture.draw_right_release_pending = state.pointer_capture.draw_right_native_down = false;
    state.pointer_capture.draw_right_dragged = false;
    state.pointer_capture.draw_right_screen_x = state.pointer_capture.draw_right_screen_y = 0;
    state.pointer_capture.draw_right_current_screen_x = state.pointer_capture.draw_right_current_screen_y = 0;
    state.pointer_capture.draw_right_anchor_x = state.pointer_capture.draw_right_anchor_y = 0;
}

void worm_ui_nuklear_advance_resource_picker(std::uint64_t placed_resource_id,
                                              std::uint64_t next_resource_id) {
    auto& state = worm_ui_nuklear_compose_state();
    if (placed_resource_id == 0 || state.resource_picker.armed_resource_id != placed_resource_id) {
        return;
    }
    if (state.bga_catalog->armed_from_bga_dock) {
        if (!state.bga_catalog->bga_auto_increment_on_place ||
            state.resource_picker.resource_filter != worm_ui_nuklear_compose_resource_filter_t::bga) return;
        if (std::ranges::find(state.bga_catalog->bga_advance_ids, placed_resource_id) ==
            state.bga_catalog->bga_advance_ids.end()) {
            state.bga_catalog->bga_auto_increment_on_place = false;
            state.resource_picker.resource_pointer_mode = worm_ui_nuklear_compose_resource_pointer_mode_t::off;
            return;
        }
        next_resource_id = next_ordered_resource(state.bga_catalog->bga_advance_ids, placed_resource_id);
        if (next_resource_id) {
            const std::array next{next_resource_id};
            worm_ui_keysound_clear(state.bga_catalog->bga_selection);
            worm_ui_keysound_select_all(state.bga_catalog->bga_selection, next);
            state.bga_catalog->bga_reveal_primary = true;
        } else {
            state.bga_catalog->bga_auto_increment_on_place = false;
            state.resource_picker.resource_pointer_mode = worm_ui_nuklear_compose_resource_pointer_mode_t::off;
        }
        if (next_resource_id) {
            set_armed_resource(state, next_resource_id, compose_resource_origin_t::bga);
            if (state.pointer_capture.draw_source.is_bga()) state.pointer_capture.draw_source.id = {next_resource_id};
        }
        return;
    }
    if (!state.resource_picker.auto_increment_on_place) return;
    if (state.sounds->catalog.armed_from_sounds_dock) {
        next_resource_id = next_visible_keysound(state.sounds->catalog.keysound_advance_rows, placed_resource_id);
        if (next_resource_id) {
            const std::array next{next_resource_id};
            worm_ui_keysound_clear(state.sounds->catalog.keysound_selection);
            worm_ui_keysound_select_all(state.sounds->catalog.keysound_selection, next);
            state.sounds->catalog.keysound_reveal_primary = true;
        }
    }
    if (next_resource_id == 0) {
        state.resource_picker.auto_increment_on_place = false;
        state.resource_picker.resource_pointer_mode = worm_ui_nuklear_compose_resource_pointer_mode_t::off;
    } else {
        set_armed_resource(state, next_resource_id, armed_resource_origin(state));
        if (state.pointer_capture.draw_source.is_sound()) state.pointer_capture.draw_source.id = {next_resource_id};
    }
}

auto worm_ui_nuklear_armed_dock_sound(const worm_ui_nuklear_compose_state_t& state,
                                      const wormedit::ui::compose_view_t& view) -> std::uint64_t {
    if (state.resource_picker.armed_resource_id == 0 || !state.sounds->catalog.armed_from_sounds_dock) return 0;
    if (view.draw_source.is_sound() && view.draw_source.id.value == state.resource_picker.armed_resource_id)
        return view.draw_source_missing ? 0 : state.resource_picker.armed_resource_id;
    for (std::size_t index = 0; index < view.sounds->keysounds.size(); ++index) {
        const auto& row = view.sounds->keysounds[index];
        if (row.resource_id.value == state.resource_picker.armed_resource_id) return row.missing ? 0 : row.resource_id.value;
    }
    return 0;
}

void worm_ui_nuklear_tag_last_compose_input_sound(const worm_ui_nuklear_compose_state_t& state,
                                                  const wormedit::ui::compose_view_t& view,
                                                  wormedit::ui::compose_ui_window_t& action) {
    if (state.input_queue.action_overflowed || action.input.compose_inputs.size() == 0) return;
    action.input.compose_inputs[action.input.compose_inputs.size() - 1].resource_id.value =
        worm_ui_nuklear_armed_dock_sound(state, view);
}

auto worm_ui_nuklear_sound_list_contains(float x, float y) -> bool {
    const auto& dock = worm_ui_nuklear_compose_state().sounds->dock;
    return dock.sound_list_valid && wormedit::ui::is_point_in_rect(
        {dock.sound_list_x, dock.sound_list_y, dock.sound_list_width, dock.sound_list_height}, x, y);
}

auto worm_ui_nuklear_select_sounds_at(float x, float y) -> bool {
    if (!worm_ui_nuklear_sound_list_contains(x, y)) return false;
    auto& catalog = worm_ui_nuklear_compose_state().sounds->catalog;
    worm_ui_keysound_select_all(catalog.keysound_selection, catalog.keysound_shown);
    return true;
}

void worm_ui_nuklear_compose_state_t::reveal_draw_sound(wormedit::song_id_t project,
    wormedit::chart_id_t chart, wormedit::resource_id_t resource) {
    dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    sounds->dock.sounds_dock_bmson_tab = false;
    sounds->filters.keysound_slots_mode = false;
    sounds->filters.keysound_filters = {};
    auto& catalog = sounds->catalog;
    catalog.keysound_search.fill(0);
    catalog.keysound_selection.primary = resource.value;
    catalog.keysound_selection.selected = {resource.value};
    catalog.keysound_reveal_primary = true;
    catalog.chip_reveal = compose_sound_chip_reveal_t{project, chart, resource};
}

void worm_ui_nuklear_compose_state_t::clear_sound_reveal() {
    sounds->catalog.chip_reveal.reset();
    sounds->catalog.keysound_reveal_primary = false;
}

void worm_ui_nuklear_compose_state_t::clear_sound_list_bounds() {
    sounds->dock.sound_list_valid = false;
}

void worm_ui_nuklear_compose_state_t::clear_sound_slot_cursor() {
    sounds->catalog.keysound_selected_slot_explicit = false;
}

void compose_sounds_state_t::reveal_slot(wormedit::bms_slot_t slot) {
    dock.sounds_dock_bmson_tab = false;
    filters.keysound_slots_mode = true;
    catalog.keysound_slots_search.fill(0);
    catalog.keysound_selected_slot = static_cast<std::uint16_t>(slot.value());
    catalog.keysound_selected_slot_explicit = true;
    catalog.keysound_selected_slot_resource = 0;
    catalog.keysound_selected_slot_resource_known = false;
    catalog.keysound_reveal_primary = true;
    slots.keysound_slot_feedback.clear();
    worm_ui_keysound_clear(catalog.keysound_selection);
}

auto worm_ui_nuklear_stem_lane_width(const worm_ui_nuklear_compose_state_t& state,
    std::uint64_t project, std::uint64_t chart, std::uint64_t lane) -> double {
    const auto found = state.stem_lanes.stem_lane_widths.find({project, chart, lane});
    return found == state.stem_lanes.stem_lane_widths.end() ? 36.0 : found->second;
}
void worm_ui_nuklear_set_stem_lane_width(worm_ui_nuklear_compose_state_t& state,
    std::uint64_t project, std::uint64_t chart, std::uint64_t lane, double width) {
    if (!project || !chart || !lane) return;
    state.stem_lanes.stem_lane_widths[{project, chart, lane}] =
        std::isnan(width) ? 36.0 : std::clamp(width, 36.0, 480.0);
}
void worm_ui_nuklear_cancel_stem_lane_resize(worm_ui_nuklear_compose_state_t& state,
                                           bool restore) {
    if (state.stem_lanes.stem_lane_resize && restore) {
        const auto& resize = *state.stem_lanes.stem_lane_resize;
        const auto [project, chart, lane] = resize.key;
        worm_ui_nuklear_set_stem_lane_width(state, project, chart, lane, resize.anchor_width);
    }
    state.stem_lanes.stem_lane_resize.reset();
    state.stem_lanes.stem_lane_resize_cursor_requested = false;
    state.stem_lanes.stem_lane_resize_hover_lane = 0;
}
void worm_ui_nuklear_cancel_stale_stem_lane_resize(worm_ui_nuklear_compose_state_t& state,
    const wormedit::ui::compose_view_t& view, bool window_focused) {
    if (!window_focused || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) ||
        (state.stem_lanes.stem_lane_resize &&
         (state.stem_lanes.stem_lane_resize->key.project != view.project_id.value ||
          state.stem_lanes.stem_lane_resize->key.chart != view.chart_id.value)))
        worm_ui_nuklear_cancel_stem_lane_resize(state);
}
void worm_ui_nuklear_reset_compose_state() {
    compose_file_dialog_state().reset();
    worm_ui_nuklear_compose_state() = {};
}

auto worm_ui_nuklear_begin_inline_offset(worm_ui_nuklear_compose_state_t& state,
                                         const wormedit::ui::compose_view_t& view) -> bool {
    if (!view.audio_offset_editable || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) || !view.chart_id.value ||
        !view.waveform_audio_offset_denominator ||
        state.inline_timing.inline_timing_open || state.dialogs.go_to_measure_open) return false;
    state.inline_offset.inline_offset_open = true;
    state.inline_offset.inline_offset_focus_pending = true;
    state.inline_offset.inline_offset_cancel_pending = false;
    state.inline_offset.inline_offset_input_consumed = true;
    state.inline_offset.inline_offset_chart_id = view.chart_id.value;
    state.inline_offset.inline_offset_revision = view.document_revision;
    state.inline_offset.inline_offset_error.fill(0);
    std::snprintf(state.inline_offset.inline_offset_text.data(), state.inline_offset.inline_offset_text.size(), "%lld/%llu",
        static_cast<long long>(view.waveform_audio_offset_numerator),
        static_cast<unsigned long long>(view.waveform_audio_offset_denominator));
    return true;
}

void worm_ui_nuklear_cancel_inline_offset(worm_ui_nuklear_compose_state_t& state) {
    state.inline_offset.inline_offset_input_consumed = true;
    state.inline_offset.inline_offset_open = false;
    state.inline_offset.inline_offset_focus_pending = false;
    state.inline_offset.inline_offset_cancel_pending = false;
}

void worm_ui_nuklear_update_inline_offset(worm_ui_nuklear_compose_state_t& state,
    const wormedit::ui::compose_view_t& view, wormedit::ui::compose_ui_window_t& action, bool committed, bool deactivated) {
    if (!state.inline_offset.inline_offset_open) return;
    state.inline_offset.inline_offset_input_consumed = true;
    if (state.inline_offset.inline_offset_cancel_pending || !view.audio_offset_editable ||
        state.inline_offset.inline_offset_chart_id != view.chart_id.value || state.inline_offset.inline_offset_revision != view.document_revision) {
        worm_ui_nuklear_cancel_inline_offset(state);
        return;
    }
    if (committed) {
        const auto value = parse_timing_scalar(state.inline_offset.inline_offset_text.data());
        if (!value) {
            std::snprintf(state.inline_offset.inline_offset_error.data(), state.inline_offset.inline_offset_error.size(),
                          "Enter valid offset seconds (signed decimal or fraction)");
            state.inline_offset.inline_offset_focus_pending = true;
            return;
        }
        if (action.compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
        action.compose.kind = WORM_UI_COMPOSE_ACTION_APPLY_AUDIO_OFFSET;
        action.stamp.chart_id.value = state.inline_offset.inline_offset_chart_id;
        action.stamp.document_revision = state.inline_offset.inline_offset_revision;
        action.compose.chart.audio_offset_numerator = value->numerator;
        action.compose.chart.audio_offset_denominator = value->denominator;
        worm_ui_nuklear_cancel_inline_offset(state);
    } else if (deactivated) worm_ui_nuklear_cancel_inline_offset(state);
}

void worm_ui_nuklear_inline_timing_initial_text(const wormedit::ui::timing_view_t& view, char* destination,
                                                std::size_t capacity) {
    if (!destination || capacity == 0) return;
    destination[0] = '\0';
    if (!view.stage_active || view.stage_lane == wormedit::timing_lane_kind_t::kiai) return;
    if (view.stage_lane == wormedit::timing_lane_kind_t::bpm && view.stage_primary_decimal_exact) {
        std::snprintf(destination, capacity, "%s", view.stage_primary_decimal_text.c_str());
        return;
    }
    const auto* numerator = timing_stage_primary_text(view);
    const auto* denominator = view.stage_lane == wormedit::timing_lane_kind_t::warp
                                  ? view.stage_secondary_denominator_text.c_str()
                                  : view.stage_primary_denominator_text.c_str();
    if (view.stage_lane == wormedit::timing_lane_kind_t::anchor ||
        view.stage_lane == wormedit::timing_lane_kind_t::warp || std::strcmp(denominator, "1") == 0)
        std::snprintf(destination, capacity, "%s", numerator);
    else
        std::snprintf(destination, capacity, "%s/%s", numerator, denominator);
}

auto worm_ui_nuklear_inline_timing_review_new_stage(
    worm_ui_nuklear_compose_state_t& state, const wormedit::ui::timing_view_t& view,
    const wormedit::ui::compose_ui_window_t& action, float anchor_x, float anchor_y) -> bool {
    if (!view.stage_active) {
        state.inline_timing.inline_timing_stage_seen = false;
        return false;
    }
    const bool same_stage = state.inline_timing.inline_timing_stage_seen &&
        state.inline_timing.inline_timing_seen_chart_id == view.chart_id.value &&
        state.inline_timing.inline_timing_seen_revision == view.document_revision &&
        state.inline_timing.inline_timing_seen_object_id == view.stage_existing_object_id.value &&
        state.inline_timing.inline_timing_seen_lane == view.stage_lane &&
        state.inline_timing.inline_timing_seen_stage_y == view.stage_marker_y_pixels;
    if (same_stage) return false;
    if (state.inline_timing.inline_timing_open || state.inline_timing.inline_timing_popup_close_pending ||
        action.timing.stage_action != wormedit::ui::timing_stage_action_t::none)
        return false;
    state.inline_timing.inline_timing_stage_seen = true;
    state.inline_timing.inline_timing_seen_chart_id = view.chart_id.value;
    state.inline_timing.inline_timing_seen_revision = view.document_revision;
    state.inline_timing.inline_timing_seen_object_id = view.stage_existing_object_id.value;
    state.inline_timing.inline_timing_seen_lane = view.stage_lane;
    state.inline_timing.inline_timing_seen_stage_y = view.stage_marker_y_pixels;
    const bool editable_new_value = !view.stage_existing_object_id &&
        (view.stage_lane == wormedit::timing_lane_kind_t::bpm || view.stage_lane == wormedit::timing_lane_kind_t::scroll);
    if (!editable_new_value || state.timing_drag.timing_stage_drag_active)
        return false;

    state.inline_timing.inline_timing_open = true;
    state.inline_timing.inline_timing_focus_pending = true;
    state.inline_timing.inline_timing_chart_id = view.chart_id.value;
    state.inline_timing.inline_timing_revision = view.document_revision;
    state.inline_timing.inline_timing_object_id = view.stage_existing_object_id.value;
    state.inline_timing.inline_timing_lane = view.stage_lane;
    state.inline_timing.inline_timing_anchor_screen_x = anchor_x;
    state.inline_timing.inline_timing_anchor_screen_y = anchor_y;
    state.inline_timing.inline_timing_text.fill('\0');
    state.inline_timing.inline_timing_error.fill('\0');
    return true;
}

auto worm_ui_nuklear_inline_timing_confirm(const wormedit::ui::timing_view_t& view, const char* text,
                                           wormedit::ui::timing_edit_request_t& timing) -> bool {
    if (!view.stage_active || !text) return false;
    const auto input = wormedit::text_util::trim(text, wormedit::text_util::ascii_whitespace);
    if (input.size() >= 64) return false;
    const auto anchor_frame = view.stage_lane == wormedit::timing_lane_kind_t::anchor
                                  ? parse_timing_unsigned(input)
                                  : std::nullopt;
    const auto value = view.stage_lane == wormedit::timing_lane_kind_t::anchor
                           ? std::optional<inline_timing_rational_t>{}
                           : parse_timing_scalar(input);
    if (view.stage_lane == wormedit::timing_lane_kind_t::anchor ? !anchor_frame
        : !value || !inline_timing_number_allowed(view.stage_lane, *value)) return false;
    const auto bpm_decimal = view.stage_lane == wormedit::timing_lane_kind_t::bpm &&
                             input.find('/') == std::string_view::npos;
    auto result = timing;
    result.stage_action = wormedit::ui::timing_stage_action_t::confirm;
    result.chart_id.value = view.chart_id.value;
    result.document_revision = view.document_revision;
    result.object_id.value = view.stage_existing_object_id.value;
    result.lane = view.stage_lane;
    result.value = view.stage_value;
    result.secondary_value = view.stage_secondary_value;
    result.transition_is_seconds = view.stage_transition_is_seconds;
    result.toggle_primary = view.stage_toggle_primary;
    result.pause_unit = view.stage_pause_unit;
    result.primary_numerator_text = view.stage_primary_numerator_text.c_str();
    result.primary_denominator_text = view.stage_primary_denominator_text.c_str();
    result.secondary_numerator_text = view.stage_secondary_numerator_text.c_str();
    result.secondary_denominator_text = view.stage_secondary_denominator_text.c_str();
    result.bpm_decimal_text = view.stage_primary_decimal_text.c_str();
    result.bpm_decimal_edited = false;
    result.bpm_step = 0;
    if (anchor_frame) {
        result.primary_numerator_text = std::to_string(static_cast<unsigned long long>(*anchor_frame));
        result.primary_denominator_text = "1";
        result.value = static_cast<double>(*anchor_frame);
    } else {
        set_inline_timing_number(result, view.stage_lane, *value);
    }
    if (bpm_decimal) {
        result.bpm_decimal_text = input;
        result.bpm_decimal_edited = true;
    }
    timing = result;
    return true;
}

void worm_ui_nuklear_inline_timing_cancel(worm_ui_nuklear_compose_state_t& state,
                                         wormedit::ui::compose_ui_window_t& action) {
    state.inline_timing.inline_timing_input_consumed = true;
    state.inline_timing.inline_timing_open = false;
    state.inline_timing.inline_timing_focus_pending = false;
    state.inline_timing.inline_timing_popup_close_pending = true;
    action.timing.stage_action = wormedit::ui::timing_stage_action_t::cancel;
}

void worm_ui_nuklear_inline_timing_update(worm_ui_nuklear_compose_state_t& state,
                                         const wormedit::ui::timing_view_t& view,
                                         wormedit::ui::compose_ui_window_t& action,
                                         bool committed, bool deactivated) {
    state.inline_timing.inline_timing_input_consumed = true;
    if (committed) {
        if (worm_ui_nuklear_inline_timing_confirm(view, state.inline_timing.inline_timing_text.data(), action.timing)) {
            state.inline_timing.inline_timing_open = false;
            state.inline_timing.inline_timing_focus_pending = false;
        } else {
            std::snprintf(state.inline_timing.inline_timing_error.data(), state.inline_timing.inline_timing_error.size(),
                          "Enter a valid timing value");
            state.inline_timing.inline_timing_focus_pending = true;
        }
    } else if (deactivated) {
        worm_ui_nuklear_inline_timing_cancel(state, action);
    }
}

auto worm_ui_nuklear_overview_fraction(double x, double left, double width)
    -> std::optional<double> {
    if (!std::isfinite(x) || !std::isfinite(left) || !std::isfinite(width) || width <= 0.0)
        return std::nullopt;
    return std::clamp((x - left) / width, 0.0, 1.0);
}

auto worm_ui_nuklear_overview_frame_delta(double x, double anchor, double width,
                                         std::uint64_t total_frames) -> std::int64_t {
    if (!std::isfinite(x) || !std::isfinite(anchor) || !std::isfinite(width) || width <= 0.0)
        return 0;
    const auto frames = (static_cast<long double>(x) - anchor) / width * total_frames;
    const auto minimum = static_cast<long double>(std::numeric_limits<std::int64_t>::min());
    const auto maximum = static_cast<long double>(std::numeric_limits<std::int64_t>::max());
    if (frames <= minimum) return std::numeric_limits<std::int64_t>::min();
    if (frames >= maximum) return std::numeric_limits<std::int64_t>::max();
    return static_cast<std::int64_t>(std::round(frames));
}

auto worm_ui_nuklear_overview_capture_matches(
    const worm_ui_nuklear_overview_capture_t& capture, const wormedit::ui::compose_view_t& view,
    double left, double width, bool available, bool window_focused) -> bool {
    return available && window_focused && view.scene_available &&
        view.project_id.value == capture.project_id && view.chart_id.value == capture.chart_id &&
        view.document_revision == capture.revision &&
        view.selected_audio_asset_id.value == capture.asset_id &&
        view.waveform_overview_total_frames == capture.total_frames &&
        view.waveform_overview_sample_rate == capture.sample_rate &&
        left == capture.left && width == capture.width && width > 0.0 &&
        capture.total_frames != 0 && capture.sample_rate != 0;
}

auto worm_ui_nuklear_overview_source_fraction(const wormedit::ui::compose_view_t& view)
    -> std::optional<double> {
    if (!view.source_playhead_available || view.source_playhead_asset_id.value == 0 ||
        view.source_playhead_asset_id.value != view.selected_audio_asset_id.value ||
        view.source_playhead_chart_id.value != view.chart_id.value ||
        view.source_playhead_document_revision != view.document_revision ||
        view.source_playhead_sample_rate == 0 || view.waveform_overview_sample_rate == 0 ||
        view.waveform_overview_total_frames == 0)
        return std::nullopt;
    const auto fraction = static_cast<long double>(view.source_playhead_frame) *
        view.waveform_overview_sample_rate /
        (static_cast<long double>(view.source_playhead_sample_rate) *
            view.waveform_overview_total_frames);
    if (fraction < 0.0L || fraction >= 1.0L) return std::nullopt;
    const auto collapsed = view.waveform_cut_frames
        ? view.waveform_cut_frames->collapsed_fraction(static_cast<std::uint64_t>(std::round(fraction * view.waveform_overview_total_frames)), view.waveform_overview_total_frames)
        : std::optional{static_cast<double>(fraction)};
    return collapsed ? std::optional{std::min(*collapsed, std::nextafter(1.0, 0.0))} : std::nullopt;
}

auto worm_ui_nuklear_compose_measure_number(const wormedit::ui::compose_view_t& view, const char* text)
    -> std::optional<std::uint64_t> {
    if (!text || !text[0]) return std::nullopt;
    std::size_t length = 0;
    while (length < 32 && text[length] != '\0') ++length;
    if (length >= 32) return std::nullopt;
    std::uint64_t number{};
    const auto parsed = std::from_chars(text, text + length, number);
    if (parsed.ec != std::errc{} || parsed.ptr != text + length) return std::nullopt;
    if (view.bms_measure_labels)
        return number <= 999 ? std::optional{number} : std::nullopt;
    return number != 0 && number <= view.compose_measure_count ? std::optional{number}
                                                               : std::nullopt;
}

// Crossing four pixels begins view scrubbing; release emits one transport click.
auto worm_ui_nuklear_overview_gesture(worm_ui_nuklear_overview_gesture_t& gesture,
                                     double x, bool pressed, bool down, bool valid)
    -> worm_ui_nuklear_overview_event_t {
    using event = worm_ui_nuklear_overview_event_t;
    if (!valid || !std::isfinite(x)) { gesture = {}; return event::none; }
    if (pressed) gesture = {.active = true, .anchor = x};
    if (!gesture.active) return event::none;
    if (!down) { gesture.active = false; return event::click; }
    if (std::abs(x - gesture.anchor) >= 4.0) gesture.dragged = true;
    return gesture.dragged ? event::scroll : event::none;
}

auto worm_ui_nuklear_overview_window_for_capture(
    const worm_ui_nuklear_overview_capture_t& capture, bool active,
    double projected_begin, double projected_end) -> worm_ui_nuklear_overview_window_t {
    if (active && std::isfinite(capture.window_begin) && std::isfinite(capture.window_end) &&
        capture.window_begin >= 0.0 && capture.window_begin < capture.window_end &&
        capture.window_end <= 1.0)
        return {capture.window_begin, capture.window_end};
    if (!std::isfinite(projected_begin) || !std::isfinite(projected_end) ||
        projected_begin < 0.0 || projected_begin >= projected_end || projected_end > 1.0)
        return {};
    return {projected_begin, projected_end};
}

// Updates that share an anchor compose by multiplication, so adjacent ones merge without losing
// scale. A merge that would overflow is skipped.
static void compact_pinch_updates(worm_ui_nuklear_pinch_gesture_t& gesture) {
    std::size_t kept = 0;
    for (std::size_t i = 0; i < gesture.count; ++i) {
        const auto update = gesture.pending[i];
        if (kept > 0) {
            auto& previous = gesture.pending[kept - 1];
            const auto merged = previous.factor * update.factor;
            if (previous.mouse_x == update.mouse_x && previous.mouse_y == update.mouse_y &&
                std::isfinite(merged) && merged > 0.0) {
                previous.factor = merged;
                continue;
            }
        }
        gesture.pending[kept++] = update;
    }
    gesture.count = kept;
}

// The consumer fell behind (a stalled frame loop) and the queue is full. Returns false when the
// gesture must be cancelled; true when the update was admitted or deliberately dropped.
static bool admit_pinch_update_when_full(worm_ui_nuklear_pinch_gesture_t& gesture, double factor) {
    compact_pinch_updates(gesture);
    if (gesture.count < gesture.pending.size()) {
        gesture.pending[gesture.count++] = {factor, gesture.mouse_x, gesture.mouse_y};
        return true;
    }
    // Every slot has its own anchor. Fold into the last one only when the anchor matches; otherwise
    // keep what was admitted and drop this update rather than the whole queue.
    auto& last = gesture.pending[gesture.count - 1];
    if (last.mouse_x != gesture.mouse_x || last.mouse_y != gesture.mouse_y) return true;
    const auto merged = last.factor * factor;
    if (!std::isfinite(merged) || merged <= 0.0) return false;
    last.factor = merged;
    return true;
}

void worm_ui_nuklear_pinch_input(worm_ui_nuklear_pinch_gesture_t& gesture,
    worm_ui_nuklear_pinch_phase_t phase, double factor, double mouse_x,
    double mouse_y, std::uint64_t project_id, std::uint64_t chart_id) {
    using phase_t = worm_ui_nuklear_pinch_phase_t;
    if (phase == phase_t::cancel) { gesture = {}; return; }
    if (phase == phase_t::end) { gesture.active = false; return; }
    if (phase == phase_t::begin) {
        if (!std::isfinite(mouse_x) || !std::isfinite(mouse_y) ||
            project_id == 0 || chart_id == 0) { gesture = {}; return; }
        if (gesture.project_id != project_id || gesture.chart_id != chart_id)
            gesture = {};
        gesture.active = true;
        gesture.mouse_x = mouse_x;
        gesture.mouse_y = mouse_y;
        gesture.project_id = project_id;
        gesture.chart_id = chart_id;
        return;
    }
    if (!gesture.active) return;
    if (!std::isfinite(factor) || factor <= 0.0 ||
        gesture.project_id != project_id || gesture.chart_id != chart_id) { gesture = {}; return; }
    if (gesture.count < gesture.pending.size()) {
        gesture.pending[gesture.count++] = {factor, gesture.mouse_x, gesture.mouse_y};
        return;
    }
    if (!admit_pinch_update_when_full(gesture, factor)) gesture = {};
}

void worm_ui_nuklear_pick_draw_source(worm_ui_nuklear_compose_state_t& state,
    wormedit::ui::compose_ui_window_t& action, wormedit::ui::draw_source_t source) {
    if (!source.id.value) {
        source = {};
        reset_armed_resource(state, compose_resource_reset_reason_t::source_cleared);
    }
    state.pointer_capture.draw_source = source;
    if (action.input.compose_inputs.size() >= wormedit::ui::compose_input_admission_limit) return;
    using wormedit::resource_role_t;
    const auto role = source.is_sound() ? std::optional{resource_role_t::sample}
                    : source.is_bga() ? std::optional{resource_role_t::bga} : std::nullopt;
    action.input.compose_inputs.emplace_back() = {
        .kind = WORM_UI_COMPOSE_INPUT_DRAW_SOURCE,
        .resource_role = role,
        .resource_id = source.id};
}

bool worm_ui_nuklear_compose_context_click(const nk_context* context, const wormedit::ui::compose_view_t& view) {
    if (!view.note_paint_mode_active)
        return nk_input_is_mouse_pressed(&context->input, NK_BUTTON_RIGHT);
    const auto& mouse = context->input.mouse;
    const auto& button = mouse.buttons[NK_BUTTON_RIGHT];
    const auto& state = worm_ui_nuklear_compose_state();
    const auto tracked = state.pointer_capture.draw_right_press_pending || state.pointer_capture.draw_right_release_pending || state.pointer_capture.draw_right_candidate;
    const auto x = tracked ? state.pointer_capture.draw_right_screen_x : button.clicked_pos.x;
    const auto y = tracked ? state.pointer_capture.draw_right_screen_y : button.clicked_pos.y;
    const auto current_x = tracked ? state.pointer_capture.draw_right_current_screen_x : mouse.pos.x;
    const auto current_y = tracked ? state.pointer_capture.draw_right_current_screen_y : mouse.pos.y;
    return nk_input_is_mouse_released(&context->input, NK_BUTTON_RIGHT) &&
        !state.pointer_capture.draw_right_dragged && std::hypot(current_x - x, current_y - y) < 3.0;
}

auto compose_drag_capture_t::begin(const wormedit::ui::compose_view_t& view, double x, double y, bool locked,
           bool capture_audio) -> bool {
    cancel();
    if (!view.scene_available || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) || locked) return false;
    project = view.project_id.value; chart = view.chart_id.value; revision = view.document_revision;
    asset = view.selected_audio_asset_id.value; sample_rate = view.waveform_overview_sample_rate;
    anchor = {.anchor_x = x, .anchor_y = y};
    audio_source = capture_audio; active = true;
    return true;
}
auto compose_drag_capture_t::matches(const wormedit::ui::compose_view_t& view, bool locked) const -> bool {
    return active && view.scene_available && !wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) && !locked &&
           project == view.project_id.value && chart == view.chart_id.value && revision == view.document_revision &&
           (!audio_source || (asset == view.selected_audio_asset_id.value &&
                               sample_rate == view.waveform_overview_sample_rate));
}
