#pragma once

#include <wormedit/core/command.h>
#include <wormedit/core/metadata_limits.h>
#include <wormedit/core/metadata_rating.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace wormedit {



struct set_song_metadata_action_t {
    std::string title;
    std::string artist;
    std::vector<std::string> ordered_search_tags;
};

struct set_chart_metadata_action_t {
    chart_id_t chart;
    std::string name;
    std::string author;
    std::optional<signed_rational_t> rating;
};

struct set_chart_metadata_overrides_action_t {
    chart_id_t chart;
    metadata_overrides_t overrides;
};

struct batch_chart_metadata_action_t {
    std::vector<chart_id_t> charts;
    std::optional<std::string> name; // Rename: only valid for exactly one chart.
    std::optional<std::string> author;
    bool edit_rating{};
    std::optional<signed_rational_t> rating; // nullopt explicitly clears when edit_rating is true.
};

// Sets or clears the song preview, or one chart's preview override when `chart`
// is set; clearing an override returns the chart to the song preview. One Undo
// step each (open question 26).
struct song_preview_edit_t {
    std::optional<chart_id_t> chart;
    std::optional<song_preview_t> preview;
};

[[nodiscard]] auto apply_song_preview_edit(document_history_t& history, const song_preview_edit_t& edit)
    -> document_command_result_t;

// One undoable transaction for 1..256 selected charts; every ID must exist and occur exactly once.
[[nodiscard]] auto apply_batch_chart_metadata_edit(document_history_t& history,
    const batch_chart_metadata_action_t& action,
    metadata_edit_limits_t limits = {}) -> document_command_result_t;

// Writes the settings into the difficulty's osu! format fields, for a command that owns the
// transaction. Unchanged values keep the fields as they are.
[[nodiscard]] auto set_osu_difficulty(song_document_t& song, const osu_difficulty_edit_t& edit)
    -> diagnostic_list_t;

struct set_output_group_path_action_t {
    std::size_t group_index{};
    std::string relative_output_path;
};

// Resolves a dropped existing file or directory inside a saved project to the
// relative path accepted by the output-group editor. Symlinks are resolved
// before containment is checked.
[[nodiscard]] auto output_path_from_drop(const std::filesystem::path& project_directory,
                                         const std::filesystem::path& dropped_path,
                                         metadata_edit_limits_t limits = {})
    -> std::optional<std::filesystem::path>;

// Builds a rating-only edit. `unset` is the explicit clear operation; when
// false, both numeric components must parse without truncation or overflow.
struct chart_rating_edit_t {
    [[nodiscard]] static auto from(chart_id_t chart, bool unset, std::string_view numerator,
                                   std::string_view denominator)
        -> std::optional<chart_rating_edit_t>;

    chart_id_t chart;
    std::optional<signed_rational_t> rating;
};

inline constexpr std::size_t metadata_rating_component_max_bytes = 21;

// A null chart selects song-scoped metadata; otherwise the field belongs to
// that difficulty. Indexes address exact occurrences, preserving duplicates.
struct format_metadata_target_t {
    std::optional<chart_id_t> chart;
    format_family_t family{format_family_t::native_project};
};

enum class format_metadata_field_mode_t { insert, replace };

struct edit_format_metadata_field_action_t {
    format_metadata_target_t target;
    std::size_t index{};
    std::string name;
    std::string value;
    format_metadata_field_mode_t mode{format_metadata_field_mode_t::insert};
};

struct erase_format_metadata_field_action_t {
    format_metadata_target_t target;
    std::size_t index{};
};

using metadata_edit_action_t =
    std::variant<set_song_metadata_action_t, set_chart_metadata_action_t, set_chart_metadata_overrides_action_t,
                 set_output_group_path_action_t, edit_format_metadata_field_action_t,
                 erase_format_metadata_field_action_t>;

// Applies one mutation through document history. New fields may be inserted in
// the authored suffix, not ahead of retained source identities. A semantic
// no-op returns applied=false without a diagnostic or revision change.
[[nodiscard]] auto apply_metadata_edit(document_history_t& history,
                                       const metadata_edit_action_t& action,
                                       metadata_edit_limits_t limits = {})
    -> document_command_result_t;

} // namespace wormedit
