#include "sys/project/project_view.h"
#include "ui/frontend/file_jobs.h"
#include "ui/frontend/project.h"
#include "ui/frontend/setup_view.h"
#include "sys/project/output_group_export.h"
#include "core/text_util.h"
#include "sys/metadata/metadata_commands.h"
#include <wormedit/core/rational.h>

#include <wormedit/core/timing.h>
#include <wormedit/core/timing_links.h>
#include <wormedit/core/chart_editor.h>
#include <wormedit/core/project_settings.h>
#include <wormedit/core/preferences.h>
#include <wormedit/core/lane_profiles.h>
#include <wormedit/formats/conversion.h>

#include <algorithm>
#include <iomanip>
#include <functional>
#include <locale>
#include <sstream>

namespace wormedit::sys {
auto apply_project_settings_ui_action(document_history_t& history,
    const ui::project_settings_action_t& action) -> document_command_result_t {
    auto candidate = history.document.settings;
    const auto text = action.use_program_default ? std::nullopt : std::optional{action.text};
    switch (action.field) {
    case project_setting_field_t::default_snap:
        candidate.default_snap = action.use_program_default ? std::nullopt : std::optional{action.integer}; break;
    case project_setting_field_t::audio_directory: candidate.audio_asset_directory = text; break;
    case project_setting_field_t::visual_directory: candidate.visual_asset_directory = text; break;
    default: return document_command_transaction_t::rejection(history.document.revision,
        diagnostic_code_t::invalid_id, "Unknown project setting.");
    }
    return apply_project_settings_command(history, {.project = action.project, .revision = action.revision}, std::move(candidate));
}
namespace {
constexpr std::size_t maximum_project_display_text_bytes = 4096;

auto display_text(std::string_view text) -> std::string {
    if (text.size() <= maximum_project_display_text_bytes) return std::string{text};
    return std::string{text_util::truncate_utf8(text, maximum_project_display_text_bytes - 3)} + "...";
}

auto decimal_value(signed_rational_t value, unsigned precision) -> std::string {
    if (value.denominator == 0) return "Invalid";
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed << std::setprecision(precision) << to_long_double(value);
    return stream.str();
}

void build_project_chart_mode_view(const chart_document_t& chart, project_chart_row_view_t& row) {
    if (chart.lane_layouts.empty()) { row.mode = "No lane layout"; return; }
    const auto& layout = chart.lane_layouts.front().layout;
    row.mode = display_text(layout.display_name.empty() ? layout.profile_id : layout.display_name);
    row.key_count = static_cast<std::uint32_t>(std::ranges::count_if(layout.lanes, [](const auto& lane) {
        return lane.role == lane_role_t::playable || lane.role == lane_role_t::foot_pedal;
    }));
}

void build_project_chart_groups_view(const song_document_t& document, project_chart_row_view_t& row) {
    std::string names;
    for (const auto& group : document.output_groups) {
        if (std::ranges::find(group.charts, row.chart) == group.charts.end()) continue;
        ++row.output_group_count;
        if (names.size() > maximum_project_display_text_bytes) continue;
        if (!names.empty()) names += ", ";
        names += display_text(group.name);
    }
    row.output_groups = names.empty() ? "Unassigned" : display_text(names);
}

void build_project_chart_length_view(const chart_document_t& chart, project_chart_row_view_t& row) {
    const auto built = timing_index_t::from(chart, {.allow_bounded_clock = true});
    if (!built.value) {
        row.length = "Unavailable";
        row.diagnostic = built.diagnostics.empty() ? "Chart timing is unavailable."
            : display_text(built.diagnostics.front().message);
        return;
    }
    const auto begin = built.value->query_seconds(0, timing_boundary_side_t::before_delays);
    const auto end =
        built.value->query_seconds(built.value->total_rows, timing_boundary_side_t::after_stops);
    if (!begin || !end) { row.length = "Unavailable"; row.diagnostic = "Chart length query failed."; return; }
    const auto seconds = to_long_double(end->value) - to_long_double(begin->value);
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream << std::fixed << std::setprecision(2) << seconds << " s";
    row.length = stream.str();
}

} // namespace

auto project_chart_row_view_t::from(const song_document_t& document, const chart_document_t& chart)
    -> project_chart_row_view_t {
    project_chart_row_view_t row{.chart = chart.id, .name = display_text(chart.metadata.name),
        .author = display_text(chart.metadata.author),
        .rating = chart.metadata.rating ? decimal_value(*chart.metadata.rating, 2) : "Unset",
        .osu_difficulty = osu_difficulty_t::from(document, chart)};
    build_project_chart_mode_view(chart, row);
    build_project_chart_groups_view(document, row);
    for (std::size_t family = 0; family < row.output_incompatibility_reasons.size(); ++family) {
        const auto compatibility = output_family_compatibility(
            chart, static_cast<format_family_t>(family));
        if (compatibility.compatible)
            row.compatible_output_families |= std::uint32_t{1} << family;
        else
            row.output_incompatibility_reasons[family] = compatibility.reason;
    }
    for (const auto& measure : chart.measures) row.note_count += measure.notes.size();
    build_project_chart_length_view(chart, row);
    return row;
}

namespace {
auto reorder_project_chart(document_history_t& history, const project_chart_command_t& action)
    -> project_chart_command_result_t {
    const auto charts = history.document.read_charts();
    const auto* source = history.read_chart(action.chart);
    const auto* target = history.read_chart(action.target_chart);
    if (!source || !target)
        return {.command = {.revision = history.document.revision, .diagnostics = {{
            .severity = diagnostic_severity_t::error, .code = diagnostic_code_t::invalid_id,
            .message = "Chart reorder is stale or its source or destination no longer exists."}}}};
    const auto source_index = static_cast<std::size_t>(std::ranges::find(charts, source->id, [](const auto* chart) { return chart->id; }) - charts.begin());
    auto destination =
        static_cast<std::size_t>(std::ranges::find(charts, target->id, [](const auto* chart) { return chart->id; }) - charts.begin()) + (action.insert_after ? 1 : 0);
    if (destination > source_index) --destination;
    if (destination == source_index) return {.command = {.revision = history.document.revision}};
    return {.command = apply_reorder_chart_command(history, action.chart, destination)};
}
} // namespace

auto apply_project_chart_command(document_history_t& history,
    const project_chart_command_t& action, const default_lane_keys_t* defaults) -> project_chart_command_result_t {
    if (action.kind == project_chart_command_kind_t::batch_metadata)
        return {.command = apply_batch_chart_metadata_edit(history, action.expected_revision, action.metadata)};
    const auto label = action.kind == project_chart_command_kind_t::reorder
        ? "Chart reorder" : "Project chart action";
    if (auto rejected = metadata_command_detail::stale_rejection(history, action.expected_revision, label))
        return {.command = std::move(*rejected)};
    if (action.kind == project_chart_command_kind_t::reorder)
        return reorder_project_chart(history, action);
    if (action.kind == project_chart_command_kind_t::create) {
        auto created = !action.chart
                           ? apply_new_chart_command(history, make_bms_7k_profile(), format_family_t::native_project, defaults, action.timing_sources)
                           : apply_add_chart_command(history, action.chart, defaults, action.timing_sources);
        return {.command = std::move(created.command), .open_chart = created.payload.chart};
    }
    if (action.kind == project_chart_command_kind_t::duplicate) {
        auto copy = action.selected_charts.empty()
            ? apply_duplicate_chart_command(history, action.chart)
            : apply_duplicate_charts_command(history, action.selected_charts);
        return {.command = std::move(copy.command)};
    }
    if (action.kind == project_chart_command_kind_t::erase)
        return {.command = action.selected_charts.empty()
            ? apply_delete_chart_command(history, action.chart)
            : apply_delete_charts_command(history, action.selected_charts)};

    const auto* chart = history.read_chart(action.chart);
    if (chart == nullptr)
        return {.command = {.revision = history.document.revision, .diagnostics = {{
            .severity = diagnostic_severity_t::error, .code = diagnostic_code_t::invalid_id,
            .message = "Project chart action is stale or its chart no longer exists."}}}};
    if (action.kind == project_chart_command_kind_t::open)
        return {.command = {.revision = history.document.revision}, .open_chart = action.chart};
    const auto charts = history.document.read_charts();
    const auto index = static_cast<std::size_t>(std::ranges::find(charts, chart->id, [](const auto* value) { return value->id; }) - charts.begin());
    const bool up = action.kind == project_chart_command_kind_t::move_up;
    if ((up && index == 0) || (!up && index + 1 == charts.size()))
        return {.command = {.revision = history.document.revision}};
    return {.command =
                apply_reorder_chart_command(history, action.chart, up ? index - 1 : index + 1)};
}

auto project_chart_table_view_t::from(const song_document_t& document) -> project_chart_table_view_t {
    const auto charts = document.read_charts();
    project_chart_table_view_t table;
    table.rows.reserve(charts.size());
    for (const auto* chart : charts)
        if (chart->id) table.rows.push_back(project_chart_row_view_t::from(document, *chart));
    table.total_charts = table.rows.size();
    return table;
}

auto project_chart_table_view_t::from(project_chart_table_cache_t& cache,
                                    const song_document_t& document,
                                    std::uint64_t session_generation)
    -> const project_chart_table_view_t& {
    const project_chart_table_cache_key_t key{.document = document_stamp_t::from(document),
                                             .session_generation = session_generation};
    using builder_t = auto (*)(const song_document_t&) -> project_chart_table_view_t;
    return cache.get_or_build(key, std::bind_front(
        static_cast<builder_t>(&project_chart_table_view_t::from), std::cref(document)));
}
namespace {
void publish_row_error(project_chart_runtime_t& runtime, const wormedit::ui::project_chart_action_t& action,
    const std::string& message) {
    const auto update = [&](std::uint64_t id) {
        if (message.empty()) runtime.row_errors.erase(id);
        else runtime.row_errors[id] = message;
    };
    if (action.chart_id) update(action.chart_id.value);
    if (action.selected_chart_ids.size() <= maximum_batch_chart_metadata_charts)
        for (size_t index = 0; index < action.selected_chart_ids.size(); ++index) update(action.selected_chart_ids[index].value);
}
} // namespace

auto project_chart_command_t::from(const ui::project_chart_action_t& action,
                                  std::optional<chart_id_t> active_chart)
    -> result_t<project_chart_command_t, std::string> {
    project_chart_command_t command{.timing_sources = action.timing_sources, .expected_revision = action.document_revision,
        .chart = action.chart_id, .target_chart = action.target_chart_id,
        .insert_after = action.insert_after, .selected_charts = action.selected_chart_ids};
    switch (action.kind) {
    case WORM_UI_PROJECT_CHART_NEW: command.kind = project_chart_command_kind_t::create; break;
    case WORM_UI_PROJECT_CHART_DUPLICATE: command.kind = project_chart_command_kind_t::duplicate; break;
    case WORM_UI_PROJECT_CHART_DELETE: command.kind = project_chart_command_kind_t::erase; break;
    case WORM_UI_PROJECT_CHART_UP: command.kind = project_chart_command_kind_t::move_up; break;
    case WORM_UI_PROJECT_CHART_DOWN: command.kind = project_chart_command_kind_t::move_down; break;
    case WORM_UI_PROJECT_CHART_OPEN: command.kind = project_chart_command_kind_t::open; break;
    case WORM_UI_PROJECT_CHART_BATCH_METADATA: command.kind = project_chart_command_kind_t::batch_metadata; break;
    case WORM_UI_PROJECT_CHART_REORDER: command.kind = project_chart_command_kind_t::reorder; break;
    default: return std::unexpected("Project chart action is invalid.");
    }
    if (command.kind == project_chart_command_kind_t::create && !command.chart && active_chart)
        command.chart = *active_chart;
    if (command.kind != project_chart_command_kind_t::batch_metadata) return command;
    if (action.selected_chart_ids.empty() ||
        action.selected_chart_ids.size() > maximum_batch_chart_metadata_charts)
        return std::unexpected("Batch metadata selection or rating is invalid.");
    command.metadata.charts = action.selected_chart_ids;
    if (action.edit_name) command.metadata.name = action.name;
    if (action.edit_author) command.metadata.author = action.author;
    command.metadata.edit_rating = action.edit_rating;
    if (action.edit_rating && !action.unset_rating) {
        command.metadata.rating = parse_metadata_rating(action.rating_numerator, action.rating_denominator);
        if (!command.metadata.rating)
            return std::unexpected("Batch metadata selection or rating is invalid.");
    }
    return command;
}

auto project_chart_runtime_t::preview_job(task_scheduler_t& scheduler) -> output_preview_job_t& {
    if (!preview_job_ || (!preview_job_->is_busy() && !preview_job_->is_bound_to(scheduler)))
        preview_job_.emplace(scheduler, 1, "Preview failed.",
                             "scheduler outstanding-task capacity exceeded", "Preview failed.",
                             async_job_destruction_policy_t::release);
    return *preview_job_;
}

void project_chart_runtime_t::cancel_preview() {
    preview_progress_.reset();
    if (preview_job_) {
        preview_job_->cancel();
        preview_job_.reset();
    }
}

void project_chart_runtime_t::request_cancel_preview() {
    if (!preview_job_ || !preview_job_->is_busy()) return;
    preview_job_->cancel(async_job_cancel_policy_t::retain_completion);
}

auto project_chart_runtime_t::preview_view() const -> ui::file_job_view_t {
    return {.active = preview_job_ && preview_job_->is_busy(),
            .cancelling = preview_job_ && preview_job_->is_cancel_requested(),
            .completed = preview_progress_ ? preview_progress_->completed.load() : 0,
            .total = preview_progress_ ? preview_progress_->total.load() : 0,
            .label = "Converting and checking preview artifacts"};
}

namespace {
constexpr std::size_t maximum_plan_rows = 512;
}

void output_preview_record_t::accept(
    std::shared_ptr<const output_group_export_preparation_t> result) {
    preparation = std::move(result);
    const auto& preview = *preparation;
    const auto file_count = std::min(preview.files.size(), maximum_plan_rows);
    plan_paths.resize(file_count);
    for (std::size_t row = 0; row < file_count; ++row)
        plan_paths[row] = preview.files[row].path.generic_string();
    const auto warnings = std::ranges::count(
        preview.converted.diagnostics, diagnostic_severity_t::warning,
        &conversion_diagnostic_t::severity);
    const auto errors = std::ranges::count(
        preview.converted.diagnostics, diagnostic_severity_t::error,
        &conversion_diagnostic_t::severity);
    status = "Preview: " + std::to_string(preview.files.size()) + " file(s), " +
             std::to_string(warnings) + " conversion warning(s), " +
             std::to_string(errors) + " conversion error(s).";
}

void project_chart_runtime_t::bind_output_previews(const song_document_t& document) {
    const project_chart_table_cache_key_t key{.document = document_stamp_t::from(document),
                                             .session_generation = session_generation};
    if (output_preview_key_ == key) return;
    cancel_preview();
    output_previews.clear();
    output_previews.reserve(document.output_groups.size());
    for (const auto& group : document.output_groups)
        output_previews.push_back({.path = group.relative_output_path.generic_string()});
    output_preview_key_ = key;
}

void project_chart_runtime_t::collect_output_preview(const song_document_t& document) {
    bind_output_previews(document);
    if (!preview_job_) return;
    auto result = preview_job_->poll();
    if (!result) return;
    preview_progress_.reset();
    const auto& identity = *result ? result->value().identity : result->error().identity;
    if (identity.document != *output_preview_key_ || identity.index >= output_previews.size())
        return;
    auto& group = output_previews[identity.index];
    if (is_cancel_requested(*result))
        group.status = "Conversion preview cancelled.";
    else if (!*result)
        group.status = result->error().cause.message;
    else
        group.accept(std::move(result->value().payload));
}

void project_chart_runtime_t::prepare_setup(const song_document_t& document) {
    const project_chart_table_cache_key_t key{.document = document_stamp_t::from(document),
                                             .session_generation = session_generation};
    if (!cache.is_bound_to(key))
        std::erase_if(row_errors, [&](const auto& error) {
            return document.read_chart(chart_id_t{error.first}) == nullptr;
        });
    (void)project_chart_table_view_t::from(cache, document, session_generation);
}

namespace {
auto ui_plan_action(output_group_export_file_action_t action) -> WormUiOutputPlanAction {
    switch (action) {
    case output_group_export_file_action_t::new_file: return WORM_UI_OUTPUT_PLAN_NEW;
    case output_group_export_file_action_t::replace: return WORM_UI_OUTPUT_PLAN_REPLACE;
    case output_group_export_file_action_t::reuse: return WORM_UI_OUTPUT_PLAN_REUSE;
    case output_group_export_file_action_t::copy: return WORM_UI_OUTPUT_PLAN_COPY;
    }
    return WORM_UI_OUTPUT_PLAN_NEW;
}

void build_output_preview_view(const output_preview_record_t& record,
                               ui::project_output_group_view_t& view) {
    if (!record.preparation) {
        view.plan_rows.clear();
        view.diagnostics.clear();
        view.plan_rows_truncated = false;
        view.diagnostics_truncated = false;
        return;
    }
    const auto& preview = *record.preparation;
    const auto file_count = record.plan_paths.size();
    view.plan_rows.resize(file_count);
    for (std::size_t row = 0; row < file_count; ++row)
        view.plan_rows[row] = {.path = record.plan_paths[row], .action = ui_plan_action(preview.files[row].action),
                              .bytes = preview.files[row].bytes};
    const auto diagnostic_count = std::min(preview.converted.diagnostics.size(), maximum_plan_rows);
    view.diagnostics.resize(diagnostic_count);
    for (std::size_t row = 0; row < diagnostic_count; ++row)
        view.diagnostics[row] = {.message = preview.converted.diagnostics[row].message,
                                .severity = preview.converted.diagnostics[row].severity};
    view.plan_rows_truncated = file_count != preview.files.size();
    view.diagnostics_truncated = diagnostic_count != preview.converted.diagnostics.size();
}

auto output_group_policy_problem(const output_group_t& group) -> std::string {
    if (group.family == format_family_t::stepmania && !group.stepmania)
        return "StepMania export policy is required.";
    if (group.stepmania) {
        if (!group.stepmania->has_known_settings())
            return "StepMania export policy contains an unsupported setting.";
        if (auto validation = group.stepmania->validate(); !validation)
            return std::move(validation.error().message);
    }
    return {};
}

void build_output_group_view(const project_chart_runtime_t& runtime, const song_document_t& doc,
                             ui::setup_view_t& view) {
    view.output_groups.resize(doc.output_groups.size());
    for (std::size_t index = 0; index < doc.output_groups.size(); ++index) {
        const auto& group = doc.output_groups[index];
        auto& projected = view.output_groups[index];
        const auto& record = runtime.output_previews[index];
        projected.document_index = index;
        projected.name = group.name;
        projected.family = group.family;
        projected.path = record.path;
        projected.destination_kind = group.destination_kind;
        projected.chart_ids.assign(group.charts.begin(), group.charts.end());
        projected.preview_status = record.status;
        projected.existing_files = group.existing_files;
        projected.stepmania = group.stepmania && group.stepmania->has_known_settings()
                                  ? group.stepmania : std::nullopt;
        projected.policy_problem = output_group_policy_problem(group);
        projected.flatten_bms_branches = group.flatten_bms_branches;
        projected.audio = group.audio;
        projected.bms = group.bms;
        build_output_preview_view(record, projected);
    }
}

auto run_output_preview(const output_group_export_request_t& request, std::stop_token stop)
    -> output_preview_job_t::work_outcome_t {
    if (stop.stop_requested())
        return std::unexpected(
            error_t<failure_code_t>{failure_code_t::cancelled, "Preview cancelled."});
    auto prepared = output_group_export_preparation_t::from(request, stop);
    if (!prepared)
        return std::unexpected(
            error_t<failure_code_t>{failure_code_t::invalid_request,
                                    "Cannot export: " + prepared.error()});
    return std::move(*prepared);
}
} // namespace

auto project_chart_runtime_t::start_output_preview(const song_document_t& doc,
    std::size_t index, task_scheduler_t& scheduler,
    const std::filesystem::path& asset_base) -> project_chart_ui_result_t {
    bind_output_previews(doc);
    if (preview_job_ && preview_job_->is_busy())
        return {.status = "Wait for the current conversion preview."};
    auto progress = std::make_shared<job_progress_t>();
    const auto started = preview_job(scheduler).request(
        [&doc, index, &progress, &asset_base] {
            return output_group_export_request_t{
                .document = doc,
                .plan = output_group_export_plan_t::from(doc, doc.output_groups[index]),
                .asset_base = asset_base,
                .progress = progress};
        },
        {.document = *output_preview_key_, .index = index},
        run_output_preview);
    if (!started)
        return {.status = started.error().message};
    preview_progress_ = std::move(progress);
    auto& group = output_previews[index];
    group.preparation.reset();
    group.plan_paths.clear();
    group.status = "Preview running…";
    return {.status = "Conversion preview started.", .severity = notification_severity_t::info};
}

auto apply_project_output_group_ui_action(project_chart_runtime_t& runtime,
    document_history_t& history, const wormedit::ui::project_output_group_action_t& action,
    task_scheduler_t& scheduler,
    const std::filesystem::path& asset_base) -> project_chart_ui_result_t {
    const document_stamp_t stamp{.project = song_id_t{action.project_id},
                                 .revision = action.document_revision};
    if (!stamp.is_current(history.document) || action.session_generation != runtime.session_generation)
        return {.status = stale_action_message("Output group action")};
    const bool create = action.kind == WORM_UI_PROJECT_OUTPUT_GROUP_CREATE;
    if (!create && action.group_index >= history.document.output_groups.size())
        return {.status = "Output group is no longer available."};
    if (action.kind == WORM_UI_PROJECT_OUTPUT_GROUP_PREVIEW)
        return runtime.start_output_preview(history.document, action.group_index, scheduler, asset_base);
    document_command_result_t result;
    if (action.kind == WORM_UI_PROJECT_OUTPUT_GROUP_DELETE)
        result = apply_delete_output_group_command(history, action.group_index);
    else {
        if (action.kind != WORM_UI_PROJECT_OUTPUT_GROUP_CREATE && action.kind != WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE)
            return {.status = "Output group action is invalid."};
        output_group_t group{.name = action.name,
                             .family = action.family,
                             .destination_kind = action.destination_kind,
                             .relative_output_path = action.path,
                             .existing_files =
                                 action.existing_files,
                             .stepmania = action.stepmania,
                             .flatten_bms_branches = action.flatten_bms_branches,
                             .audio = action.audio,
                             .bms = action.bms};
        group.charts = action.chart_ids;
        result = apply_set_output_group_command(
            history, create ? std::nullopt : std::optional{action.group_index}, std::move(group), action.osu_difficulties);
    }
    if (!result) return {.status = result.diagnostics.empty() ? "Output group was not changed." : result.diagnostics.front().message};
    return {.status = "Output groups updated.", .applied = true, .severity = notification_severity_t::success};
}

} // namespace wormedit::sys

void wormedit::ui::project_settings_view_t::refill(const song_document_t& document,
                                                 const program_preferences_t& preferences) {
    const auto& settings = document.settings;
    const auto effective = settings.effective(preferences);
    snap_overridden = settings.default_snap.has_value();
    audio_overridden = settings.audio_asset_directory.has_value();
    visual_overridden = settings.visual_asset_directory.has_value();
    default_snap = effective.default_snap.value;
    program_default_snap = preferences.editor.default_snap;
    audio_directory = effective.audio_asset_directory.value;
    visual_directory = effective.visual_asset_directory.value;
}

void wormedit::ui::setup_view_t::refill(const sys::project_chart_runtime_t& runtime,
                                      const song_document_t& document) {
    using namespace wormedit::sys;
    if (!visible) return;
    build_output_group_view(runtime, document, *this);
    const auto& table = runtime.cache.value();
    charts.resize(table.rows.size());
    for (std::size_t index = 0; index < table.rows.size(); ++index) {
        const auto& row = table.rows[index];
        const auto error = runtime.row_errors.find(row.chart.value);
        auto& projected = charts[index];
        projected = {.chart_id = row.chart, .name = row.name, .author = row.author,
            .rating = row.rating, .mode = row.mode, .key_count = row.key_count,
            .output_groups = row.output_groups, .compatible_output_families = row.compatible_output_families,
            .note_count = row.note_count, .length = row.length,
            .diagnostic = error == runtime.row_errors.end() ? row.diagnostic : error->second,
            .osu_difficulty = row.osu_difficulty};
        for (std::size_t family = 0; family < row.output_incompatibility_reasons.size(); ++family)
            projected.output_incompatibility_reasons[family] = row.output_incompatibility_reasons[family];
    }
    song_id = document.id;
    timing_categories.resize(wormedit::timing_categories.size());
    for (std::size_t index = 0; index < timing_categories.size(); ++index) {
        timing_categories[index].category = wormedit::timing_categories[index].kind;
        timing_categories[index].label = wormedit::timing_categories[index].label;
    }
    document_revision = document.revision;
    session_generation = runtime.session_generation;
    output_suggestions.clear();
    if (document.output_groups.empty()) {
        const auto* selected = document.read_chart(selected_chart_id);
        const auto charts = document.read_charts();
        if (!selected && !charts.empty()) selected = charts.front();
        if (selected)
            for (const auto& suggestion : suggested_output_groups(*selected))
                output_suggestions.push_back({.name = suggestion.label, .family = suggestion.family,
                    .path = suggestion.relative_output_path, .stepmania = suggestion.stepmania});
    }
}

namespace wormedit::sys {

auto apply_project_chart_ui_action(project_chart_runtime_t& runtime,
    document_history_t& history, const wormedit::ui::project_chart_action_t& action,
    std::optional<chart_id_t> active_chart, const default_lane_keys_t* defaults) -> project_chart_ui_result_t {
    if (action.session_generation != runtime.session_generation)
        return {.status = stale_action_message("Project chart action")};
    const auto command = project_chart_command_t::from(action, active_chart);
    if (!command) {
        if (action.kind == WORM_UI_PROJECT_CHART_BATCH_METADATA)
            publish_row_error(runtime, action, command.error());
        return {.status = command.error()};
    }
    auto result = apply_project_chart_command(history, *command, defaults);
    const auto error = result.command.diagnostics.empty() ? std::string{} : result.command.diagnostics.front().message;
    publish_row_error(runtime, action, error);
    if (!error.empty()) {
        const auto severity = result.command.diagnostics.front().severity;
        return {.status = error,
                .severity = to_notification_severity(severity, notification_severity_t::info)};
    }
    return {.status = result.command.applied ? "Project chart changes applied." : "Project chart action completed.",
        .open_chart = result.open_chart, .applied = result.command.applied,
        .severity = result.command.applied ? notification_severity_t::success : notification_severity_t::info};
}

} // namespace wormedit::sys
