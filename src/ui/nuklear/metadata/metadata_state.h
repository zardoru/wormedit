#pragma once
#include "ui/field/rect.h"
#include "ui/nuklear/chrome/file_dialog_slot.h"
#include "ui/nuklear/chrome/dialog.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"

#include "ui/frontend/common.h"
#include "ui/frontend/metadata_drop_target.h"
#include "ui/frontend/metadata_edit.h"
#include "ui/frontend/timing_links.h"

#include <wormedit/core/metadata_limits.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::ui {
struct metadata_inheritance_field_view_t;
struct metadata_view_t;
} // namespace wormedit::ui

struct metadata_inheritance_row_draft_t {
    bool inherit{true};
    bool can_override{true};
    std::array<char, wormedit::default_metadata_edit_limits.maximum_chart_text_bytes + 1> text{};
    void reset_from(const wormedit::ui::metadata_inheritance_field_view_t&);
    [[nodiscard]] auto is_changed(const wormedit::ui::metadata_inheritance_field_view_t&) const -> bool;
};
class metadata_inheritance_draft_t {
  public:
    void synchronize(const wormedit::ui::metadata_view_t&);
    void reset(const wormedit::ui::metadata_view_t&);
    [[nodiscard]] auto row_for(wormedit::inherited_metadata_field_t field) -> metadata_inheritance_row_draft_t& {
        return rows_.at(static_cast<std::size_t>(field));
    }
    [[nodiscard]] auto is_changed(const wormedit::ui::metadata_view_t&) const -> bool;
    [[nodiscard]] auto overrides() const -> wormedit::metadata_overrides_t;
  private:
    std::vector<wormedit::ui::metadata_inheritance_field_view_t> source_;
    std::uint64_t revision_{std::numeric_limits<std::uint64_t>::max()};
    wormedit::chart_id_t chart_;
    std::array<metadata_inheritance_row_draft_t, wormedit::inherited_metadata_field_count> rows_;
};

class metadata_timing_link_draft_t {
  public:
    void synchronize(const wormedit::ui::metadata_view_t&);
    void update_release(nk_context*);
    [[nodiscard]] auto source_for(wormedit::timing_category_t category) -> wormedit::chart_id_t& {
        return selected_.sources.at(static_cast<std::size_t>(category));
    }
    [[nodiscard]] auto owns_input() const -> bool { return confirmation_.owns_input(); }
    void request(const wormedit::ui::metadata_view_t&, const wormedit::ui::timing_link_category_view_t&,
        wormedit::timing_link_operation_t, wormedit::ui::timing_link_action_t&);
    void render_confirmation(nk_context*, const wormedit::ui::metadata_view_t&, wormedit::ui::timing_link_action_t&);
  private:
    std::optional<wormedit::ui::timing_link_context_t> context_;
    wormedit::timing_link_selection_t selected_;
    wormedit::ui::timing_link_action_t pending_;
    wormedit::ui::chrome::retained_popup_t confirmation_;
    wormedit::ui::chrome::Dialog dialog_;
};

struct worm_ui_nuklear_metadata_state_t {
    static constexpr std::size_t visible_tag_count = 64;
    metadata_inheritance_draft_t inheritance;
    metadata_timing_link_draft_t timing_links;

    std::uint64_t buffer_revision{std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t buffer_chart_id{};
    bool buffer_has_chart{};
    bool song_buffers_valid{};
    bool chart_buffers_valid{};
    bool tag_buffers_valid{};
    std::array<char, wormedit::default_metadata_edit_limits.maximum_title_bytes + 1> title{};
    std::array<char, wormedit::default_metadata_edit_limits.maximum_title_bytes + 1> artist{};
    std::array<char, wormedit::default_metadata_edit_limits.maximum_chart_text_bytes + 1> chart_name{};
    std::array<char, wormedit::default_metadata_edit_limits.maximum_chart_text_bytes + 1> chart_author{};
    // Single-field exact rationals, parsed by worm_ui_nuklear_parse_metadata_rational().
    std::array<char, 64> chart_rating_text{};
    std::array<char, 64> audio_offset_text{};
    // Divisions per standard measure for the Redivide action, parsed as an exact integer.
    std::array<char, 32> chart_resolution_text{};
    // Scratch text for action payloads, which still carry numerator/denominator strings.
    std::array<char, 32> action_numerator_text{};
    std::array<char, 32> action_denominator_text{};
    struct rational_action_text_t {
        const char* numerator{};
        const char* denominator{};
        friend auto operator==(const rational_action_text_t&, const rational_action_text_t&)
            -> bool = default;
    };
    // Borrows the action arrays until the next serialization or metadata-state reset.
    [[nodiscard]] auto rational_action_text(std::int64_t numerator, std::uint64_t denominator)
        -> rational_action_text_t;
    // Channel-map table text, four per lane (visible, invisible, long_note, mine). Reloaded from
    // the view when the document revision or layout segment changes.
    static constexpr std::size_t channel_map_text_bytes = 64;
    std::vector<std::array<std::array<char, channel_map_text_bytes + 1>, 4>> channel_map_texts;
    std::vector<std::uint64_t> channel_map_lane_ids;
    std::uint64_t channel_map_buffer_revision{std::numeric_limits<std::uint64_t>::max()};
    std::uint64_t channel_map_buffer_segment{};
    bool channel_map_buffers_valid{};
    // Key-count selector: the chosen family index, kept per chart and reset when it changes.
    std::vector<const char*> lane_profile_labels;
    std::uint64_t lane_profile_chart{};
    std::size_t lane_profile_selected{};
    bool lane_profile_valid{};
    // Metadata multi-select of difficulties; reset with the rest of the state.
    std::vector<std::uint64_t> batch_selected_charts;
    std::vector<std::array<char, wormedit::default_metadata_edit_limits.maximum_search_tag_bytes + 1>> search_tags;
    std::array<char, wormedit::default_metadata_edit_limits.maximum_search_tag_bytes + 1> new_search_tag{};
    std::size_t selected_format_field{std::numeric_limits<std::size_t>::max()};
    bool format_target_valid{};
    bool format_target_chart_scoped{};
    std::uint8_t format_target_family{};
    std::size_t format_target_index{};
    std::size_t format_target_field_count{};
    bool format_insert_mode{};
    bool format_add_chart_scoped{};
    std::uint8_t format_add_family{};
    bool format_buffers_valid{};
    std::vector<char> format_name;
    std::vector<char> format_value;
    static constexpr std::size_t bms_field_count = 14;
    static constexpr std::size_t bms_field_value_bytes = 1024;
    std::array<std::array<char, bms_field_value_bytes + 1>, bms_field_count> bms_fields{};
    std::array<std::size_t, bms_field_count> bms_field_indices{};
    std::array<std::size_t, bms_field_count> bms_field_occurrences{};
    std::array<bool, bms_field_count> bms_field_valid{};
    static constexpr std::size_t bmson_field_count = 5;
    static constexpr std::size_t bmson_field_value_bytes = 1024;
    std::array<std::array<char, bmson_field_value_bytes + 1>, bmson_field_count> bmson_fields{};
    std::array<std::size_t, bmson_field_count> bmson_field_indices{};
    std::array<bool, bmson_field_count> bmson_field_chart_scoped{};
    std::array<bool, bmson_field_count> bmson_field_valid{};
    std::string bmson_action_json_value;
    // Schema-driven typed fields (format_field_schema.h) that have no bespoke editor above.
    static constexpr std::size_t typed_field_capacity = 12;
    static constexpr std::size_t typed_field_value_bytes = 1024;
    std::array<std::array<char, typed_field_value_bytes + 1>, typed_field_capacity> typed_fields{};
    std::array<std::size_t, typed_field_capacity> typed_field_indices{};
    std::array<std::size_t, typed_field_capacity> typed_field_occurrences{};
    std::array<bool, typed_field_capacity> typed_field_chart_scoped{};
    std::array<bool, typed_field_capacity> typed_field_valid{};
    std::size_t selected_output_group_index{std::numeric_limits<std::size_t>::max()};
    std::uint64_t output_path_buffer_revision{std::numeric_limits<std::uint64_t>::max()};
    std::size_t output_path_buffer_group_index{std::numeric_limits<std::size_t>::max()};
    std::array<char, wormedit::default_metadata_edit_limits.maximum_output_path_bytes + 1> output_path{};
    std::array<char, wormedit::default_metadata_edit_limits.maximum_output_path_bytes + 1> output_path_source{};
    bool output_path_buffer_valid{};
    std::array<char, WORM_UI_COMPOSE_IMPORT_PATH_BYTES + 1> external_music_path{};
    std::array<char, 192> external_music_error{};
    struct drop_rectangle_t {
        float x{};
        float y{};
        float width{};
        float height{};
        auto is_point_inside(float point_x, float point_y) const -> bool {
            return width > 0 && height > 0 && wormedit::ui::is_point_in_rect(
                {x, y, width, height}, point_x, point_y);
        }
    } project_drop_rectangle, export_drop_rectangle, output_path_drop_rectangle;
    std::size_t export_drop_group_index{};
    std::size_t output_path_drop_group_index{};
    struct tag_drag_t {
        std::optional<std::size_t> source;
        std::optional<std::size_t> insertion;
        float start_x{};
        float start_y{};
        bool moved{};
    } tag_drag;
};

[[nodiscard]] auto worm_ui_nuklear_metadata_state() noexcept -> worm_ui_nuklear_metadata_state_t&;

void worm_ui_nuklear_reset_metadata_state();
void worm_ui_nuklear_clear_metadata_drop_targets();
void worm_ui_nuklear_set_metadata_drop_target(
    wormedit::ui::metadata_drop_target_t target, worm_ui_nuklear_metadata_state_t::drop_rectangle_t rect);
[[nodiscard]] auto worm_ui_nuklear_metadata_drop_target(float x, float y)
    -> wormedit::ui::metadata_drop_target_t;

struct worm_ui_nuklear_metadata_rational_t {
    std::int64_t numerator{};
    std::uint64_t denominator{1};
    friend auto operator==(const worm_ui_nuklear_metadata_rational_t&,
                           const worm_ui_nuklear_metadata_rational_t&) -> bool = default;
};

// Parses "3", "-1/3", "+0.125", "1.50" (-> 150/100) exactly, without reducing.
// With allow_milliseconds, a trailing "s" or "ms" unit is accepted ("-125 ms" -> -125/1000,
// "12.5ms" -> 125/10000, "0.5 s" -> 5/10). Surrounding whitespace is ignored. Returns nullopt
// for empty text, a zero denominator, malformed input, or int64/uint64 overflow.
[[nodiscard]] auto worm_ui_nuklear_parse_metadata_rational(std::string_view text,
                                                           bool allow_milliseconds)
    -> std::optional<worm_ui_nuklear_metadata_rational_t>;

// Formats so that parsing the result yields the same numerator and denominator:
// denominator 1 -> "3"; a power-of-ten denominator -> decimal ("-0.125", "1.50");
// anything else -> "n/d" ("2/4").
[[nodiscard]] auto worm_ui_nuklear_format_metadata_rational(worm_ui_nuklear_metadata_rational_t value)
    -> std::string;

[[nodiscard]] auto worm_ui_nuklear_metadata_file_dialog_begin() -> std::optional<std::uint64_t>;
void worm_ui_nuklear_metadata_file_dialog_complete(std::uint64_t generation, std::string path,
                                                   std::string error, bool canceled);
[[nodiscard]] auto worm_ui_nuklear_metadata_file_dialog_take()
    -> std::optional<wormedit::ui::file_dialog_result_t>;
[[nodiscard]] auto worm_ui_nuklear_metadata_file_dialog_open() -> bool;

// Draft-only insertion: a slot is before that index, or after the final tag.
[[nodiscard]] auto worm_ui_nuklear_begin_metadata_tag_drag(std::size_t index, float x, float y) -> bool;
void worm_ui_nuklear_target_metadata_tag_drag(std::size_t index, bool after);
[[nodiscard]] auto worm_ui_nuklear_finish_metadata_tag_drag() -> bool;
void worm_ui_nuklear_cancel_metadata_tag_drag();
