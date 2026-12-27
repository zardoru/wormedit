#include "sys/resources/resource_job_state.h"
#include "sys/commands/document_edit_feedback.h"

#include <wormedit/core/resource_file_copy.h>
#include <wormedit/core/resource_assignment.h>

#include <algorithm>
#include <span>
#include <utility>

namespace wormedit::sys {

namespace {
auto current_export_target(const output_group_export_task_result_t* result,
    const document_history_t& history, song_id_t project, std::uint64_t revision) -> notification_target_t {
    if (!result || history.document.id != project || history.document.revision != revision) return {};
    return result->target;
}

auto copy_failure_severity(wormedit::failure_code_t status)
    -> wormedit::notification_severity_t {
    using namespace wormedit;
    if (status == failure_code_t::cancelled)
        return notification_severity_t::info;
    if (status == failure_code_t::conflict)
        return notification_severity_t::warning;
    return notification_severity_t::error;
}

struct resource_copy_feedback_t {
    std::string message;
    wormedit::notification_severity_t severity{wormedit::notification_severity_t::error};
    bool publish{true};
    std::optional<wormedit::notification_source_t> source;
};

auto copy_task_failure(const resource_copy_job_t::completion_t& completed)
    -> std::optional<resource_copy_feedback_t> {
    using namespace wormedit;
    if (!completed) {
        return resource_copy_feedback_t{.message = completed.error().cause.message,
                                        .severity = completed.error().cause.code ==
                                                            failure_code_t::cancelled
                                                        ? notification_severity_t::info
                                                        : notification_severity_t::error};
    }
    const auto& copied = *completed->payload;
    if (copied)
        return std::nullopt;
    return resource_copy_feedback_t{.message = copied.error().message.empty()
                                                   ? "Resource copy failed."
                                                   : copied.error().message,
                                    .severity = copy_failure_severity(copied.error().code)};
}

auto complete_project_resource_copy(const resource_copy_identity_t& request,
                                    const wormedit::project_asset_copy_receipt_t& copied,
                                    wormedit::document_history_t& history,
                                    wormedit::workspace_controller_t& workspace)
    -> resource_copy_feedback_t {
    using namespace wormedit;
    if (!request.document.is_current(history.document))
        return {.message = stale_action_message("Resource copy relink"),
                .severity = notification_severity_t::warning};
    const auto audio = history.document.find_audio_asset(request.asset);
    const auto visual = std::ranges::find(history.document.visual_assets, request.asset,
                                          &visual_asset_t::id);
    const auto current_path = audio != nullptr
        ? audio->file_path()
        : visual != history.document.visual_assets.end() ? visual->source_path
                                                         : std::filesystem::path{};
    if (current_path != request.source_path)
        return {.message = "Resource copy finished, but its source changed; it was not relinked.",
                .severity = notification_severity_t::warning};
    const auto relinked = apply_resource_asset_relink(
        history,
        {.asset = request.asset, .source_path = copied.relative_path});
    if (!relinked.diagnostics.empty())
        return {.message = relinked.diagnostics.front().message,
                .severity = to_notification_severity(relinked.diagnostics.front().severity)};
    auto feedback = rebind_document_edit(
        workspace, history,
        {.success = copied.status == project_asset_copy_phase_t::reused
                        ? "Existing project copy linked to the resource."
                        : "Resource copied into the project and linked.",
         .rebind_failure = "Resource copied, but workspace rebinding failed.",
         .is_message_diagnostic = false,
         .source = notification_source_t::import_,
         .failure_source = notification_source_t::document});
    return {.message = std::string{feedback.message_text()},
            .severity = feedback.severity,
            .source = feedback.source};
}

auto complete_resource_copy(const resource_copy_identity_t& request,
                            const wormedit::project_asset_copy_receipt_t& copied,
                            wormedit::document_history_t& history,
                            wormedit::workspace_controller_t& workspace)
    -> resource_copy_feedback_t {
    using namespace wormedit;
    if (!request.export_copy)
        return complete_project_resource_copy(request, copied, history, workspace);
    const auto reference = export_asset_reference_path(request.output_path, copied.relative_path, std::nullopt,
                                                       request.export_folder);
    if (!reference)
        return {.message = "Export copy finished, but its chart-relative path is invalid.",
                .severity = notification_severity_t::warning};
    return {.message = copied.status == project_asset_copy_phase_t::reused
                ? "Identical export resource is available; export will verify it."
                : "Resource copied into the export folder; export will verify it.",
            .severity = notification_severity_t::success};
}
} // namespace

runtime::resource_copy_t::resource_copy_t(wormedit::task_scheduler_t& scheduler,
                                          wormedit::notification_sink_t notifications)
    : notifications_(std::move(notifications)),
      job_(scheduler, 1, "Resource copy could not start.",
           "scheduler outstanding-task capacity exceeded", "Resource copy returned no result.",
           wormedit::async_job_destruction_policy_t::release),
      save_job_(scheduler, 1, "Project save could not start.",
                "scheduler outstanding-task capacity exceeded", "Project save returned no result.",
                async_job_destruction_policy_t::release) {}

static auto save_project_files(const project_save_request_t& request, std::stop_token stop)
    -> project_save_job_t::work_outcome_t {
    return create_project_save(request, stop);
}

auto runtime::resource_copy_t::start_project_save(const song_document_t& document,
    const std::filesystem::path& source_base, const std::filesystem::path& destination)
    -> async_job_start_outcome_t {
    if (is_busy())
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request,
            "Wait for the current resource copy or save to finish."});
    return save_job_.request([&] {
        return project_save_request_t{.document = document, .source_base = source_base,
                                       .destination = destination};
    }, document_stamp_t::from(document), save_project_files);
}

auto runtime::resource_copy_t::poll_project_save() -> std::optional<project_save_job_t::completion_t> {
    return save_job_.poll();
}

auto runtime::resource_copy_t::copy_file(const resource_copy_request_t& request,
                                         std::stop_token stop)
    -> resource_copy_job_t::work_outcome_t {
    using namespace wormedit;
    auto copied =
        request.target.export_copy
            ? create_export_asset_copy({.project_directory = request.project_directory,
                                        .source_path = request.target.source_path,
                                        .relative_output_path = request.target.output_path,
                                        .asset = request.target.asset,
                                        .folder = request.target.export_folder},
                                       stop)
            : create_project_asset_copy({.project_directory = request.project_directory,
                                         .source_path = request.target.source_path,
                                         .asset = request.target.asset,
                                         .relative_directory = request.relative_directory},
                                        stop);
    return resource_copy_job_t::work_outcome_t{std::in_place, std::move(copied)};
}

auto runtime::resource_copy_t::start(resource_copy_request_t request,
                                     resource_copy_job_t::work_function_t work)
    -> wormedit::async_job_start_outcome_t {
    using namespace wormedit;
    if (is_busy())
        return std::unexpected(error_t<failure_code_t>{
            failure_code_t::invalid_request,
            "Wait for the current resource copy, import, or export to finish."});
    const auto source = request.target.export_copy ? notification_source_t::export_
                                                   : notification_source_t::import_;
    const auto exporting = request.target.export_copy;
    auto started = job_.request([&request] { return std::move(request); }, request.target, work);
    if (started)
        notifications_.post(notification_severity_t::info, source,
                            exporting ? "Export copy started in the background."
                                      : "Resource copy started in the background.");
    return started;
}

auto runtime::resource_copy_t::poll(wormedit::document_history_t& history,
                                  wormedit::workspace_controller_t& workspace)
    -> std::optional<std::string> {
    using namespace wormedit;
    const auto completed = job_.poll();
    if (!completed)
        return std::nullopt;
    const auto& request =
        completed->has_value() ? completed->value().identity : completed->error().identity;
    const auto source = request.export_copy ? notification_source_t::export_
                                            : notification_source_t::import_;
    const auto finish = [&](std::string message, notification_severity_t severity,
                            bool publish = true,
                            std::optional<notification_source_t> source_override = {})
        -> std::optional<std::string> {
        if (publish && !message.empty())
            notifications_.post(severity, source_override.value_or(source), message);
        return message;
    };
    auto feedback = copy_task_failure(*completed);
    if (!feedback)
        feedback =
            complete_resource_copy(request, **completed->value().payload, history, workspace);
    return finish(std::move(feedback->message), feedback->severity, feedback->publish,
                  feedback->source);
}

void runtime::resource_copy_t::cancel() {
    job_.cancel();
    save_job_.cancel();
}

runtime::output_group_export_t::output_group_export_t(wormedit::notification_sink_t notifications)
    : notifications_(std::move(notifications)),
      job_(scheduler_, 1, "Output export could not start.", "Output export capacity exceeded.",
           "Output group export returned no result.") {}

auto runtime::output_group_export_t::run(const std::shared_ptr<submission_t>& submission,
    std::stop_token stop) -> job_t::work_outcome_t {
    submission->receipt.emplace(submission->work(submission->request, stop));
    return std::monostate{};
}

runtime::output_group_export_t::~output_group_export_t() noexcept {
    try {
        shutdown();
    } catch (...) {
    }
}

auto runtime::output_group_export_t::start(const song_document_t& document,
    output_group_export_plan_t plan, std::filesystem::path asset_base,
    work_function_t work) -> start_outcome_t {
    if (is_busy() || confirmation_)
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request,
            "Wait for the current resource copy, import, or export to finish."});
    auto submission = std::make_shared<submission_t>(submission_t{
        .request = {.document = document, .plan = std::move(plan), .asset_base = std::move(asset_base),
                    .progress = std::make_shared<job_progress_t>()},
        .work = work});
    const auto started = job_.request([&] { return submission; }, document_stamp_t::from(document), run);
    if (!started) return std::unexpected(started.error());
    pending_ = std::move(submission);
    notifications_.post(notification_severity_t::info, notification_source_t::export_,
                        "Export target preparation started in the background.");
    return {};
}

// One path per line, as many as a dialog can show.
static auto path_lines(std::span<const std::filesystem::path> paths) -> std::string {
    static constexpr std::size_t maximum_lines = 12;
    std::string lines;
    for (const auto& path : paths.first(std::min(paths.size(), maximum_lines))) lines += path.generic_string() + "\n";
    if (paths.size() > maximum_lines) lines += "and " + std::to_string(paths.size() - maximum_lines) + " more\n";
    return lines;
}

auto runtime::output_group_export_t::poll(const wormedit::document_history_t& history)
    -> std::optional<std::string> {
    const auto completed = job_.poll();
    if (!completed) return std::nullopt;

    auto submission = std::exchange(pending_, {});
    const auto* exported = submission->receipt ? &*submission->receipt : nullptr;
    if (!exported) {
        const auto cause = *completed
            ? error_t<failure_code_t>{failure_code_t::task_failed, "Output group export returned no result."}
            : completed->error().cause;
        const auto severity = cause.code == failure_code_t::cancelled
            ? notification_severity_t::info : notification_severity_t::error;
        notifications_.post(severity, notification_source_t::export_, cause.message);
        return cause.message;
    }
    const auto identity = *completed ? completed->value().identity : completed->error().identity;
    const auto exported_song = identity.project;
    const auto exported_revision = identity.revision;
    auto status = exported->message;
    auto severity = exported->severity;
    if (exported->confirmation_required) {
        confirmation_ = confirmation_t{.request = std::move(submission->request),
                                       .message = exported->message,
                                       .detail = exported->detail,
                                       .leftover_charts = exported->leftover_charts,
                                       .leftover_text = path_lines(exported->leftover_charts),
                                       .work = submission->work};
        return exported->message;
    }
    if (exported->published &&
        (history.document.id != exported_song || history.document.revision != exported_revision)) {
        status += " The editor session changed after this export started.";
        severity = wormedit::notification_severity_t::warning;
    }
    if (!status.empty())
        notifications_.post({.severity = severity,
                             .source = wormedit::notification_source_t::export_,
                             .message = status,
                             .detail = exported->detail,
                             .target = current_export_target(exported, history, exported_song, exported_revision)});
    return status;
}

auto runtime::output_group_export_t::confirm(const document_history_t& history, bool deletes_leftover_charts)
    -> start_outcome_t {
    if (!confirmation_)
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request,
                                                       "No export confirmation is pending."});
    if (document_stamp_t::from(confirmation_->request.document) !=
        document_stamp_t::from(history.document)) {
        confirmation_.reset();
        return std::unexpected(
            error_t<failure_code_t>{failure_code_t::stale_generation,
                                    "The project changed; export confirmation was cancelled."});
    }
    auto request = std::move(confirmation_->request);
    const auto work = confirmation_->work;
    auto leftovers = std::move(confirmation_->leftover_charts);
    confirmation_.reset();
    if (!deletes_leftover_charts) leftovers.clear();
    request.plan.answer(std::move(leftovers));
    return start(request.document, std::move(request.plan), std::move(request.asset_base), work);
}

void runtime::output_group_export_t::cancel_confirmation() {
    confirmation_.reset();
}

void runtime::output_group_export_t::cancel() {
    job_.cancel(async_job_cancel_policy_t::retain_completion);
}

auto runtime::output_group_export_t::view() const -> ui::file_job_view_t {
    if (!pending_) return {};
    const auto& progress = *pending_->request.progress;
    return {.active = is_busy(), .cancelling = job_.is_cancel_requested(),
            .completed = progress.completed.load(), .total = progress.total.load(),
            .label = progress.phase.load() == job_phase_t::publishing
                         ? "Publishing artifacts" : "Converting and checking artifacts"};
}

auto runtime::output_group_export_t::confirmation_view() const
    -> output_export_confirmation_view_t {
    if (!confirmation_)
        return {};
    return {.required = true,
            .project_id = confirmation_->request.document.id.value,
            .document_revision = confirmation_->request.document.revision,
            .message = confirmation_->message,
            .detail = confirmation_->detail,
            .leftover_charts = confirmation_->leftover_text};
}

void runtime::output_group_export_t::shutdown() {
    cancel();
    scheduler_.shutdown();
    job_.shutdown();
    pending_.reset();
    confirmation_.reset();
}

} // namespace wormedit::sys
