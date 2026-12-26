#pragma once
#include "existing_files_choice.h"
#include "timing_links.h"
#include "common.h"
#include <wormedit/core/vocabulary.h>
#include <wormedit/core/export_audio.h>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace wormedit {
namespace sys {
struct chart_import_session_t;
}
} // namespace wormedit


namespace wormedit::ui {
struct recovery_candidate_view_t {
    std::string path_label;
    std::string_view status;
    bool problem{}; // the candidate is damaged (invalid or unreadable)
    std::string summary; // comparison, revision and session after the status
    std::string_view disabled_reason;
    std::vector<wormedit::native_project_recovery_action_t> actions;
    std::uint64_t scan_generation{};
    std::size_t row_index{}, candidate_index{};

    // The last component of the path label. A view, so warm frame refills stay allocation-free.
    [[nodiscard]] auto file_name() const -> std::string_view {
        const std::string_view path{path_label};
        const auto separator = path.find_last_of("/\\");
        return separator == std::string_view::npos || separator + 1 == path.size()
            ? path : path.substr(separator + 1);
    }
    [[nodiscard]] auto can(wormedit::native_project_recovery_action_t action) const -> bool {
        return std::ranges::find(actions, action) != actions.end();
    }
    auto operator==(const recovery_candidate_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

typedef enum WormUiChartImportActionKind {
    WORM_UI_CHART_IMPORT_NONE = 0,
    WORM_UI_CHART_IMPORT_BEGIN,    /* Open the dialog. */
    WORM_UI_CHART_IMPORT_LOAD,     /* Read the chart file named by project_path. */
    WORM_UI_CHART_IMPORT_TOGGLE,   /* Toggle one difficulty (chart_id). */
    WORM_UI_CHART_IMPORT_CONFIRM,  /* Import the ticked difficulties (document_revision stamp). */
    WORM_UI_CHART_IMPORT_CANCEL,
} WormUiChartImportActionKind;

namespace wormedit::ui {
struct chart_import_action_t {
    WormUiChartImportActionKind kind{};
    wormedit::chart_id_t chart_id;
    std::uint64_t document_revision{};
    auto operator==(const chart_import_action_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct chart_import_row_view_t {
    wormedit::chart_id_t chart_id;
    std::string_view label;
    bool selected{};
    auto operator==(const chart_import_row_view_t&) const -> bool = default;
};
} // namespace wormedit::ui


namespace wormedit::ui {
struct chart_import_view_t {
    bool visible{};
    std::string_view path, error, summary;
    std::vector<chart_import_row_view_t> rows;
    std::vector<std::string_view> notes;
    bool can_import{};
    std::uint64_t document_revision{};

    void reset() {
        auto retained_rows = std::move(rows);
        auto retained_notes = std::move(notes);
        *this = {};
        rows = std::move(retained_rows);
        notes = std::move(retained_notes);
        rows.clear();
        notes.clear();
    }
    void refill(const wormedit::sys::chart_import_session_t&, std::uint64_t revision);
    [[nodiscard]] static auto from(const wormedit::sys::chart_import_session_t& session,
                                  std::uint64_t revision) -> chart_import_view_t;
    auto operator==(const chart_import_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct workspace_tab_item_view_t {
    std::string_view label;
    bool enabled{};
    wormedit::workspace_tab_t id{};
    auto operator==(const workspace_tab_item_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

typedef enum WormUiStepmaniaFileProfile {
    WORM_UI_STEPMANIA_FILE_SM = 0,
    WORM_UI_STEPMANIA_FILE_SSC,
} WormUiStepmaniaFileProfile;

typedef enum WormUiStepmaniaTimingSyntax {
    WORM_UI_STEPMANIA_TIMING_NATIVE_WARPS = 0,
    WORM_UI_STEPMANIA_TIMING_LEGACY_NEGATIVE_BPM,
    WORM_UI_STEPMANIA_TIMING_LEGACY_NEGATIVE_STOP,
} WormUiStepmaniaTimingSyntax;

typedef enum WormUiStepmaniaImplementation {
    WORM_UI_STEPMANIA_IMPLEMENTATION_SYNTAX_ONLY = 0,
    WORM_UI_STEPMANIA_IMPLEMENTATION_STEP_MANIA_5_1,
    WORM_UI_STEPMANIA_IMPLEMENTATION_ETTERNA_0_75_1,
} WormUiStepmaniaImplementation;


typedef enum WormUiOutputDestinationKind {
    WORM_UI_OUTPUT_DESTINATION_DIRECTORY = 0,
    WORM_UI_OUTPUT_DESTINATION_FILE,
} WormUiOutputDestinationKind;






typedef enum WormUiProjectChartActionKind {
    WORM_UI_PROJECT_CHART_NONE = 0,
    WORM_UI_PROJECT_CHART_NEW,
    WORM_UI_PROJECT_CHART_DUPLICATE,
    WORM_UI_PROJECT_CHART_DELETE,
    WORM_UI_PROJECT_CHART_UP,
    WORM_UI_PROJECT_CHART_DOWN,
    WORM_UI_PROJECT_CHART_OPEN,
    WORM_UI_PROJECT_CHART_BATCH_METADATA,
    WORM_UI_PROJECT_CHART_REORDER,
} WormUiProjectChartActionKind;

namespace wormedit::ui {
struct project_chart_action_t {
    timing_link_selection_t timing_sources;
    WormUiProjectChartActionKind kind{};
    std::uint64_t document_revision{}, session_generation{};
    wormedit::chart_id_t chart_id;
    std::vector<wormedit::chart_id_t> selected_chart_ids;
    bool edit_name{};
    std::string name; // Rename: valid with exactly one selected chart.
    bool edit_author{};
    std::string author;
    bool edit_rating{}, unset_rating{};
    std::string rating_numerator, rating_denominator;
    wormedit::chart_id_t target_chart_id;
    bool insert_after{};
    auto operator==(const project_chart_action_t&) const -> bool = default;
};
} // namespace wormedit::ui


typedef enum WormUiProjectOutputGroupActionKind {
    WORM_UI_PROJECT_OUTPUT_GROUP_NONE = 0,
    WORM_UI_PROJECT_OUTPUT_GROUP_CREATE,
    WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE,
    WORM_UI_PROJECT_OUTPUT_GROUP_DELETE,
    WORM_UI_PROJECT_OUTPUT_GROUP_PREVIEW,
} WormUiProjectOutputGroupActionKind;

namespace wormedit::ui {
struct project_output_group_action_t {
    WormUiProjectOutputGroupActionKind kind{};
    wormedit::song_id_t project_id;
    std::uint64_t document_revision{}, session_generation{};
    std::size_t group_index{};
    std::string name, path;
    wormedit::format_family_t family{};
    wormedit::output_destination_kind_t destination_kind{};
    wormedit::existing_files_policy_t existing_files{};
    std::optional<wormedit::stepmania_export_policy_t> stepmania;
    bool flatten_bms_branches{};
    wormedit::export_audio_settings_t audio;
    wormedit::bms_export_settings_t bms;
    std::vector<wormedit::chart_id_t> chart_ids;
    // Difficulties whose osu! settings the target's form changed.
    std::vector<wormedit::osu_difficulty_edit_t> osu_difficulties;
    auto operator==(const project_output_group_action_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct project_settings_action_t {
    bool requested{};
    wormedit::song_id_t project;
    std::uint64_t revision{}, session_generation{};
    wormedit::project_setting_field_t field{};
    bool use_program_default{};
    std::uint32_t integer{};
    std::string text;
};
} // namespace wormedit::ui
