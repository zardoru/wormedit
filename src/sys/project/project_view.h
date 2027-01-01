#pragma once

#include "sys/project/output_group_export.h"
#include <map>
#include <optional>
#include <wormedit/core/async_job.h>
#include <wormedit/core/job_progress.h>
#include <wormedit/core/document.h>
#include <wormedit/core/command.h>
#include <wormedit/core/keyed_cache.h>
#include <wormedit/core/metadata_editor.h>
#include <wormedit/core/notifications.h>
#include <wormedit/formats/conversion.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace wormedit::ui {
struct file_job_view_t;
struct project_chart_action_t;
struct project_output_group_action_t;
struct project_settings_action_t;
}

namespace wormedit { struct default_lane_keys_t; }
namespace wormedit::sys {
[[nodiscard]] auto apply_project_settings_ui_action(document_history_t&,
    const ui::project_settings_action_t&) -> document_command_result_t;

struct project_chart_row_view_t {
    chart_id_t chart;
    std::string name;
    std::string author;
    std::string rating;
    std::string mode;
    std::uint32_t key_count{};
    std::string output_groups;
    std::size_t output_group_count{};
    std::uint32_t compatible_output_families{};
    std::array<std::string, 5> output_incompatibility_reasons;
    std::uint64_t note_count{};
    std::string length;
    std::string diagnostic;
    osu_difficulty_t osu_difficulty;

    [[nodiscard]] static auto from(const song_document_t& document, const chart_document_t& chart)
        -> project_chart_row_view_t;
};

struct project_chart_table_cache_key_t {
    document_stamp_t document;
    std::uint64_t session_generation{};
    auto operator==(const project_chart_table_cache_key_t&) const -> bool = default;
};
struct project_chart_table_view_t;
using project_chart_table_cache_t = wormedit::keyed_cache_t<
    project_chart_table_cache_key_t, project_chart_table_view_t>;

struct project_chart_table_view_t {
    std::vector<project_chart_row_view_t> rows;
    std::size_t total_charts{};

    [[nodiscard]] static auto from(const song_document_t& document) -> project_chart_table_view_t;

    // Caller-owned session generation distinguishes reopened documents with identical IDs/revisions.
    [[nodiscard]] static auto from(project_chart_table_cache_t& cache,
                                   const song_document_t& document,
                                   std::uint64_t session_generation)
        -> const project_chart_table_view_t&;
};

enum class project_chart_command_kind_t { create, duplicate, erase, move_up, move_down, open, batch_metadata, reorder };
struct project_chart_command_t {
    timing_link_selection_t timing_sources;
    [[nodiscard]] static auto from(const ui::project_chart_action_t&,
                                   std::optional<chart_id_t> active_chart = {})
        -> result_t<project_chart_command_t, std::string>;
    project_chart_command_kind_t kind{project_chart_command_kind_t::open};
    std::uint64_t expected_revision{};
    chart_id_t chart; // create: active chart template; other actions: target row.
    batch_chart_metadata_action_t metadata;
    chart_id_t target_chart;
    bool insert_after{};
    std::vector<chart_id_t> selected_charts;
};
struct project_chart_command_result_t {
    document_command_result_t command;
    std::optional<chart_id_t> open_chart;
};
// Scalar UI actions are translated by the caller; all mutations remain revision checked.
[[nodiscard]] auto apply_project_chart_command(document_history_t& history,
    const project_chart_command_t& action, const default_lane_keys_t* defaults = nullptr) -> project_chart_command_result_t;

struct output_preview_identity_t {
    project_chart_table_cache_key_t document;
    std::size_t index{};
    auto operator==(const output_preview_identity_t&) const -> bool = default;
};
using output_preview_job_t =
    async_job_t<output_group_export_request_t, output_group_export_preparation_t,
                output_preview_identity_t>;

struct output_preview_record_t {
    std::string path;
    std::string status{"Preview not run"};
    std::shared_ptr<const output_group_export_preparation_t> preparation;
    std::vector<std::string> plan_paths;

    void accept(std::shared_ptr<const output_group_export_preparation_t>);
};

struct project_chart_ui_result_t;
struct document_edit_inputs_t;
struct compose_editor_inputs_t;
struct application_command_state_t;

class project_chart_runtime_t {
  public:
    project_chart_runtime_t() = default;
    explicit project_chart_runtime_t(std::uint64_t generation) : session_generation(generation) {}
    std::uint64_t session_generation{1};
    project_chart_table_cache_t cache;
    std::map<std::uint64_t, std::string> row_errors;
    std::vector<output_preview_record_t> output_previews;

    [[nodiscard]] auto dispatch_project_settings_action(const ui::project_settings_action_t& action,
        const document_edit_inputs_t& document) const -> bool;
    [[nodiscard]] auto dispatch_project_chart_action(const ui::project_chart_action_t& action,
        const ui::project_output_group_action_t& group, bool handled, bool loaded,
        const document_edit_inputs_t& document, const compose_editor_inputs_t& editor,
        task_scheduler_t& scheduler, const std::filesystem::path& asset_base,
        const default_lane_keys_t& defaults) -> bool;

    void prepare_setup(const song_document_t&);
    void collect_output_preview(const song_document_t&);
    [[nodiscard]] auto start_output_preview(const song_document_t&, std::size_t index,
        task_scheduler_t&, const std::filesystem::path& asset_base) -> project_chart_ui_result_t;
    void request_cancel_preview();
    [[nodiscard]] auto preview_view() const -> ui::file_job_view_t;

  private:
    [[nodiscard]] auto preview_job(task_scheduler_t& scheduler) -> output_preview_job_t&;
    void bind_output_previews(const song_document_t&);
    void cancel_preview();
    std::optional<project_chart_table_cache_key_t> output_preview_key_;
    std::optional<output_preview_job_t> preview_job_;
    std::shared_ptr<job_progress_t> preview_progress_;
};
struct project_chart_ui_result_t {
    std::string status;
    std::optional<chart_id_t> open_chart;
    bool applied{};
    notification_severity_t severity{notification_severity_t::warning};
};

[[nodiscard]] auto apply_project_chart_ui_action(project_chart_runtime_t& runtime,
    document_history_t& history, const wormedit::ui::project_chart_action_t& action,
    std::optional<chart_id_t> active_chart = std::nullopt,
    const default_lane_keys_t* defaults = nullptr) -> project_chart_ui_result_t;

[[nodiscard]] auto apply_project_output_group_ui_action(project_chart_runtime_t& runtime,
    document_history_t& history, const wormedit::ui::project_output_group_action_t& action,
    task_scheduler_t& scheduler, const std::filesystem::path& asset_base = {}) -> project_chart_ui_result_t;

void remember_created_chart_snap(application_command_state_t& state, bool handled,
    const ui::project_chart_action_t& action, std::optional<chart_id_t> previous,
    std::optional<chart_id_t> selected, const project_settings_t& settings);

} // namespace wormedit::sys
