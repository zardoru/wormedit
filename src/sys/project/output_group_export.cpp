#include "sys/project/output_group_export.h"
#include <wormedit/core/catalogs.h>
#include <wormedit/core/resource_file_copy.h>
#include <wormedit/formats/conversion_publication.h>
#include <wormedit/formats/slice_spans.h>
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/formats/audio_part_files.h>
#include <wormedit/formats/export_cut_audio.h>
#endif
#if defined(WORMEDIT_HAS_LUA)
#include "scripting/lua_curve.h"
#endif
#include <wormedit/core/sound_export.h>
#include <algorithm>
#include <set>
#include <utility>

namespace wormedit::sys {
namespace {
auto export_target(const output_group_export_plan_t& plan) -> output_group_export_target_t {
    return {.group = plan.group, .request = plan.request, .existing_files = plan.existing_files};
}

auto single_target_plan(output_group_export_target_t target) -> output_group_export_plan_t {
    return {.group = std::move(target.group),
            .request = std::move(target.request),
            .existing_files = target.existing_files};
}

// osu! and StepMania charts name one audio file.
auto has_single_music(const output_group_export_request_t& input) -> bool {
    const auto family = input.plan.group.family;
    if (family != format_family_t::osu_mania && family != format_family_t::stepmania) return true;
    return std::ranges::count_if(input.document.resources, [](const resource_entry_t& resource) {
        return std::ranges::find(resource.roles, resource_role_t::music) != resource.roles.end();
    }) <= 1;
}

auto prepare_output_assets(const output_group_export_request_t& input,
                           conversion_request_t& request, std::stop_token stop)
    -> result_t<std::vector<project_asset_copy_request_t>, std::string> {
    // Another output folder starts without copies that the charts could use.
    auto discovered = input.output_base.empty()
        ? discover_staged_export_assets(input.document, input.plan.group, input.asset_base, stop)
        : staged_asset_discovery_outcome_t{};
    if (!discovered) return std::unexpected(std::move(discovered.error()));
    if (!has_single_music(input)) return std::unexpected("The output has more than one music resource.");
    request.staged_assets = std::move(*discovered);
    // Every chart format copies the sounds and images its charts reference (osu! hitsounds
    // and StepMania keysounds included), not only the music.
    auto pending = input.plan.group.family == format_family_t::native_project
                       ? result_t<std::vector<project_asset_copy_request_t>, std::string>{}
                       : plan_pending_export_assets(input.document, input.plan.group,
                                                    input.asset_base, request.staged_assets);
    if (!pending) return std::unexpected(pending.error());
    std::erase_if(*pending, [&](const auto& copy) {
        return std::ranges::any_of(request.staged_assets, [&](const auto& staged) {
            return staged.asset == copy.asset;
        });
    });
    for (const auto& copy : *pending)
        request.staged_assets.push_back({copy.asset,
            export_asset_folder(input.document, input.plan.group, copy.asset) / copy.destination_filename()});
    return pending;
}

void report_output_conversion_losses(const wormedit::conversion_result_t& converted,
                                     output_group_export_task_result_t& completed) {
    if (!completed.published)
        return;
    std::size_t count{};
    const wormedit::conversion_diagnostic_t* first{};
    for (const auto& diagnostic : converted.diagnostics) {
        if (!diagnostic.loss)
            continue;
        ++count;
        if (!first)
            first = &diagnostic;
        if (completed.detail.size() >= wormedit::notification_detail_max_bytes)
            continue;
        std::string detail = diagnostic.chart
                                 ? "Chart " + std::to_string(diagnostic.chart->value) + ": "
                                 : std::string{};
        if (!diagnostic.path.empty())
            detail += diagnostic.path + ": ";
        detail += diagnostic.message + "\n";
        completed.detail += detail;
        wormedit::truncate_notification_text(completed.detail,
                                             wormedit::notification_detail_max_bytes);
    }
    if (!first)
        return;
    completed.message = "Output target published with " + std::to_string(count) +
                        (count == 1 ? " conversion loss: " : " conversion losses: ") +
                        first->message;
    wormedit::truncate_notification_text(completed.message,
                                         wormedit::notification_message_max_bytes);
    completed.severity = wormedit::notification_severity_t::warning;
}

void complete_output_publication(const wormedit::conversion_publication_outcome_t& published,
                                 const wormedit::conversion_result_t& converted,
                                 std::stop_token stop, output_group_export_task_result_t& completed) {
    using namespace wormedit;
    const auto& [errors, warnings] = published.diagnostics;
    completed.published = published.value.published;
    completed.message = completed.published ? "Output target published from the selected revision."
                        : errors.empty()    ? "Output target publication failed."
                                            : errors.front().message;
    completed.severity = !completed.published && stop.stop_requested() ? notification_severity_t::info
                         : !completed.published ? notification_severity_t::error
                         : !warnings.empty()    ? notification_severity_t::warning
                                                : notification_severity_t::success;
    if (!completed.published && stop.stop_requested())
        completed.message = "Export cancelled before publication.";
    if (completed.published && !warnings.empty())
        completed.message += " " + warnings.front().message;
    if (completed.published) {
        for (const auto& warning : warnings)
            completed.detail += warning.message + "\n";
        report_output_conversion_losses(converted, completed);
    }
}

auto validate_generated_asset_sources(const output_group_export_request_t& input,
                                      const conversion_result_t& converted) -> std::optional<std::string> {
    for (const auto& copy : converted.asset_copies) {
        const auto* audio = input.document.find_audio_asset(copy.asset);
        const auto visual = std::ranges::find(input.document.visual_assets, copy.asset, &visual_asset_t::id);
        if (!audio && visual == input.document.visual_assets.end())
            return "Generated export copy has no source asset.";
        const auto& source = audio ? audio->source_path : visual->source_path;
        const auto path = source.is_absolute() ? source : input.asset_base / source;
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error) || error)
            return "Export source is unavailable: " + path.string();
    }
    return std::nullopt;
}

auto existing_publication_files(const std::filesystem::path& project_directory,
                                const conversion_publication_plan_payload_t& publication)
    -> result_t<std::vector<std::filesystem::path>, std::string> {
    std::vector<std::filesystem::path> conflicts;
    const auto inspect = [&](const std::filesystem::path& relative) -> std::optional<std::string> {
        std::error_code error;
        const bool exists = std::filesystem::exists(project_directory / relative, error);
        if (error)
            return "Could not inspect output destination.";
        if (exists)
            conflicts.push_back(relative);
        return std::nullopt;
    };
    for (const auto& file : publication.files)
        if (auto error = inspect(file.project_relative_path))
            return std::unexpected(*error);
    for (const auto& file : publication.generated_files)
        if (auto error = inspect(file))
            return std::unexpected(*error);
    return conflicts;
}

auto file_size_or_zero(const std::filesystem::path& path) -> std::uintmax_t {
    std::error_code error;
    const auto bytes = std::filesystem::file_size(path, error);
    return error ? 0 : bytes;
}

auto generated_file_bytes(const output_group_export_request_t& input,
                          const conversion_result_t& converted,
                          const std::filesystem::path& relative) -> std::uintmax_t {
    const auto name = relative.filename();
    for (const auto& plan : converted.cut_audio_plans)
        if (plan.filename == name) {
            if (plan.encoding.codec == export_audio_codec_t::wav) return 56 + plan.output_frames * 2 * sizeof(float);
            const auto bits = plan.encoding.codec == export_audio_codec_t::mp3
                ? plan.encoding.mp3_bitrate_kbps * 1000 : 192'000U;
            return plan.output_frames * bits / export_cut_render_sample_rate / 8;
        }
    for (const auto& plan : converted.slice_plans)
        for (const auto& span : plan.value.spans)
            if (span.filename == name)
                return 56 + (span.end_frame - span.begin_frame) * 2 * sizeof(float);
    if (std::ranges::find(converted.silent_files, name) != converted.silent_files.end())
        return 56 + 2 * sizeof(float);
    const auto copied = std::ranges::find(converted.asset_copies, name,
                                          &conversion_asset_copy_t::relative_path);
    if (copied == converted.asset_copies.end()) return 0;
    const auto* audio = input.document.find_audio_asset(copied->asset);
    const auto visual = std::ranges::find(input.document.visual_assets, copied->asset,
                                          &visual_asset_t::id);
    const auto source = audio ? audio->source_path
                              : visual == input.document.visual_assets.end()
                                    ? std::filesystem::path{}
                                    : visual->source_path;
    return file_size_or_zero(source.is_absolute() ? source : input.asset_base / source);
}

void build_file_plan(const output_group_export_request_t& input,
                     output_group_export_preparation_t& prepared) {
    const auto exists = [&](const std::filesystem::path& path) {
        return std::ranges::find(prepared.conflicts, path) != prepared.conflicts.end();
    };
    prepared.files.reserve(prepared.publication.files.size() +
                           prepared.publication.generated_files.size() +
                           prepared.publication.assets.size());
    for (const auto& file : prepared.publication.files) {
        prepared.files.push_back(
            {.path = file.project_relative_path,
             .action = exists(file.project_relative_path)
                           ? output_group_export_file_action_t::replace
                           : output_group_export_file_action_t::new_file,
             .bytes = prepared.converted.outputs[file.output_index].bytes.size()});
    }
    for (const auto& file : prepared.publication.generated_files) {
        const auto copied = std::ranges::find(prepared.converted.asset_copies, file.filename(),
                                              &conversion_asset_copy_t::relative_path) !=
                            prepared.converted.asset_copies.end();
        prepared.files.push_back(
            {.path = file,
             .action = exists(file) ? output_group_export_file_action_t::replace
                                    : copied ? output_group_export_file_action_t::copy
                                             : output_group_export_file_action_t::new_file,
             .bytes = generated_file_bytes(input, prepared.converted, file)});
    }
    for (const auto& asset : prepared.publication.assets) {
        const auto pending = std::ranges::find(
            prepared.pending_assets, asset.asset, &project_asset_copy_request_t::asset);
        const auto copied = pending != prepared.pending_assets.end();
        const auto source = copied
                                ? (pending->source_path.is_absolute()
                                       ? pending->source_path
                                       : input.asset_base / pending->source_path)
                                : input.target_base() / asset.project_relative_path;
        prepared.files.push_back(
            {.path = asset.project_relative_path,
             .action = copied ? output_group_export_file_action_t::copy
                              : output_group_export_file_action_t::reuse,
             .bytes = file_size_or_zero(source)});
    }
}

// For the policies that do not ask.
void report_leftover_charts(const std::vector<std::filesystem::path>& charts,
                            output_group_export_task_result_t& completed) {
    if (charts.empty()) return;
    completed.message += charts.size() == 1
        ? " Another chart is still in the export folder: " + charts.front().generic_string()
        : " " + std::to_string(charts.size()) + " other charts are still in the export folder.";
    truncate_notification_text(completed.message, notification_message_max_bytes);
    for (const auto& chart : charts) completed.detail += "Still in the folder: " + chart.generic_string() + "\n";
    truncate_notification_text(completed.detail, notification_detail_max_bytes);
}

auto publish_prepared_output(const output_group_export_request_t& input,
                             const output_group_export_preparation_t& prepared,
                             std::stop_token stop) -> output_group_export_task_result_t {
    conversion_publication_options_t publication;
    publication.stop = stop;
    publication.progress = input.progress.get();
    publication.pending_assets = prepared.pending_assets;
    publication.groups = input.document.output_groups;
    if (input.plan.deleted_charts) publication.deleted_charts = prepared.leftover_charts;
    publication.replaces_changed_files = input.plan.deleted_charts.has_value();
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (is_conversion_needs_slice_spans(input.document, prepared.request) || !prepared.converted.cut_audio_plans.empty() ||
        !prepared.converted.asset_copies.empty()) {
        publication.stage_generated_files = [&](const auto& staging) {
            return render_conversion_slice_plans(input.document, prepared.converted,
                                                 {input.asset_base, staging, stop});
        };
    }
#endif
    const auto published =
        create_conversion_group(input.target_base(), input.plan.group, prepared.request,
                                        prepared.converted, std::move(publication));
    output_group_export_task_result_t completed;
    complete_output_publication(published, prepared.converted, stop, completed);
    if (completed.published && !input.plan.deleted_charts) report_leftover_charts(prepared.leftover_charts, completed);
    return completed;
}

struct prepared_output_batch_t {
    std::vector<output_group_export_preparation_t> preparations;

    // Leaves each leftover with one target, and none that another target of the batch writes.
    void settle_leftovers(const std::optional<std::vector<std::filesystem::path>>& deleted) {
        std::set<std::filesystem::path> settled;
        for (const auto& preparation : preparations)
            for (const auto& file : preparation.publication.files) settled.insert(file.project_relative_path);
        for (auto& preparation : preparations)
            std::erase_if(preparation.leftover_charts, [&](const auto& chart) {
                return !settled.insert(chart).second || (deleted && !std::ranges::contains(*deleted, chart));
            });
    }
};

// The songs the targets are written from. A project keeps everything. Charts leave out the sounds that
// are not exported and get one file per slice; the files exist as long as this value.
class export_input_t {
  public:
    [[nodiscard]] static auto from(const output_group_export_request_t& input,
                                   std::span<const output_group_export_target_t> targets, std::stop_token stop)
        -> result_t<export_input_t, std::string> {
        export_input_t result{input};
        const bool writes_charts = std::ranges::any_of(targets, [](const auto& target) {
            return target.group.family != format_family_t::native_project;
        });
        if (!writes_charts) return result;
        auto song = song_for_export(input.document);
        if (!song) return std::unexpected(std::move(song.error()));
        const bool has_slices = std::ranges::any_of(song->audio_assets, [](const auto& asset) {
            return asset.part.has_value();
        });
        if (!has_slices) {
            result.charts_ = std::make_shared<const song_document_t>(std::move(*song));
            return result;
        }
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        std::error_code error;
        const auto temporary = std::filesystem::temp_directory_path(error);
        if (error) return std::unexpected("There is no temporary folder for the slices: " + error.message());
        auto files = song_with_part_files_t::from(std::move(*song),
            {.source_directory = input.asset_base, .parent = temporary, .stop = std::move(stop)});
        if (!files) return std::unexpected(std::move(files.error()));
        const auto owner = std::make_shared<const song_with_part_files_t>(std::move(*files));
        result.charts_ = {owner, &owner->document()};
        return result;
#else
        static_cast<void>(stop);
        return std::unexpected("Exporting slices requires the audio decoder build.");
#endif
    }

    [[nodiscard]] auto request_for(output_group_export_target_t target) const -> output_group_export_request_t {
        auto request = original_;
        if (charts_ && target.group.family != format_family_t::native_project) request.document = *charts_;
        request.plan = single_target_plan(std::move(target));
        request.plan.deleted_charts = original_.plan.deleted_charts;
        return request;
    }

  private:
    explicit export_input_t(const output_group_export_request_t& original) : original_(original) {}

    const output_group_export_request_t& original_;
    // Keeps the files of the slices alive.
    std::shared_ptr<const song_document_t> charts_;
};

// What the user has to decide before anything is written. A target that always replaces asks only about files that
// something else changed.
auto prepared_output_question(const prepared_output_batch_t& batch, std::span<const output_group_export_target_t> targets)
    -> std::optional<output_group_export_task_result_t> {
    std::string replaced;
    std::vector<std::filesystem::path> leftovers;
    for (std::size_t index = 0; index < targets.size(); ++index) {
        const auto& prepared = batch.preparations[index];
        const bool asks = targets[index].existing_files == existing_files_policy_t::ask;
        for (const auto& path : prepared.conflicts) {
            const bool is_changed = std::ranges::contains(prepared.changed_files, path);
            if (asks || is_changed)
                replaced += targets[index].group.name + ": " + path.generic_string() +
                            (is_changed ? " (changed since the last export)\n" : "\n");
        }
        if (asks) leftovers.insert(leftovers.end(), prepared.leftover_charts.begin(), prepared.leftover_charts.end());
    }
    if (replaced.empty() && leftovers.empty()) return std::nullopt;
    return output_group_export_task_result_t{
        .confirmation_required = true,
        .message = replaced.empty() ? "Other charts in the export folder" : "Replace existing files?",
        .severity = notification_severity_t::warning,
        .detail = std::move(replaced),
        .leftover_charts = std::move(leftovers)};
}

auto prepare_output(const output_group_export_request_t& input, std::stop_token stop)
    -> result_t<output_group_export_preparation_t, std::string>;

auto prepare_output_targets(const export_input_t& input,
                            std::span<const output_group_export_target_t> targets,
                            std::stop_token stop)
    -> result_t<prepared_output_batch_t, output_group_export_task_result_t> {
    prepared_output_batch_t batch;
    batch.preparations.reserve(targets.size());
    for (const auto& target : targets) {
        auto prepared = prepare_output(input.request_for(target), stop);
        const auto prefix = target.group.name.empty() ? std::string{} : target.group.name + ": ";
        if (!prepared)
            return std::unexpected(output_group_export_task_result_t{
                .message = prefix + prepared.error(),
                .severity = stop.stop_requested() ? notification_severity_t::info
                                                  : notification_severity_t::error});
        if (!prepared->blocking_error.empty())
            return std::unexpected(
                output_group_export_task_result_t{.message = prefix + prepared->blocking_error,
                    .target = prepared->blocking_target});
        if (!prepared->conflicts.empty() &&
            target.existing_files == existing_files_policy_t::keep)
            return std::unexpected(output_group_export_task_result_t{
                .message = prefix + "Existing files are kept by this export target."});
        batch.preparations.push_back(std::move(*prepared));
    }
    return batch;
}

} // namespace

auto output_group_export_plan_t::from_all(const song_document_t& document,
                                          std::span<const output_group_t> groups)
    -> std::optional<output_group_export_plan_t> {
    if (groups.empty())
        return std::nullopt;
    auto plan = from(document, groups.front());
    plan.additional_targets.reserve(groups.size() - 1);
    for (const auto& group : groups.subspan(1)) {
        auto target = from(document, group);
        plan.additional_targets.push_back(export_target(target));
    }
    return plan;
}

void output_group_export_plan_t::answer(std::vector<std::filesystem::path> deleted) {
    deleted_charts = std::move(deleted);
    if (existing_files == existing_files_policy_t::ask) {
        existing_files = existing_files_policy_t::replace;
        request.overwrite = true;
    }
    for (auto& target : additional_targets) {
        if (target.existing_files != existing_files_policy_t::ask)
            continue;
        target.existing_files = existing_files_policy_t::replace;
        target.request.overwrite = true;
    }
}

void output_group_export_preparation_t::discard_replaced_music_sources() {
    const auto replaced = [&](asset_id_t asset) {
        return std::ranges::any_of(converted.cut_audio_plans, [&](const export_cut_audio_plan_t& plan) {
            return plan.asset == asset && !plan.retain_source;
        });
    };
    std::erase_if(pending_assets, [&](const project_asset_copy_request_t& copy) { return replaced(copy.asset); });
    std::erase_if(request.staged_assets, [&](const conversion_request_t::staged_asset_t& staged) {
        return replaced(staged.asset);
    });
}

auto output_group_export_preparation_t::from(const output_group_export_request_t& input,
                                             std::stop_token stop)
    -> result_t<output_group_export_preparation_t, std::string> {
    const auto target = export_target(input.plan);
    const auto source = export_input_t::from(input, std::span{&target, 1}, stop);
    if (!source) return std::unexpected(source.error());
    return prepare_output(source->request_for(target), stop);
}

namespace {
auto prepare_output(const output_group_export_request_t& input, std::stop_token stop)
    -> result_t<output_group_export_preparation_t, std::string> {
    if (stop.stop_requested()) return std::unexpected("Export cancelled before conversion.");
    if (input.plan.group.charts.empty()) return std::unexpected("Add at least one chart before exporting.");
    output_group_export_preparation_t prepared{.request = input.plan.request};
    if (is_conversion_needs_slice_spans(input.document, prepared.request)) {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        if (auto error = prepare_conversion_slice_sources(input.document, prepared.request, input.asset_base, stop))
            return std::unexpected(*error);
#else
        return std::unexpected("BMSON sliced-audio conversion requires the audio decoder build.");
#endif
    } else if (!prepared.request.bms_chart_only) {
        auto pending = prepare_output_assets(input, prepared.request, stop);
        if (!pending) return std::unexpected(pending.error());
        prepared.pending_assets = std::move(*pending);
    }
#if defined(WORMEDIT_HAS_LUA)
    // Each conversion owns a fresh session scope; no preview VM or cache is reused.
    scripting::lua_curve_backend_t scripts{{.cancellation = stop}};
    sv_recipe_evaluation_scope_t script_scope{scripts};
#endif
    if (!input.document.export_cuts.empty()) {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
        auto sources = prepare_export_cut_sources(input.document, input.asset_base, stop);
        if (!sources.ok()) return std::unexpected(sources.diagnostics.front().message);
        prepared.request.export_cut_sources = std::move(sources.value);
#else
        if (!input.document.audio_assets.empty())
            return std::unexpected("Export cuts with audio assets require the audio decoder build.");
#endif
    }
    prepared.converted = convert_document(input.document, prepared.request, {},
                                          {.stop = stop, .progress = input.progress.get()});
    if (!prepared.converted) {
        const auto error = std::ranges::find(prepared.converted.diagnostics,
            diagnostic_severity_t::error, &conversion_diagnostic_t::severity);
        prepared.blocking_error = error == prepared.converted.diagnostics.end()
                                      ? "Output conversion failed." : error->message;
        if (error != prepared.converted.diagnostics.end() && error->object)
            prepared.blocking_target = *error->object;
        return prepared;
    }
    prepared.discard_replaced_music_sources();
    if (stop.stop_requested()) return std::unexpected("Export cancelled before publication.");
    if (auto error = validate_generated_asset_sources(input, prepared.converted))
        return std::unexpected(*error);
    auto planning_request = prepared.request;
    planning_request.overwrite = true;
    auto publication = conversion_publication_plan_payload_t::from(
        input.target_base(), input.plan.group, planning_request, prepared.converted,
        prepared.pending_assets);
    if (!publication) return std::unexpected(std::move(publication.error()));
    prepared.publication = std::move(*publication);
    prepared.leftover_charts = find_leftover_charts(input.target_base(), input.plan.group, prepared.publication,
                                                    input.document.output_groups);
    auto conflicts = existing_publication_files(input.target_base(), prepared.publication);
    if (!conflicts)
        return std::unexpected(conflicts.error());
    prepared.conflicts = std::move(*conflicts);
    prepared.changed_files = find_changed_files(input.target_base(), input.plan.group, prepared.publication);
    build_file_plan(input, prepared);
    return prepared;
}
} // namespace

auto run_output_group_export(const output_group_export_request_t& input, std::stop_token stop)
    -> output_group_export_task_result_t {
    std::vector<output_group_export_target_t> targets{export_target(input.plan)};
    targets.insert(targets.end(), input.plan.additional_targets.begin(),
                   input.plan.additional_targets.end());
    const auto source = export_input_t::from(input, targets, stop);
    if (!source)
        return {.message = source.error(), .severity = stop.stop_requested() ? notification_severity_t::info
                                                                             : notification_severity_t::error};
    auto prepared = prepare_output_targets(*source, targets, stop);
    if (!prepared) return std::move(prepared.error());
    prepared->settle_leftovers(input.plan.deleted_charts);
    if (!input.plan.deleted_charts)
        if (auto question = prepared_output_question(*prepared, targets)) return std::move(*question);
    output_group_export_task_result_t completed{
        .published = true,
        .message = targets.size() == 1
                       ? "Output target published from the selected revision."
                       : std::to_string(targets.size()) + " output targets published.",
        .severity = notification_severity_t::success};
    for (std::size_t index = 0; index < targets.size(); ++index) {
        auto result = publish_prepared_output(source->request_for(targets[index]), prepared->preparations[index], stop);
        if (!result.published) {
            result.message = targets[index].group.name + ": " + result.message;
            result.published = index != 0;
            return result;
        }
        if (targets.size() == 1)
            return result;
        if (result.severity == notification_severity_t::warning)
            completed.severity = notification_severity_t::warning;
        completed.detail += targets[index].group.name + ": " + result.message + "\n";
        if (!result.detail.empty())
            completed.detail += result.detail;
    }
    return completed;
}

} // namespace wormedit::sys
