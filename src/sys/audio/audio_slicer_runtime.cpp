#include "sys/audio/audio_slicer_runtime.h"
#include "sys/commands/document_edit_feedback.h"
#include "ui/frontend/audio_slices_view.h"
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/numeric_text.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/sound_groups.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <type_traits>
#include <utility>

namespace wormedit::sys {
namespace {
// Far more cuts than one import can hold: silence, repeats and held notes usually remove most.
constexpr std::size_t maximum_slicer_cuts = maximum_sound_cuts;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
static_assert(sound_cut_rate == audio::output_sample_rate, "stored cuts count decoded frames");
#endif

auto finish_plan(audio_slicer_outcome_t outcome) -> result_t<audio_slice_plan_t, std::string> {
    if (outcome.ok()) return std::move(outcome.value);
    if (outcome.diagnostics.front().code == audio_slicer_error_code_t::capacity_exceeded)
        return std::unexpected("Too many cuts. Use a coarser grid.");
    return std::unexpected(outcome.diagnostics.front().message);
}

// Hands the settings to `use` as a request on the chart's tempo or on the typed one.
template <typename Use>
auto with_grid_request(const ui::audio_slicer_settings_t& settings, const chart_document_t* chart,
    std::uint32_t rate, std::uint64_t frames, std::optional<std::uint64_t> source_row, Use use)
    -> result_t<std::invoke_result_t<Use, const chart_slicer_request_t&>, std::string> {
    if (settings.tempo == ui::audio_slicer_tempo_t::chart) {
        if (!chart) return std::unexpected("Select a difficulty, or type a tempo.");
        const auto measures = measure_index_t::from(*chart);
        const auto timing = timing_index_t::from(*chart);
        if (!measures || !timing.value)
            return std::unexpected("The chart's timing has errors. Fix them or type a tempo.");
        return use(chart_slicer_request_t{.measures = *measures, .timing = *timing.value,
            .division = settings.division, .sample_rate = rate, .source_frames = frames,
            .source_row = source_row, .maximum_slices = maximum_slicer_cuts});
    }
    constexpr std::int64_t maximum_bpm_numerator = std::int64_t{1} << 40;
    const auto bpm = parse_exact_decimal(settings.bpm);
    const auto offset = parse_exact_decimal(settings.offset);
    if (!bpm || bpm->numerator <= 0 || bpm->numerator > maximum_bpm_numerator)
        return std::unexpected("Enter a positive BPM.");
    if (!offset) return std::unexpected("Enter the offset in seconds.");
    return use(::wormedit::audio_slicer_request_t{
        .beats_per_minute = {static_cast<std::uint64_t>(bpm->numerator), bpm->denominator},
        .offset_seconds = *offset, .sample_rate = rate,
        .source_frames = frames, .maximum_slices = maximum_slicer_cuts});
}

struct cuts_of_grid_t {
    std::uint32_t division;
    auto operator()(const chart_slicer_request_t& request) const -> audio_slicer_outcome_t {
        return audio_slice_plan_t::from(request);
    }
    // BPM counts quarter notes and the division counts cuts per whole note.
    auto operator()(::wormedit::audio_slicer_request_t request) const -> audio_slicer_outcome_t {
        request.beats_per_minute.numerator *= division;
        request.beats_per_minute.denominator *= 4;
        return audio_slice_plan_t::from(request);
    }
};

auto count_text(std::size_t count, std::string_view one, std::string_view many) -> std::string {
    return std::to_string(count).append(" ").append(count == 1 ? one : many);
}

auto silence_text(double seconds) -> std::string {
    std::array<char, 64> text{};
    std::snprintf(text.data(), text.size(), " · %.1f s of silence skipped", seconds);
    return text.data();
}

// Every BGM event that plays the sound; nothing when a note plays it too.
auto bgm_uses(const chart_document_t& chart, resource_id_t sound) -> std::vector<const bgm_event_t*> {
    std::vector<const bgm_event_t*> uses;
    for (const auto& measure : chart.measures) {
        if (std::ranges::contains(measure.notes, sound, &note_t::sound)) return {};
        for (const auto& event : measure.bgm_events)
            if (event.sound == sound) uses.push_back(&event);
    }
    return uses;
}

// The channel all these events belong to, when it plays its recording from start to end once.
auto find_whole_stem(const chart_document_t& chart, std::span<const bgm_event_t* const> uses)
    -> const sound_channel_t* {
    const auto channel = std::ranges::find_if(chart.sound_channels, [&](const auto& candidate) {
        return std::ranges::contains(candidate.events, uses.front()->sound_channel_event,
                                     &sound_channel_event_t::id);
    });
    if (channel == chart.sound_channels.end() || channel->source_clip.begin_frame != 0 ||
        channel->events.size() != uses.size()) return nullptr;
    const auto restarts = std::ranges::count(channel->events, false, &sound_channel_event_t::continuation);
    return restarts <= 1 ? &*channel : nullptr;
}
} // namespace

auto whole_playback_t::find(const chart_document_t& chart, resource_id_t sound) -> std::optional<whole_playback_t> {
    const auto uses = bgm_uses(chart, sound);
    const auto measures = measure_index_t::from(chart);
    if (uses.empty() || !measures) return std::nullopt;
    if (chart.source_family != format_family_t::bmson) {
        const auto row = measures->row_of(uses.front()->position);
        if (uses.size() != 1 || !row) return std::nullopt;
        return whole_playback_t{.event = uses.front()->id, .row = *row};
    }
    const auto* stem = find_whole_stem(chart, uses);
    if (!stem) return std::nullopt;
    whole_playback_t result{.event = uses.front()->id};
    std::optional<std::uint64_t> restart;
    for (const auto& event : stem->events) {
        const auto row = measures->row_of(event.position);
        if (!row) return std::nullopt;
        result.stem_rows.push_back(*row);
        if (!event.continuation) restart = *row;
    }
    std::ranges::sort(result.stem_rows);
    result.row = result.stem_rows.front();
    if (restart && *restart != result.row) return std::nullopt;
    return result;
}

auto build_audio_slicer_plan(const ui::audio_slicer_settings_t& settings, const chart_document_t* chart,
    std::uint32_t rate, std::uint64_t frames, std::optional<std::uint64_t> source_row) -> result_t<audio_slice_plan_t, std::string> {
    auto outcome = with_grid_request(settings, chart, rate, frames, source_row, cuts_of_grid_t{settings.division});
    if (!outcome) return std::unexpected(outcome.error());
    return finish_plan(std::move(*outcome));
}

auto build_audio_slicer_grid(const ui::audio_slicer_settings_t& settings, const chart_document_t* chart,
    std::uint32_t rate, std::uint64_t frames, std::optional<std::uint64_t> source_row) -> source_grid_t {
    return with_grid_request(settings, chart, rate, frames, source_row,
        [](const auto& request) { return source_grid_t::from(request); }).value_or(source_grid_t{});
}

auto build_placed_slicer_plan(std::span<const std::uint64_t> cut_frames, std::uint64_t frames) -> audio_slice_plan_t {
    audio_slice_plan_t plan;
    std::uint64_t begin{};
    for (const auto cut : cut_frames) {
        if (cut >= frames) break;
        plan.ranges.push_back({begin, cut});
        begin = cut;
    }
    if (!plan.ranges.empty()) plan.ranges.push_back({begin, frames});
    return plan;
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
namespace {
auto content_options(const auto& settings, std::stop_token stop) -> audio::slice_content_options_t {
    return {.skip_silence = settings.skip_silence, .reuse_repeats = settings.reuse_repeats,
            .join_held = settings.join_held, .stop = std::move(stop)};
}

auto check_content(const audio::slice_content_t& content) -> std::string {
    if (content.sounds.empty()) return "The sound is silent.";
    if (content.sounds.size() > maximum_bulk_sound_import)
        return std::to_string(content.sounds.size()) + " sounds, and one slicing makes at most " +
               std::to_string(maximum_bulk_sound_import) + ". Use fewer cuts.";
    return {};
}

// <audio folder>/<sound>-slices, then -slices-2 and so on: a folder no other sound is in.
auto free_slice_folder(const song_document_t& document, const std::string& sound) -> std::filesystem::path {
    const auto parent = std::filesystem::path{document.settings.audio_directory()};
    auto folder = parent / (sound + "-slices");
    const auto is_used = [&](const audio_asset_t& asset) { return asset.source_path.parent_path() == folder; };
    for (int number = 2; std::ranges::any_of(document.audio_assets, is_used); ++number)
        folder = parent / (sound + "-slices-" + std::to_string(number));
    return folder;
}

auto slice_name(const std::string& sound, std::size_t index, std::size_t total) -> std::string {
    auto number = std::to_string(index + 1);
    const auto width = std::max<std::size_t>(3, std::to_string(total).size());
    if (number.size() < width) number.insert(0, width - number.size(), '0');
    return sound + "_" + number;
}

// One sound per audible piece. Each reads its stretch of the source's file, so nothing is written.
auto build_slices(const song_document_t& document, const audio_asset_t& source, const audio::slice_content_t& content,
    bool allocate_bms_ids) -> std::vector<bulk_sound_import_entry_t> {
    const auto sound = source.source_path.stem().string();
    const auto folder = free_slice_folder(document, sound);
    const auto offset = source.part ? source.part->begin_frame : 0;
    std::vector<bulk_sound_import_entry_t> entries;
    entries.reserve(content.sounds.size());
    for (const auto& range : content.sounds) {
        auto name = slice_name(sound, entries.size(), content.sounds.size());
        entries.push_back({.asset = {.source_path = folder / (name + ".wav"),
            .part = audio_part_t{.file = source.file_path(), .begin_frame = offset + range.begin_frame,
                                 .end_frame = offset + range.end_frame},
            .role = resource_role_t::sample, .name = std::move(name), .allocate_bms_identifier = allocate_bms_ids,
            .audio_stream = audio_stream_info_t{.sample_rate = audio::output_sample_rate,
                .channels = audio::output_channel_count, .frame_count = range.end_frame - range.begin_frame,
                .seekable = true}},
            .kind = sound_kind_t::keysound});
    }
    return entries;
}
}
#endif
runtime::audio_slicer_t::audio_slicer_t([[maybe_unused]] task_scheduler_t& scheduler, notification_sink_t notifications)
    : notifications_(std::move(notifications))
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

auto runtime::audio_slicer_t::effective_settings() const -> ui::audio_slicer_settings_t {
    auto settings = draft_;
    // A cut placed by hand stays, whether or not a sound starts there.
    if (has_placed_cuts_) settings.join_held = false;
    return settings;
}

namespace {
// The chart row nearest to each cut of a sound that starts at `source_row`, or with the song audio.
auto rows_of_cuts(const chart_document_t& chart, std::span<const audio_slice_range_t> cuts, std::uint32_t rate,
    std::optional<std::uint64_t> source_row) -> result_t<std::vector<std::uint64_t>, std::string> {
    const auto timing = timing_index_t::from(chart);
    const auto source_start = timing.value && source_row ? timing.value->seconds_at_approx(*source_row)
                                                         : std::optional{0.0};
    if (!timing.value || !source_start)
        return std::unexpected("The chart's timing has errors, so slices cannot be placed in it.");
    const auto start_frame = std::llround(*source_start * rate);
    std::vector<std::uint64_t> rows;
    rows.reserve(cuts.size());
    for (const auto& cut : cuts) {
        const auto row = timing.value->row_at_approx({start_frame + static_cast<std::int64_t>(cut.begin_frame), rate},
            chart_end_policy_t::extrapolate_tail, {.extrapolate_before_chart = true});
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

void runtime::audio_slicer_t::plan_placement(const chart_document_t& chart) {
    if (chart.source_family == format_family_t::bmson && !playback_)
        placement_blocked_ = "Place the stem once in the chart, and nothing else, to cut it there.";
    if (!draft_.place_in_chart || !placement_blocked_.empty()) return;
    auto rows = rows_of_cuts(chart, plan_.ranges, source_.rate,
                             playback_ ? std::optional{playback_->row} : std::nullopt);
    if (rows) cut_rows_ = std::move(*rows);
    else plan_error_ = rows.error();
}

auto runtime::audio_slicer_t::stem_cut_rows() const -> std::vector<std::uint64_t> {
    std::vector<std::uint64_t> rows;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!cuts_stem() || !content_ || cut_rows_.size() != plan_.ranges.size()) return rows;
    for (const auto& event : content_->events) {
        const auto cut = std::ranges::lower_bound(plan_.ranges, event.range.begin_frame, {},
                                                  &audio_slice_range_t::begin_frame);
        const auto row = cut_rows_[static_cast<std::size_t>(cut - plan_.ranges.begin())];
        if (!std::ranges::binary_search(playback_->stem_rows, row)) rows.push_back(row);
    }
#endif
    return rows;
}

auto runtime::audio_slicer_t::bgm_events() const -> std::vector<imported_sound_event_t> {
    std::vector<imported_sound_event_t> events;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (cut_rows_.empty()) return events;
    for (const auto& event : content_->events) {
        const auto cut = std::ranges::lower_bound(plan_.ranges, event.range.begin_frame, {},
                                                  &audio_slice_range_t::begin_frame);
        events.push_back({.row = cut_rows_[static_cast<std::size_t>(cut - plan_.ranges.begin())],
                          .entry = event.sound});
    }
#endif
    return events;
}

void runtime::audio_slicer_t::slice(document_history_t& history, workspace_controller_t& workspace,
    ui::audio_slicer_plan_key_t key) {
    if (plan_key_ != key || !available_ ||
        !source_.chart.is_current(history.document, workspace.selected_chart.value_or(chart_id_t{}))) {
        notifications_.post(notification_severity_t::warning, notification_source_t::edit,
                            "The cuts changed. Look at them again before slicing.");
        return;
    }
    if (cuts_stem()) cut_stem(history, workspace);
    else add_slices(history, workspace);
}

void runtime::audio_slicer_t::publish(document_history_t& history, workspace_controller_t& workspace,
    const document_command_result_t& result, std::string_view success) {
    if (!result.applied) {
        notifications_.post(notification_severity_t::warning, notification_source_t::edit,
            result.diagnostics.empty() ? "The sound was not sliced." : result.diagnostics.front().message);
        return;
    }
    const auto feedback = rebind_document_edit(workspace, history,
        {.success = success,
         .rebind_failure = "The sound was sliced, but workspace rebinding failed.",
         .is_message_diagnostic = false, .source = notification_source_t::edit});
    notifications_.post(feedback.severity, notification_source_t::edit, feedback.message_text());
}

void runtime::audio_slicer_t::cut_stem(document_history_t& history, workspace_controller_t& workspace) {
    const auto rows = stem_cut_rows();
    const auto result = cut_bmson_stem(history, source_.chart.chart, playback_->event, rows);
    publish(history, workspace, result, "Cut the stem in " + count_text(rows.size(), "place", "places") + ".");
}

void runtime::audio_slicer_t::add_slices([[maybe_unused]] document_history_t& history,
                                         [[maybe_unused]] workspace_controller_t& workspace) {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    const auto& document = history.document;
    const auto* chart = document.read_chart(source_.chart.chart);
    const auto* asset = document.find_audio_asset(source_.asset);
    if (!asset || !content_) return;
    bulk_sound_import_action_t action{.chart = source_.chart.chart,
        .entries = build_slices(document, *asset, *content_, chart && chart->source_family == format_family_t::bms),
        .bgm_events = bgm_events()};
    if (playback_ && !action.bgm_events.empty()) action.replaced_event = playback_->event;
    group_slices(action, document, asset->source_path.stem().string());
    auto success = "Sliced into " + count_text(action.entries.size(), "sound", "sounds");
    if (!action.bgm_events.empty())
        success += ", placed " + count_text(action.bgm_events.size(), "time", "times") + " in the BGM area";
    publish(history, workspace, apply_bulk_sound_import(history, action), success + ".");
#endif
}

void runtime::audio_slicer_t::rebuild_plan(const source_t& source, const song_document_t& document) {
    source_ = source;
    plan_key_ = ui::audio_slicer_plan_key_t{++generation_};
    plan_ = {};
    has_placed_cuts_ = false;
    snap_frames_.clear();
    grid_ = {};
    plan_error_.clear();
    playback_.reset();
    cut_rows_.clear();
    placement_blocked_.clear();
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
    if (chart) playback_ = whole_playback_t::find(*chart, source.resource);
    const auto source_row = playback_ ? std::optional{playback_->row} : std::nullopt;
    grid_ = build_audio_slicer_grid(draft_, chart, source.rate, source.frames, source_row);
    is_bms_grid_ = chart && chart->source_family == format_family_t::bms && draft_.tempo == ui::audio_slicer_tempo_t::chart;
    auto plan = build_audio_slicer_plan(draft_, chart, source.rate, source.frames, source_row);
    if (plan)
        for (const auto& range : plan->ranges)
            if (range.begin_frame) snap_frames_.push_back(range.begin_frame);
    const auto sound = std::ranges::find(document.resources, source.resource, &resource_entry_t::id);
    if (sound != document.resources.end()) plan_ = build_placed_slicer_plan(sound->cut_frames, source.frames);
    has_placed_cuts_ = !plan_.ranges.empty();
    if (!has_placed_cuts_) {
        if (!plan) {
            plan_error_ = plan.error();
            return;
        }
        plan_ = std::move(*plan);
    }
    if (chart) plan_placement(*chart);
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
auto runtime::audio_slicer_t::read_content(const content_request_t& request, std::stop_token stop)
    -> content_job_t::work_outcome_t {
    audio::decoder_t decoder;
    std::string error;
    if (!decoder.open_range(request.source.path, request.source.range, &error))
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
    auto source = asset ? audition_asset_entry_t::from(*asset, session.asset_base) : audition_asset_entry_t{};
    if (!plan_error_.empty() || source.path.empty()) {
        content_job_.cancel();
        content_request_.reset();
        content_.reset();
        return;
    }
    const auto settings = effective_settings();
    content_request_t wanted{.source = std::move(source), .cuts = plan_.ranges,
        .skip_silence = settings.skip_silence, .reuse_repeats = settings.reuse_repeats && !cuts_stem(),
        .join_held = settings.join_held};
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

auto runtime::audio_slicer_t::slice_label() const -> std::string {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (cuts_stem()) {
        const auto cuts = stem_cut_rows().size();
        return cuts ? "Cut the stem in " + count_text(cuts, "place", "places") : "Cut the stem";
    }
    if (content_) return "Slice into " + count_text(content_->sounds.size(), "sound", "sounds");
#endif
    return "Slice";
}

auto runtime::audio_slicer_t::content_problem() const -> std::string {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_) return {};
    if (cuts_stem() && !content_->events.empty()) {
        const auto cuts = stem_cut_rows().size();
        if (cuts > maximum_bmson_sound_markers)
            return std::to_string(cuts) + " cuts, and one step makes at most " +
                   std::to_string(maximum_bmson_sound_markers) + ". Use fewer cuts.";
        return cuts ? std::string{} : "The stem already has these cuts.";
    }
    if (auto problem = check_content(*content_); !problem.empty()) return problem;
    if (free_ids_ && content_->sounds.size() > *free_ids_)
        return count_text(content_->sounds.size(), "sound needs", "sounds need") + " a WAV ID each, and the chart has " +
               std::to_string(*free_ids_) + " free. Use fewer cuts.";
#endif
    return {};
}

auto runtime::audio_slicer_t::plan_message() const -> std::string {
    if (!plan_error_.empty()) return plan_error_;
    auto message = count_text(plan_.ranges.size(), "slice", "slices");
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_error_.empty()) return content_error_;
    if (content_) {
        if (auto problem = content_problem(); !problem.empty()) return problem;
        message = cuts_stem() ? "Cuts the stem where it plays · no new sounds"
                              : count_text(content_->sounds.size(), "sound", "sounds");
        if (const auto repeats = content_->events.size() - content_->sounds.size())
            message += " · " + count_text(repeats, "repeat reuses", "repeats reuse") + " them";
        std::uint64_t silent{};
        for (const auto& range : content_->silences) silent += range.end_frame - range.begin_frame;
        if (silent * 10 >= source_.rate) message += silence_text(static_cast<double>(silent) / source_.rate);
    } else if (content_request_) message += " · reading the sound…";
#endif
    if (has_placed_cuts_) message = count_text(plan_.ranges.size() - 1, "cut", "cuts") + " by hand · " + message;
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

void runtime::audio_slicer_t::populate_grid(ui::audio_grid_view_t& view) const {
    view = {.frames_per_measure = grid_.frames_per_measure, .bms_measure_labels = is_bms_grid_};
    view.lines.reserve(grid_.lines.size());
    for (const auto& line : grid_.lines)
        view.lines.push_back({line.frame, line.measure ? *line.measure + 1 : 0});
}

void runtime::audio_slicer_t::populate(ui::audio_slices_view_t& audio, const session_t& session) {
    const auto source = source_t::from(audio);
    if (!plan_key_ || source != source_) rebuild_plan(source, session.document);
    available_ = false;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (audio.visible) refresh_content(session);
    available_ = content_ && content_problem().empty();
#endif

    auto& view = audio.slicer;
    view.cut_frames.clear();
    for (const auto& range : plan_.ranges)
        if (range.begin_frame) view.cut_frames.push_back(range.begin_frame);
    view.has_placed_cuts = has_placed_cuts_;
    view.snap_frames = snap_frames_;
    populate_pieces(view);
    populate_grid(view.grid);
    view.message = plan_message();
    view.slice_label = slice_label();
    view.placement = {.blocked = placement_blocked_, .in_stem = playback_ && playback_->is_stem()};
    view.draft = draft_;
    view.plan_key = plan_key_;
    view.can_slice = available_;
}
}
