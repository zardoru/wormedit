#pragma once
#include "catalog.h"
#include "timing_links.h"
#include <wormedit/core/export_audio.h>
#include <wormedit/core/vocabulary.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wormedit {
struct song_document_t;
struct program_preferences_t;
enum class diagnostic_severity_t;
namespace sys { class project_chart_runtime_t; }
} // namespace wormedit

typedef enum WormUiOutputPlanAction {
    WORM_UI_OUTPUT_PLAN_NEW = 0,
    WORM_UI_OUTPUT_PLAN_REPLACE,
    WORM_UI_OUTPUT_PLAN_REUSE,
    WORM_UI_OUTPUT_PLAN_COPY,
} WormUiOutputPlanAction;

namespace wormedit::ui {
struct output_plan_row_view_t {
    std::string_view path;
    WormUiOutputPlanAction action{};
    std::uint64_t bytes{};
    auto operator==(const output_plan_row_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct output_diagnostic_row_view_t {
    std::string_view message;
    wormedit::diagnostic_severity_t severity{};
    auto operator==(const output_diagnostic_row_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct project_output_suggestion_view_t {
    std::string_view name;
    wormedit::format_family_t family{};
    std::string_view path;
    std::optional<wormedit::stepmania_export_policy_t> stepmania;
    auto operator==(const project_output_suggestion_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct project_chart_row_view_t {
    wormedit::chart_id_t chart_id;
    std::string_view name, author, rating, mode;
    std::uint32_t key_count{};
    std::string_view output_groups;
    std::uint32_t compatible_output_families{};
    std::array<std::string_view, 5> output_incompatibility_reasons;
    std::uint64_t note_count{};
    std::string_view length, diagnostic;
    wormedit::osu_difficulty_t osu_difficulty;
    auto operator==(const project_chart_row_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct project_output_group_view_t {
    std::size_t document_index{};
    std::string_view name;
    wormedit::format_family_t family{};
    std::string_view path;
    wormedit::output_destination_kind_t destination_kind{};
    std::vector<wormedit::chart_id_t> chart_ids;
    std::string_view preview_status;
    std::string policy_problem;
    wormedit::existing_files_policy_t existing_files{};
    std::optional<wormedit::stepmania_export_policy_t> stepmania;
    bool flatten_bms_branches{};
    wormedit::export_audio_settings_t audio;
    wormedit::bms_export_settings_t bms;
    std::vector<output_plan_row_view_t> plan_rows;
    bool plan_rows_truncated{};
    std::vector<output_diagnostic_row_view_t> diagnostics;
    bool diagnostics_truncated{};
    void reset() {
        auto charts = std::move(chart_ids);
        auto plans = std::move(plan_rows);
        auto messages = std::move(diagnostics);
        *this = {};
        chart_ids = std::move(charts);
        plan_rows = std::move(plans);
        diagnostics = std::move(messages);
        chart_ids.clear();
        plan_rows.clear();
        diagnostics.clear();
    }
    auto operator==(const project_output_group_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct project_settings_view_t {
    bool snap_overridden{}, audio_overridden{}, visual_overridden{};
    std::uint32_t default_snap{}, program_default_snap{};
    std::string_view audio_directory, visual_directory;
    void refill(const wormedit::song_document_t&, const wormedit::program_preferences_t&);
};
struct setup_view_t {
    std::vector<timing_link_category_view_t> timing_categories;
    kind_catalog_view_t<wormedit::format_family_t> output_families;
    kind_catalog_view_t<wormedit::text_encoding_t> bms_encodings;
    bool visible{};
    bool project_has_native_path{};
    wormedit::song_id_t song_id;
    std::uint64_t document_revision{}, session_generation{};
    std::vector<project_chart_row_view_t> charts;
    std::vector<project_output_group_view_t> output_groups;
    std::vector<project_output_suggestion_view_t> output_suggestions;
    wormedit::chart_id_t selected_chart_id;
    std::size_t chart_count{}, audio_asset_count{}, visual_asset_count{};
    project_settings_view_t settings;

    void reset() {
        auto retained_timing_categories = std::move(timing_categories);
        auto families = std::move(output_families);
        auto encodings = std::move(bms_encodings);
        auto retained_charts = std::move(charts);
        auto groups = std::move(output_groups);
        auto suggestions = std::move(output_suggestions);
        for (auto& group : groups) group.reset();
        *this = {};
        timing_categories = std::move(retained_timing_categories);
        output_families = std::move(families);
        bms_encodings = std::move(encodings);
        charts = std::move(retained_charts);
        output_groups = std::move(groups);
        output_suggestions = std::move(suggestions);
        charts.clear();
        output_suggestions.clear();
    }
    void refill(const wormedit::sys::project_chart_runtime_t&, const wormedit::song_document_t&);

};
} // namespace wormedit::ui
