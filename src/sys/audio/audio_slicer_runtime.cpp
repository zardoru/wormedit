#include "sys/audio/audio_slicer_runtime.h"
#include "sys/commands/document_edit_feedback.h"
#include "ui/frontend/audio_slices_view.h"
#include <wormedit/core/numeric_text.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/sound_groups.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/audio/slice_render.h>
#endif

namespace wormedit::sys {
namespace {
// Far more cuts than one import can hold: silence, repeats and held notes usually remove most.
constexpr std::size_t maximum_slicer_cuts = 20'000;

auto finish_plan(audio_slicer_outcome_t outcome) -> result_t<audio_slice_plan_t, std::string> {
    if (outcome.ok()) return std::move(outcome.value);
    if (outcome.diagnostics.front().code == audio_slicer_error_code_t::capacity_exceeded)
        return std::unexpected("Too many cuts. Use a coarser grid.");
    return std::unexpected(outcome.diagnostics.front().message);
}

auto plan_on_chart(const ui::audio_slicer_settings_t& settings, const chart_document_t& chart,
    std::uint32_t rate, std::uint64_t frames) -> result_t<audio_slice_plan_t, std::string> {
    const auto measures = measure_index_t::from(chart);
    const auto timing = timing_index_t::from(chart);
    if (!measures || !timing.value) return std::unexpected("The chart's timing has errors. Fix them or type a tempo.");
    return finish_plan(audio_slice_plan_t::from(chart_slicer_request_t{
        .measures = *measures, .timing = *timing.value, .division = settings.division,
        .sample_rate = rate, .source_frames = frames, .maximum_slices = maximum_slicer_cuts}));
}

auto count_text(std::size_t count, std::string_view one, std::string_view many) -> std::string {
    return std::to_string(count).append(" ").append(count == 1 ? one : many);
}

auto silence_text(double seconds) -> std::string {
    std::array<char, 64> text{};
    std::snprintf(text.data(), text.size(), " · %.1f s of silence skipped", seconds);
    return text.data();
}
} // namespace

auto build_audio_slicer_plan(const ui::audio_slicer_settings_t& settings, const chart_document_t* chart,
    std::uint32_t rate, std::uint64_t frames) -> result_t<audio_slice_plan_t, std::string> {
    if (settings.tempo == ui::audio_slicer_tempo_t::chart) {
        if (!chart) return std::unexpected("Select a difficulty, or type a tempo.");
        return plan_on_chart(settings, *chart, rate, frames);
    }
    constexpr std::int64_t maximum_bpm_numerator = std::int64_t{1} << 40;
    const auto bpm = parse_exact_decimal(settings.bpm);
    const auto offset = parse_exact_decimal(settings.offset);
    if (!bpm || bpm->numerator <= 0 || bpm->numerator > maximum_bpm_numerator)
        return std::unexpected("Enter a positive BPM.");
    if (!offset) return std::unexpected("Enter the offset in seconds.");
    // BPM counts quarter notes and the division counts cuts per whole note.
    return finish_plan(audio_slice_plan_t::from(::wormedit::audio_slicer_request_t{
        .beats_per_minute = {static_cast<std::uint64_t>(bpm->numerator) * settings.division, bpm->denominator * 4},
        .division = 1, .offset_seconds = *offset, .sample_rate = rate,
        .source_frames = frames, .maximum_slices = maximum_slicer_cuts}));
}
audio_slicer_files_t::~audio_slicer_files_t() {
    if (retained || directory.empty()) return;
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
}
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
namespace {
// <audio folder>/<sound>-slices, then -slices-2 and so on.
auto create_slice_directory(const sys::audio_slicer_request_t& request)
    -> result_t<std::filesystem::path, error_t<failure_code_t>> {
    const auto parent = request.project_directory / request.relative_directory;
    std::error_code error;
    std::filesystem::create_directories(parent, error);
    if (error) return std::unexpected(error_t<failure_code_t>{failure_code_t::io_failed, error.message()});
    const auto name = request.source.stem().string() + "-slices";
    for (int attempt = 1; attempt < 1'000; ++attempt) {
        const auto directory = parent / (attempt == 1 ? name : name + "-" + std::to_string(attempt));
        if (std::filesystem::create_directory(directory, error)) return directory;
        if (error) return std::unexpected(error_t<failure_code_t>{failure_code_t::io_failed, error.message()});
    }
    return std::unexpected(error_t<failure_code_t>{failure_code_t::conflict, "Cannot create a unique slice directory."});
}

auto content_options(const auto& settings, std::stop_token stop) -> audio::slice_content_options_t {
    return {.skip_silence = settings.skip_silence, .reuse_repeats = settings.reuse_repeats,
            .join_held = settings.join_held, .stop = std::move(stop)};
}

auto check_content(const audio::slice_content_t& content) -> std::string {
    if (content.sounds.empty()) return "The sound is silent.";
    if (content.sounds.size() > maximum_bulk_sound_import)
        return std::to_string(content.sounds.size()) + " sounds, and one slicing makes at most " +
               std::to_string(maximum_bulk_sound_import) + ". Use a coarser grid.";
    return {};
}

auto build_import(const sys::audio_slicer_request_t& request, const audio::slice_content_t& content,
    std::span<const std::filesystem::path> files) -> bulk_sound_import_action_t {
    bulk_sound_import_action_t action{.chart = request.chart};
    for (std::size_t index = 0; index < files.size(); ++index) {
        const auto& file = files[index];
        const auto& range = content.sounds[index];
        action.entries.push_back({.asset = {.source_path = file,
            .project_path = file.lexically_relative(request.project_directory),
            .role = resource_role_t::sample, .name = file.stem().string(),
            .allocate_bms_identifier = request.allocate_bms_ids,
            .audio_stream = audio_stream_info_t{.sample_rate = audio::output_sample_rate,
                .channels = 2, .frame_count = range.end_frame - range.begin_frame, .seekable = true}},
            .kind = sound_kind_t::keysound});
    }
    if (request.cut_rows.empty()) return action;
    for (const auto& event : content.events) {
        const auto cut = std::ranges::lower_bound(request.cuts, event.range.begin_frame, {},
                                                  &audio_slice_range_t::begin_frame);
        action.bgm_events.push_back({.row = request.cut_rows[static_cast<std::size_t>(cut - request.cuts.begin())],
                                     .entry = event.sound});
    }
    return action;
}
}
#endif
auto prepare_audio_slices(const audio_slicer_request_t& request, std::stop_token stop)
    -> audio_slicer_job_t::work_outcome_t {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    audio::decoder_t decoder;
    std::string error;
    if (!decoder.open(request.source, &error))
        return std::unexpected(error_t<failure_code_t>{failure_code_t::decode_failed, error});
    const auto content = audio::slice_content_t::from(decoder, request.cuts, content_options(request.settings, stop));
    if (!content) return std::unexpected(content.error());
    if (auto problem = check_content(*content); !problem.empty())
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, std::move(problem)});
    auto directory = create_slice_directory(request);
    if (!directory) return std::unexpected(directory.error());
    auto files = std::make_shared<audio_slicer_files_t>();
    files->directory = *directory;
    const auto rendered = audio::rendered_audio_slices_t::from(decoder, content->sounds,
        {.directory = *directory, .base_name = request.source.stem().string(), .stop = stop,
         .progress = [&request](std::size_t done, std::size_t total) {
             if (request.progress) { request.progress->total.store(total); request.progress->completed.store(done); }
         }, .maximum_slices = maximum_bulk_sound_import});
    if (!rendered) return std::unexpected(rendered.error());
    files->import = build_import(request, *content, rendered->files);
    return files;
#else
    static_cast<void>(request); static_cast<void>(stop);
    return std::unexpected(error_t<failure_code_t>{failure_code_t::unsupported, "Audio decoding is unavailable."});
#endif
}
runtime::audio_slicer_t::audio_slicer_t(task_scheduler_t& scheduler, notification_sink_t notifications)
    : notifications_(std::move(notifications)), job_(scheduler, 1, "Slicing could not start.",
        "Slicing capacity exceeded.", "Slicing returned no result.", async_job_destruction_policy_t::release)
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    , content_job_(scheduler, 1, "The sound could not be read.", "The sound is still being read.",
        "Reading the sound returned no result.", async_job_destruction_policy_t::release)
#endif
{}
auto runtime::audio_slicer_t::source_t::from(const ui::audio_slices_view_t& view) -> source_t {
    return {.chart = {.document = {.project = view.usage_song_id, .revision = view.document_revision},
                      .chart = view.chart_id},
            .resource = view.selected_resource_id, .asset = view.selected_asset_id,
            .rate = view.sample_rate, .frames = view.total_frames};
}

void runtime::audio_slicer_t::revise_draft(const ui::audio_slicer_settings_t& draft) {
    if (draft == draft_) return;
    draft_ = draft;
    plan_key_.reset();
}

namespace {
// The chart row nearest to each cut. The sound starts with the song audio.
auto rows_of_cuts(const chart_document_t& chart, std::span<const audio_slice_range_t> cuts, std::uint32_t rate)
    -> result_t<std::vector<std::uint64_t>, std::string> {
    const auto timing = timing_index_t::from(chart);
    if (!timing.value) return std::unexpected("The chart's timing has errors, so slices cannot be placed in it.");
    std::vector<std::uint64_t> rows;
    rows.reserve(cuts.size());
    for (const auto& cut : cuts) {
        const auto row = timing.value->row_at_frame(cut.begin_frame, rate, chart_end_policy_t::extrapolate_tail,
                                                    {.extrapolate_before_chart = true});
        if (!row) return std::unexpected("A slice falls outside the chart's timing.");
        rows.push_back(static_cast<std::uint64_t>(std::max(0.0, std::round(*row))));
    }
    return rows;
}

// A sound group for the slices, so the Sounds dock keeps them together under the source's name.
void group_slices(bulk_sound_import_action_t& action, const song_document_t& document, std::string name) {
    if (name.empty() || name.size() > maximum_sound_group_name_bytes) return;
    if (std::ranges::contains(document.sound_groups, name, &sound_group_t::name)) return;
    // A group needs one run of BMS IDs; without one the slices still import, ungrouped.
    const bool needs_ids = action.entries.front().asset.allocate_bms_identifier;
    if (needs_ids && !find_bms_identifier_run(document, "WAV", action.entries.size())) return;
    bulk_sound_import_group_t group{.name = std::move(name)};
    for (std::size_t index = 0; index < action.entries.size(); ++index) group.entry_indexes.push_back(index);
    action.groups.push_back(std::move(group));
}
} // namespace

auto runtime::audio_slicer_t::places_in(const chart_document_t* chart) const -> bool {
    return draft_.place_in_chart && chart && chart->source_family != format_family_t::bmson;
}

auto runtime::audio_slicer_t::start(const song_document_t& document, ui::audio_slicer_plan_key_t key,
    chart_id_t selected_chart, const std::filesystem::path& base) -> async_job_start_outcome_t {
    if (plan_key_ != key)
        return std::unexpected(error_t<failure_code_t>{
            failure_code_t::stale_generation, "Review the current slice plan before slicing."});
    const auto stamp = source_.chart;
    const auto* chart = document.read_chart(stamp.chart);
    const auto resource = std::ranges::find(document.resources, source_.resource, &resource_entry_t::id);
    const auto* asset = document.find_audio_asset(source_.asset);
    if (is_busy() || !available_ || !stamp.is_current(document, selected_chart) || !chart ||
        resource == document.resources.end() || !asset || resource->asset != source_.asset || base.empty())
        return std::unexpected(error_t<failure_code_t>{failure_code_t::conflict, "Save the project and select a current sound before slicing."});
    std::vector<std::uint64_t> rows;
    if (places_in(chart)) {
        auto placed = rows_of_cuts(*chart, plan_.ranges, source_.rate);
        if (!placed) return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, placed.error()});
        rows = std::move(*placed);
    }
    auto progress = std::make_shared<job_progress_t>();
    auto started = job_.request([&] {
        return audio_slicer_request_t{.settings = draft_, .source = base / asset->source_path,
            .project_directory = base, .relative_directory = document.settings.audio_directory(),
            .cuts = plan_.ranges, .cut_rows = std::move(rows),
            .chart = stamp.chart, .allocate_bms_ids = chart->source_family == format_family_t::bms,
            .progress = progress};
    }, stamp, prepare_audio_slices);
    if (started) progress_ = std::move(progress);
    return started;
}
void runtime::audio_slicer_t::poll(document_history_t& history, workspace_controller_t& workspace) {
    auto completed = job_.poll();
    if (!completed) return;
    progress_.reset();
    std::string message;
    auto severity = notification_severity_t::warning;
    if (is_cancel_requested(*completed)) message = "Audio slicing cancelled.";
    else if (!*completed) message = completed->error().cause.message;
    else if (!completed->value().identity.is_current(history.document, workspace.selected_chart.value_or(chart_id_t{})) ||
             workspace.selected_chart != completed->value().identity.chart) message = "Slices discarded because the document or chart changed.";
    else {
        const auto& files = *completed->value().payload;
        const auto* source = history.document.find_audio_asset(source_.asset);
        group_slices(files->import, history.document, source ? source->source_path.stem().string() : std::string{});
        const auto result = apply_bulk_sound_import(history, files->import);
        files->retained = result.applied;
        if (result.applied) {
            auto success = "Sliced into " + count_text(files->import.entries.size(), "sound", "sounds");
            if (!files->import.bgm_events.empty())
                success += ", placed " + count_text(files->import.bgm_events.size(), "time", "times") + " in the BGM area";
            success += ".";
            const auto feedback = rebind_document_edit(workspace, history,
                {.success = success, .rebind_failure = "Slices imported, but workspace rebinding failed.",
                 .is_message_diagnostic = false, .source = notification_source_t::import_});
            message = feedback.message_text();
            severity = feedback.severity;
        }
        else message = result.diagnostics.empty() ? "Slice import was rejected." : result.diagnostics.front().message;
    }
    notifications_.post(severity, notification_source_t::import_, message);
}
void runtime::audio_slicer_t::cancel() {
    if (!is_busy()) return;
    job_.cancel(async_job_cancel_policy_t::retain_completion);
}
void runtime::audio_slicer_t::rebuild_plan(const source_t& source, const song_document_t& document) {
    source_ = source;
    plan_key_ = ui::audio_slicer_plan_key_t{++generation_};
    plan_ = {};
    plan_error_.clear();
    free_ids_.reset();
    const auto* chart = document.read_chart(source.chart.chart);
    if (chart && chart->source_family == format_family_t::bms) {
        const auto capacity = bms_identifier_capacity(document, bms_resource_namespace_t::wav);
        free_ids_ = capacity.total - capacity.used;
    }
    if (!source.rate || !source.frames) {
        plan_error_ = "Select an available sound to slice.";
        return;
    }
    auto plan = build_audio_slicer_plan(draft_, chart, source.rate, source.frames);
    if (plan) plan_ = std::move(*plan);
    else plan_error_ = plan.error();
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
auto runtime::audio_slicer_t::read_content(const content_request_t& request, std::stop_token stop)
    -> content_job_t::work_outcome_t {
    audio::decoder_t decoder;
    std::string error;
    if (!decoder.open(request.source, &error))
        return std::unexpected(error_t<failure_code_t>{failure_code_t::decode_failed, error});
    return audio::slice_content_t::from(decoder, request.cuts, content_options(request, stop));
}

// Keeps one reading in flight for the newest plan. Edits that leave the cuts alone reuse it.
void runtime::audio_slicer_t::refresh_content(const session_t& session) {
    if (const auto completed = content_job_.poll()) {
        if (*completed) content_ = (*completed)->payload;
        else content_error_ = completed->error().cause.message;
    }
    const auto* asset = session.document.find_audio_asset(source_.asset);
    if (!plan_error_.empty() || !asset || session.asset_base.empty()) {
        content_job_.cancel();
        content_request_.reset();
        content_.reset();
        return;
    }
    content_request_t wanted{.source = session.asset_base / asset->source_path, .cuts = plan_.ranges,
        .skip_silence = draft_.skip_silence, .reuse_repeats = draft_.reuse_repeats, .join_held = draft_.join_held};
    if (content_request_ == wanted) return;
    content_.reset();
    content_error_.clear();
    content_request_.reset();
    // A cancelled reading may still occupy the job; the next frame asks again.
    content_job_.cancel();
    if (content_job_.request([&] { return wanted; }, generation_, &audio_slicer_t::read_content))
        content_request_ = std::move(wanted);
}
#endif

auto runtime::audio_slicer_t::sound_count() const -> std::size_t {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (content_) return content_->sounds.size();
#endif
    return 0;
}

auto runtime::audio_slicer_t::content_problem() const -> std::string {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_) return {};
    if (auto problem = check_content(*content_); !problem.empty()) return problem;
    if (free_ids_ && content_->sounds.size() > *free_ids_)
        return count_text(content_->sounds.size(), "sound needs", "sounds need") + " a WAV ID each, and the chart has " +
               std::to_string(*free_ids_) + " free. Use a coarser grid.";
#endif
    return {};
}

auto runtime::audio_slicer_t::plan_message(const session_t& session) const -> std::string {
    if (!plan_error_.empty()) return plan_error_;
    auto message = count_text(plan_.ranges.size(), "slice", "slices");
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_error_.empty()) return content_error_;
    if (content_) {
        if (auto problem = content_problem(); !problem.empty()) return problem;
        message = count_text(content_->sounds.size(), "sound", "sounds");
        if (const auto repeats = content_->events.size() - content_->sounds.size())
            message += " · " + count_text(repeats, "repeat reuses", "repeats reuse") + " them";
        std::uint64_t silent{};
        for (const auto& range : content_->silences) silent += range.end_frame - range.begin_frame;
        if (silent * 10 >= source_.rate) message += silence_text(static_cast<double>(silent) / source_.rate);
    } else if (content_request_) message += " · reading the sound…";
#endif
    if (!session.available) message += " · save the project and wait for file jobs to finish";
    return message;
}

void runtime::audio_slicer_t::populate_pieces(ui::audio_slicer_view_t& view) const {
    view.pieces.clear();
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_) return;
    using kind_t = ui::audio_slicer_piece_kind_t;
    for (const auto& event : content_->events)
        view.pieces.push_back({event.range.begin_frame, event.range.end_frame,
                               event.is_repeat ? kind_t::repeat : kind_t::sound});
    for (const auto& range : content_->silences)
        view.pieces.push_back({range.begin_frame, range.end_frame, kind_t::silence});
    std::ranges::sort(view.pieces, {}, &ui::audio_slicer_piece_t::begin_frame);
#endif
}

void runtime::audio_slicer_t::populate(ui::audio_slices_view_t& audio, const session_t& session) {
    const auto source = source_t::from(audio);
    if (!plan_key_ || source != source_) rebuild_plan(source, session.document);
    available_ = session.available && plan_error_.empty() && source.resource && source.asset;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (audio.visible) refresh_content(session);
    if (!content_problem().empty()) available_ = false;
#endif

    auto& view = audio.slicer;
    view.cut_frames.clear();
    for (const auto& range : plan_.ranges)
        if (range.begin_frame) view.cut_frames.push_back(range.begin_frame);
    populate_pieces(view);
    view.message = plan_message(session);
    view.slice_label = sound_count() ? "Slice into " + count_text(sound_count(), "sound", "sounds") : "Slice";
    const auto* chart = session.document.read_chart(source.chart.chart);
    view.placement_blocked = chart && chart->source_family == format_family_t::bmson
        ? "BMSON charts play slices from the stem itself. Cut it in Compose instead." : "";
    view.draft = draft_;
    view.plan_key = plan_key_;
    view.can_slice = available_;
}
auto runtime::audio_slicer_t::view() const -> ui::file_job_view_t {
    return {.active = is_busy(), .cancelling = job_.is_cancel_requested(), .completed = progress_ ? progress_->completed.load() : 0,
        .total = progress_ ? progress_->total.load() : 0, .label = "Slicing audio"};
}
}
