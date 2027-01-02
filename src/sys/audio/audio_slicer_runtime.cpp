#include "sys/audio/audio_slicer_runtime.h"
#include "core/text_util.h"
#include "sys/commands/document_edit_feedback.h"
#include "sys/resources/bms_catalog_bindings.h"
#include "ui/frontend/audio_slices_view.h"
#include <wormedit/core/bmson_lane_mode.h>
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/sound_groups.h>
#include <wormedit/core/sound_pieces.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <map>
#include <numeric>
#include <ranges>
#include <set>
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
        const auto timing = timing_index_t::from(*chart, {.allow_bounded_clock = true});
        if (!measures || !timing.value)
            return std::unexpected("The chart's timing has errors. Fix them or type a tempo.");
        return use(chart_slicer_request_t{.measures = *measures, .timing = *timing.value,
            .division = settings.division, .sample_rate = rate, .source_frames = frames,
            .source_row = source_row, .maximum_slices = maximum_slicer_cuts});
    }
    const auto tempo = typed_tempo_t::from(settings);
    if (!tempo) return std::unexpected(tempo.error());
    return use(::wormedit::audio_slicer_request_t{
        .beats_per_minute = tempo->beats_per_minute,
        .offset_seconds = tempo->offset_seconds, .sample_rate = rate,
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

// A tempo as a DAW shows it: MIDI files store whole microseconds per beat, so 174 reads as 173.9998.
auto bpm_text(double bpm) -> std::string {
    std::array<char, 32> text{};
    const auto end = std::to_chars(text.data(), text.data() + text.size(), std::round(bpm * 1'000.0) / 1'000.0,
                                   std::chars_format::fixed).ptr;
    return {text.data(), end};
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
auto silence_text(double seconds) -> std::string {
    std::array<char, 64> text{};
    std::snprintf(text.data(), text.size(), " · %.1f s of silence skipped", seconds);
    return text.data();
}
#endif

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

// "#004" in a BMS chart and "M5" in others, as Compose numbers them.
auto measure_text(const chart_document_t& chart, std::uint64_t row) -> std::string {
    const auto measures = measure_index_t::from(chart);
    const auto position = measures ? measures->position_at(row) : std::nullopt;
    if (!position) return {};
    const auto entry = std::ranges::find(measures->entries, position->measure, &measure_index_entry_t::id);
    const auto index = static_cast<std::size_t>(entry - measures->entries.begin());
    std::array<char, 24> text{};
    if (chart.source_family == format_family_t::bms) std::snprintf(text.data(), text.size(), "#%03zu", index);
    else std::snprintf(text.data(), text.size(), "M%zu", index + 1);
    return text.data();
}
} // namespace

auto whole_playback_t::find(const chart_document_t& chart, resource_id_t sound) -> std::optional<whole_playback_t> {
    const auto uses = bgm_uses(chart, sound);
    const auto measures = measure_index_t::from(chart);
    if (uses.empty() || !measures) return std::nullopt;
    if (chart.source_family != format_family_t::bmson) {
        const auto row = measures->row_of(uses.front()->position);
        if (uses.size() != 1 || !row) return std::nullopt;
        return whole_playback_t{.events = {uses.front()->id}, .row = *row};
    }
    const auto* stem = find_whole_stem(chart, uses);
    if (!stem) return std::nullopt;
    whole_playback_t result;
    for (const auto* use : uses) result.events.push_back(use->id);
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

namespace {
auto plays_sound(const chart_document_t& chart, resource_id_t sound) -> bool {
    return std::ranges::any_of(chart.measures, [&](const auto& measure) {
        return std::ranges::contains(measure.notes, sound, &note_t::sound) ||
               std::ranges::contains(measure.bgm_events, sound, &bgm_event_t::sound);
    });
}

auto find_channel_binding(const song_document_t& document, const chart_document_t& chart, resource_id_t sound)
    -> bmson_channel_resource_binding_t {
    const auto bindings = bmson_lane_mode_resource_bindings(document, chart.id);
    const auto binding = std::ranges::find(bindings, sound, &bmson_channel_resource_binding_t::resource);
    return binding == bindings.end() ? bmson_channel_resource_binding_t{} : *binding;
}

// The channel of a BMSON chart that plays this sound and no other channel does.
auto find_sound_channel(const song_document_t& document, const chart_document_t& chart, resource_id_t sound)
    -> const sound_channel_t* {
    const auto id = find_channel_binding(document, chart, sound).channel;
    const auto channel = id ? std::ranges::find(chart.sound_channels, *id, &sound_channel_t::id) : chart.sound_channels.end();
    return channel == chart.sound_channels.end() ? nullptr : &*channel;
}
} // namespace

namespace {
// Every BGM event plays a keysound whole, until a note or another event starts it again.
auto find_keysound_copies(const chart_document_t& chart, resource_id_t sound) -> std::vector<sound_copy_t> {
    const auto measures = measure_index_t::from(chart);
    if (!measures) return {};
    std::map<std::uint64_t, std::vector<object_id_t>> starts; // the BGM events by row, none where only a note is
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes)
            if (const auto row = note.sound == sound ? measures->row_of(note.position) : std::nullopt) starts[*row];
        for (const auto& event : measure.bgm_events)
            if (const auto row = event.sound == sound ? measures->row_of(event.position) : std::nullopt)
                starts[*row].push_back(event.id);
    }
    std::vector<sound_copy_t> copies;
    for (auto start = starts.begin(); start != starts.end(); ++start) {
        const auto next = std::next(start);
        if (!start->second.empty())
            copies.push_back({.events = std::move(start->second), .row = start->first, .taken_rows = {},
                              .end_row = next == starts.end() ? std::nullopt : std::optional{next->first}});
    }
    return copies;
}
} // namespace

auto sound_copy_t::find_all(const song_document_t& document, const chart_document_t& chart, resource_id_t sound,
                            const std::optional<whole_playback_t>& playback) -> std::vector<sound_copy_t> {
    if (playback) return {{.events = playback->events, .row = playback->row, .taken_rows = playback->stem_rows}};
    if (chart.source_family != format_family_t::bmson) return find_keysound_copies(chart, sound);
    const auto* channel = find_sound_channel(document, chart, sound);
    const auto measures = measure_index_t::from(chart);
    if (!channel || !measures || channel->source_clip.begin_frame != 0) return {};
    struct point_t {
        std::uint64_t row{};
        const sound_channel_event_t* event{};
    };
    std::vector<point_t> points;
    for (const auto& event : channel->events)
        if (const auto row = measures->row_of(event.position)) points.push_back({*row, &event});
    std::ranges::sort(points, {}, &point_t::row);
    std::map<object_id_t, object_id_t> bgm_events;
    for (const auto& measure : chart.measures)
        for (const auto& event : measure.bgm_events)
            if (event.sound_channel_event) bgm_events.emplace(*event.sound_channel_event, event.id);
    std::vector<sound_copy_t> copies;
    for (std::size_t index = 0; index < points.size(); ++index) {
        const auto* next = index + 1 < points.size() ? &points[index + 1] : nullptr;
        const auto bgm = bgm_events.find(points[index].event->id);
        const bool is_whole = !points[index].event->continuation && !(next && next->event->continuation);
        if (is_whole && bgm != bgm_events.end())
            copies.push_back({.events = {bgm->second}, .row = points[index].row, .taken_rows = {points[index].row},
                              .end_row = next ? std::optional{next->row} : std::nullopt});
    }
    return copies;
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

auto build_placed_slicer_plan(std::span<const std::uint64_t> cut_frames, std::uint64_t frames, std::uint64_t start)
    -> audio_slice_plan_t {
    audio_slice_plan_t plan;
    auto begin = start;
    for (const auto cut : cut_frames) {
        if (cut <= start) continue;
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
            .join_held = settings.join_held, .trim_tails = settings.trim_tails,
            .lead_in_end = settings.lead_in_end, .stop = std::move(stop)};
}

auto check_sound_count(std::size_t count) -> std::string {
    if (count == 0) return "The sound is silent.";
    if (count > maximum_bulk_sound_import)
        return std::to_string(count) + " sounds, and one slicing makes at most " +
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

// One sound per audible piece, times its copies. Each reads its stretch of the source's file, so
// nothing is written. In a BMS chart a piece gets its WAV ID when a note or BGM event first plays it.
auto build_slices(const song_document_t& document, const audio_asset_t& source, const audio::slice_content_t& content,
    std::span<const std::size_t> copies) -> std::vector<bulk_sound_import_entry_t> {
    const auto sound = source.source_path.stem().string();
    const auto folder = free_slice_folder(document, sound);
    const auto offset = source.part ? source.part->begin_frame : 0;
    std::vector<bulk_sound_import_entry_t> entries;
    const auto total = std::reduce(copies.begin(), copies.end());
    entries.reserve(total);
    const auto add = [&](const audio_slice_range_t& range) {
        auto name = slice_name(sound, entries.size(), total);
        entries.push_back({.asset = {.source_path = folder / (name + ".wav"),
            .part = audio_part_t{.file = source.file_path(), .begin_frame = offset + range.begin_frame,
                                 .end_frame = offset + range.end_frame},
            .role = resource_role_t::sample, .name = std::move(name),
            .audio_stream = audio_stream_info_t{.sample_rate = audio::output_sample_rate,
                .channels = audio::output_channel_count, .frame_count = range.end_frame - range.begin_frame,
                .seekable = true}},
            .kind = sound_kind_t::keysound});
    };
    for (std::size_t index = 0; index < copies.size(); ++index)
        for (std::size_t copy = 0; copy < copies[index]; ++copy) add(content.sounds[index]);
    // Only a sound without copies has repeats.
    for (const auto& event : content.events)
        if (event.is_repeat) entries[event.sound].asset.part->repeat_frames.push_back(offset + event.range.begin_frame);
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
    if (draft_.cuts_recorded_notes()) {
        // Every recorded note is a sound of its own.
        settings.skip_silence = true;
        settings.reuse_repeats = settings.join_held = false;
    }
    return settings;
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
namespace {
// A sound group for the slices, so the Sounds dock keeps them together under the source's name.
void group_slices(bulk_sound_import_action_t& action, const song_document_t& document, std::string name) {
    if (name.empty() || name.size() > maximum_sound_group_name_bytes) return;
    if (std::ranges::contains(document.sound_groups, name, &sound_group_t::name)) return;
    bulk_sound_import_group_t group{.name = std::move(name)};
    for (std::size_t index = 0; index < action.entries.size(); ++index) group.entry_indexes.push_back(index);
    action.groups.push_back(std::move(group));
}
} // namespace
#endif

auto runtime::audio_slicer_t::midi_part() const -> std::optional<midi_part_t> {
    const auto tempo = typed_tempo_t::from(draft_);
    if (!draft_.cuts_whole_part() || !midi_ || !tempo || !source_.rate) return std::nullopt;
    return midi_part_t::from(midi_->phrase, *tempo, source_.rate, start_);
}

void runtime::audio_slicer_t::read_midi_notes() {
    midi_view_ = {};
    if (!midi_) return;
    if (draft_.cuts_whole_part()) {
        if (const auto part = midi_part()) midi_view_ = part->build_view(draft_.chord_spread);
        midi_view_.summary = midi_->name + " · " + count_text(midi_->phrase.notes.size(), "note", "notes");
        return;
    }
    midi_->divide(draft_);
    constexpr std::uint32_t common_rate = 48'000;
    if (const auto tempo = typed_tempo_t::from(draft_)) {
        midi_view_ = midi_->build_view(*tempo, source_.rate ? source_.rate : common_rate);
        midi_view_.is_saved_outdated = saved_notes_ && saved_notes_->bytes != midi_->recording_file(*tempo);
    } else midi_view_.summary = midi_->summary();
    if (saved_notes_) midi_view_.saved_name = saved_notes_->name;
}

void runtime::audio_slicer_t::open_midi(const ui::audio_midi_open_t& request) {
    auto opened = midi_slicing_t::open(text_util::path_from_utf8(request.path));
    if (!opened) {
        notifications_.post(notification_severity_t::error, notification_source_t::edit, opened.error());
        return;
    }
    midi_ = std::move(*opened);
    if (midi_->phrase.beats_per_minute) draft_.bpm = bpm_text(*midi_->phrase.beats_per_minute);
    midi_->divide(draft_);
    saved_notes_.reset();
    recording_.reset();
    plan_key_.reset();
}

void runtime::audio_slicer_t::use_recording(const ui::audio_midi_recording_t& request) {
    recording_ = request.resource;
    plan_key_.reset();
}

void runtime::audio_slicer_t::save_midi(const ui::audio_midi_save_t& request) {
    if (!midi_) return;
    // The view has not been rebuilt yet when the settings changed since.
    midi_->divide(draft_);
    const auto tempo = typed_tempo_t::from(draft_);
    const auto path = text_util::path_from_utf8(request.path);
    auto saved = tempo ? midi_->save(path, *tempo) : std::unexpected(tempo.error());
    if (!saved) {
        notifications_.post(notification_severity_t::error, notification_source_t::edit, saved.error());
        return;
    }
    saved_notes_ = {.name = text_util::path_utf8(path.filename()), .bytes = midi_->recording_file(*tempo)};
    plan_key_.reset();
    notifications_.post(notification_severity_t::info, notification_source_t::edit,
        "Saved " + count_text(midi_->division.recording.notes.size(), "note", "notes") +
        ". Record them at " + draft_.bpm + " BPM with the instrument, then import the recording.");
}

auto runtime::audio_slicer_t::source_row() const -> std::optional<std::uint64_t> {
    if (playback_) return playback_->row;
    return copies_.empty() ? std::nullopt : std::optional{copies_.front().row};
}

void runtime::audio_slicer_t::find_stem(const song_document_t& document, const chart_document_t& chart) {
    const auto* channel = find_sound_channel(document, chart, source_.resource);
    is_channel_ambiguous_ = find_channel_binding(document, chart, source_.resource).ambiguous;
    has_stem_lane_ = channel && std::ranges::contains(chart.bgm_source_lanes, std::optional{channel->id},
                                                      &bgm_source_lane_t::stem_channel);
}

void runtime::audio_slicer_t::plan_placement(const chart_document_t& chart) {
    // Notes of a MIDI file have places of their own, and a sound that no chart plays starts with the chart.
    if (!draft_.cuts_recorded_notes() && (is_bmson_ || is_played_)) return plan_copies(chart);
    if (!draft_.place_in_chart) return;
    std::vector<std::uint64_t> begins(plan_.ranges.size());
    std::ranges::transform(plan_.ranges, begins.begin(), [&](const auto& range) { return range.begin_frame - start_; });
    auto rows = draft_.cuts_recorded_notes() ? midi_->build_rows(chart, draft_.start_measure)
                                             : rows_of_sound_frames(chart, begins, source_.rate, source_row());
    if (!rows) {
        plan_error_ = rows.error();
        return;
    }
    cut_rows_ = std::move(*rows);
    if (!cut_rows_.empty()) first_measure_ = measure_text(chart, std::ranges::min(cut_rows_));
}

auto runtime::audio_slicer_t::copies_problem() const -> std::string {
    if (!is_played_)
        return cuts_stem() ? "The stem is not in this chart yet. Draw it in Compose, and it comes down cut."
                           : "The sound is not in this chart yet. Draw it in Compose, and it comes down as its slices.";
    if (copies_.empty())
        return is_bmson_ ? "The copies in the chart have cuts already, or notes play them. They stay as they are."
                         : "Only notes play this sound. They stay as they are.";
    if (start_ && !playback_)
        return "Start was moved, and that can move only a single copy. The copies in the chart stay where they are.";
    return {};
}

void runtime::audio_slicer_t::plan_copies(const chart_document_t& chart) {
    placement_blocked_ = copies_problem();
    if (!placement_blocked_.empty()) copies_.clear();
    if (!changes_copies()) return;
    lacks_room_for_start_ = cuts_stem() && start_ && !row_before_sound(chart, start_, source_.rate, playback_->row);
    std::vector<std::uint64_t> begins(plan_.ranges.size());
    std::ranges::transform(plan_.ranges, begins.begin(), [&](const auto& range) { return range.begin_frame - start_; });
    for (auto& copy : copies_) {
        auto rows = rows_of_sound_frames(chart, begins, source_.rate, copy.row);
        if (!rows) {
            plan_error_ = rows.error();
            return;
        }
        copy.cut_rows = std::move(*rows);
    }
    if (replaces_copies()) first_measure_ = measure_text(chart, copies_.front().row);
}

auto runtime::audio_slicer_t::missing_rows([[maybe_unused]] const sound_copy_t& copy) const
    -> std::vector<std::uint64_t> {
    std::vector<std::uint64_t> rows;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!cuts_copies() || !content_ || copy.cut_rows.size() != plan_.ranges.size()) return rows;
    for (const auto& event : content_->events) {
        if (event.range.begin_frame < start_) continue;
        const auto row = copy.cut_rows[cut_of(event.range.begin_frame)];
        const bool is_past_copy = copy.end_row && row >= *copy.end_row;
        if (!is_past_copy && !std::ranges::binary_search(copy.taken_rows, row)) rows.push_back(row);
    }
#endif
    return rows;
}

auto runtime::audio_slicer_t::stem_cut_rows() const -> std::vector<std::uint64_t> {
    std::vector<std::uint64_t> rows;
    for (const auto& copy : copies_) std::ranges::copy(missing_rows(copy), std::back_inserter(rows));
    return rows;
}

auto runtime::audio_slicer_t::has_stem_template() const -> bool {
    return has_placed_cuts_ && has_stem_lane_ && !piece_frames().empty();
}

auto runtime::audio_slicer_t::lacks_stem_template() const -> bool {
    return !has_stem_template() && !piece_frames().empty();
}

auto runtime::audio_slicer_t::piece_frames() const -> std::vector<std::uint64_t> {
    std::vector<std::uint64_t> frames;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_) return frames;
    for (const auto& event : content_->events)
        if (event.range.begin_frame > start_) frames.push_back(event.range.begin_frame);
#endif
    return frames;
}

auto runtime::audio_slicer_t::bgm_events() const -> std::vector<imported_sound_event_t> {
    std::vector<imported_sound_event_t> events;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!places_sounds()) return events;
    if (draft_.cuts_recorded_notes()) return midi_events();
    const auto* lead_in = lead_in_piece();
    if (lead_in && lead_in_) events.push_back({.row = lead_in_->row, .entry = lead_in->sound});
    const auto add = [&](std::span<const std::uint64_t> rows, std::optional<std::uint64_t> end_row) {
        for (const auto& event : content_->events) {
            if (&event == lead_in) continue;
            const auto row = rows[cut_of(event.range.begin_frame)];
            if (!end_row || row < *end_row) events.push_back({.row = row, .entry = event.sound});
        }
    };
    if (replaces_copies())
        for (const auto& copy : copies_) add(copy.cut_rows, copy.end_row);
    else add(cut_rows_, std::nullopt);
#endif
    return events;
}

auto runtime::audio_slicer_t::replaced_events() const -> std::vector<object_id_t> {
    std::vector<object_id_t> events;
    if (replaces_copies())
        for (const auto& copy : copies_) std::ranges::copy(copy.events, std::back_inserter(events));
    else if (playback_ && places_sounds()) events = playback_->events;
    return events;
}

auto runtime::audio_slicer_t::cut_of(std::uint64_t begin_frame) const -> std::size_t {
    const auto cut = std::ranges::lower_bound(plan_.ranges, begin_frame, {}, &audio_slice_range_t::begin_frame);
    return static_cast<std::size_t>(cut - plan_.ranges.begin());
}

auto runtime::audio_slicer_t::sound_copies() const -> std::vector<std::size_t> {
    std::vector<std::size_t> copies;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    for (const auto& sound : content_->sounds)
        copies.push_back(draft_.cuts_recorded_notes() ? midi_->division.voices[cut_of(sound.begin_frame)] : 1);
#endif
    return copies;
}

auto runtime::audio_slicer_t::sound_count() const -> std::size_t {
    const auto copies = sound_copies();
    return std::reduce(copies.begin(), copies.end());
}

// Every note of the phrase, played by a copy of the recorded note that stands for it. A note whose
// recording is silent has no sound to play.
auto runtime::audio_slicer_t::midi_events() const -> std::vector<imported_sound_event_t> {
    std::vector<imported_sound_event_t> events;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    std::vector<std::optional<std::size_t>> first_entries(plan_.ranges.size());
    std::size_t entry{};
    const auto copies = sound_copies();
    for (std::size_t sound = 0; sound < copies.size(); ++sound) {
        first_entries[cut_of(content_->sounds[sound].begin_frame)] = entry;
        entry += copies[sound];
    }
    const auto& uses = midi_->division.uses;
    for (std::size_t note = 0; note < uses.size(); ++note)
        if (const auto first = first_entries[uses[note].recorded_note])
            events.push_back({.row = cut_rows_[note], .entry = *first + uses[note].voice});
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
    const auto count = stem_cut_count();
    const auto chart = source_.chart.chart;
    if (count == 0) {
        publish(history, workspace, save_bmson_stem_cuts(history, chart, source_.resource, piece_frames()),
                "New copies of the stem come with these cuts. Draw it in Compose.");
        return;
    }
    const auto event = copies_.front().events.front();
    const auto result = recuts_copy() ? recut_bmson_stem(history, chart, event, piece_frames()).command
                                      : cut_bmson_stem(history, chart, event, rows, piece_frames());
    publish(history, workspace, result, "Cut the stem in " + count_text(count, "place", "places") + ".");
}

void runtime::audio_slicer_t::place_slices(document_history_t& history, workspace_controller_t& workspace,
                                           std::span<const resource_id_t> sounds) {
    play_slices_action_t action{.chart = source_.chart.chart, .sliced_sound = source_.resource, .events = {},
                                .replaced_events = replaced_events()};
    for (const auto& event : bgm_events()) action.events.push_back({event.row, sounds[event.entry]});
    publish(history, workspace, play_slices(history, action),
            "Placed the slices, " + count_text(action.events.size(), "event", "events") + " in the BGM area.");
}

void runtime::audio_slicer_t::add_slices([[maybe_unused]] document_history_t& history,
                                         [[maybe_unused]] workspace_controller_t& workspace) {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    const auto& document = history.document;
    const auto* asset = document.find_audio_asset(source_.asset);
    if (!asset || !content_) return;
    if (const auto sounds = existing_sounds(); !sounds.empty()) return place_slices(history, workspace, sounds);
    auto content = *content_;
    // Exactly as long as the rows it plays over, so that it leads into the first slice without a seam.
    if (lead_in_piece() && lead_in_) content.sounds.front().begin_frame = start_ - lead_in_->frames;
    bulk_sound_import_action_t action{.chart = source_.chart.chart,
        .entries = build_slices(document, *asset, content, sound_copies()),
        .bgm_events = bgm_events(), .replaced_events = replaced_events(), .sliced_sound = source_.resource};
    group_slices(action, document, asset->source_path.stem().string());
    auto success = "Sliced into " + count_text(action.entries.size(), "sound", "sounds");
    if (!action.bgm_events.empty())
        success += ", placed " + count_text(action.bgm_events.size(), "time", "times") + " in the BGM area";
    else if (offers_stem()) success += ". Draw the sound in Compose to place them";
    publish(history, workspace, apply_bulk_sound_import(history, action), success + ".");
#endif
}

void runtime::audio_slicer_t::rebuild_plan(const source_t& source, const song_document_t& document) {
    source_ = source;
    plan_key_ = ui::audio_slicer_plan_key_t{++generation_};
    plan_ = {};
    start_ = 0;
    has_placed_cuts_ = false;
    snap_frames_.clear();
    grid_ = {};
    plan_error_.clear();
    playback_.reset();
    copies_.clear();
    is_channel_ambiguous_ = has_stem_lane_ = is_played_ = false;
    cut_rows_.clear();
    first_measure_.clear();
    placement_blocked_.clear();
    lacks_room_for_start_ = false;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    is_lead_in_current_ = false;
#endif
    free_ids_.reset();
    const auto* chart = document.read_chart(source.chart.chart);
    if (chart && chart->source_family == format_family_t::bms) {
        const auto capacity = bms_wav_capacity(document, chart);
        free_ids_ = capacity.total - capacity.used;
    }
    is_bmson_ = chart && chart->source_family == format_family_t::bmson;
    if (chart) {
        playback_ = whole_playback_t::find(*chart, source.resource);
        copies_ = sound_copy_t::find_all(document, *chart, source.resource, playback_);
        is_played_ = plays_sound(*chart, source.resource);
    }
    if (is_bmson_) find_stem(document, *chart);
    existing_slices_ = find_made_slices(document, source.resource);
    plays_slices_ = chart && std::ranges::any_of(existing_slices_, [&](const auto& slice) { return plays_sound(*chart, slice.sound); });
    const bms_catalog_bindings_t names{document, chart};
    unnamed_slices_ = static_cast<std::size_t>(std::ranges::count_if(existing_slices_, [&](const auto& slice) {
        const auto sound = std::ranges::find(document.resources, slice.sound, &resource_entry_t::id);
        return names.wav_identifier(*sound).empty();
    }));
    start_ = find_start(document);
    read_midi_notes();
    if (!source.rate || !source.frames || awaits_recording()) {
        plan_error_ = missing_sound_message();
        return;
    }
    grid_ = build_audio_slicer_grid(draft_, chart, source.rate, source.frames - start_, source_row());
    for (auto& line : grid_.lines) line.frame += start_;
    if (follows_tempo_changes()) grid_.lines.clear();
    is_bms_grid_ = chart && chart->source_family == format_family_t::bms && draft_.tempo == ui::audio_slicer_tempo_t::chart;
    if (const auto planned = plan_cuts(document, chart); !planned) plan_error_ = planned.error();
    else if (chart) plan_placement(*chart);
}

auto runtime::audio_slicer_t::missing_sound_message() const -> std::string {
    if (draft_.tempo != ui::audio_slicer_tempo_t::midi) return "Select an available sound to slice.";
    if (!midi_) return "Choose a MIDI file first. The steps are below.";
    return draft_.cuts_recorded_notes() ? "Needs your recording of the notes. The steps are below."
                                        : "Select the part to cut. The steps are below.";
}

auto runtime::audio_slicer_t::find_start(const song_document_t& document) const -> std::uint64_t {
    const auto sound = std::ranges::find(document.resources, source_.resource, &resource_entry_t::id);
    if (sound == document.resources.end() || draft_.cuts_recorded_notes() || holds_start()) return 0;
    return sound->start_frame < source_.frames ? sound->start_frame : 0;
}

auto runtime::audio_slicer_t::aligned_start() const -> std::optional<std::uint64_t> {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_ || !content_->first_attack_frame || draft_.cuts_recorded_notes() || holds_start())
        return std::nullopt;
    const auto sound = *content_->first_attack_frame;
    if (sound == start_) return std::nullopt;
    const auto after = std::ranges::upper_bound(snap_frames_, sound + start_);
    const auto line = after == snap_frames_.begin() ? 0 : *std::prev(after) - start_;
    // An attack just ahead of its line belongs to that line.
    const auto early = source_.rate / 200;
    const bool is_early = after != snap_frames_.end() && *after - start_ - sound <= early;
    const auto start = is_early ? 0 : sound - line;
    if (start != start_) return start;
#endif
    return std::nullopt;
}

auto runtime::audio_slicer_t::first_note_frame() const -> std::optional<std::uint64_t> {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (content_) return content_->first_attack_frame;
#endif
    return std::nullopt;
}

auto runtime::audio_slicer_t::plan_cuts(const song_document_t& document, const chart_document_t* chart)
    -> result_t<void, std::string> {
    if (draft_.cuts_recorded_notes()) {
        const auto tempo = typed_tempo_t::from(draft_);
        if (!tempo) return std::unexpected(tempo.error());
        auto plan = midi_->build_plan(*tempo, source_.rate, source_.frames);
        if (!plan) return std::unexpected(plan.error());
        plan_ = std::move(*plan);
        return {};
    }
    auto plan = build_audio_slicer_plan(draft_, chart, source_.rate, source_.frames - start_, source_row());
    if (plan && !follows_tempo_changes())
        for (auto& range : plan->ranges) {
            range.begin_frame += start_;
            range.end_frame += start_;
            if (range.begin_frame > start_) snap_frames_.push_back(range.begin_frame);
        }
    if (draft_.cuts_whole_part()) {
        // A cut placed by hand lands on a note or on the grid.
        plan = plan_part_cuts();
        if (plan)
            for (const auto& range : plan->ranges | std::views::drop(1)) snap_frames_.push_back(range.begin_frame);
        std::ranges::sort(snap_frames_);
        const auto doubled = std::ranges::unique(snap_frames_);
        snap_frames_.erase(doubled.begin(), doubled.end());
    }
    const auto sound = std::ranges::find(document.resources, source_.resource, &resource_entry_t::id);
    if (sound != document.resources.end()) plan_ = build_placed_slicer_plan(sound->cut_frames, source_.frames, start_);
    has_placed_cuts_ = !plan_.ranges.empty();
    if (has_placed_cuts_) return {};
    if (!plan) return std::unexpected(plan.error());
    plan_ = std::move(*plan);
    return {};
}

auto runtime::audio_slicer_t::follows_tempo_changes() const -> bool {
    return draft_.cuts_whole_part() && midi_ && !midi_->phrase.tempo_changes.empty();
}

auto runtime::audio_slicer_t::plan_part_cuts() const -> result_t<audio_slice_plan_t, std::string> {
    if (!midi_) return std::unexpected("Choose the MIDI file of the part this sound plays.");
    if (const auto tempo = typed_tempo_t::from(draft_); !tempo) return std::unexpected(tempo.error());
    const auto cuts = midi_part()->cut_frames(draft_.chord_spread);
    if (cuts.size() > maximum_slicer_cuts) return std::unexpected("The MIDI file has too many notes to cut at.");
    auto plan = build_placed_slicer_plan(cuts, source_.frames, start_);
    if (plan.ranges.empty())
        return std::unexpected("No note of the MIDI file starts inside the sound. Check the BPM and the offset.");
    return plan;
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
        is_lead_in_current_ = false;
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
    const auto lead_in_end = keeps_lead_in() ? std::optional{start_} : std::nullopt;
    auto cuts = plan_.ranges;
    if (lead_in_end) cuts.insert(cuts.begin(), {0, *lead_in_end});
    content_request_t wanted{.source = std::move(source), .cuts = std::move(cuts),
        .skip_silence = settings.skip_silence, .reuse_repeats = settings.reuse_repeats && !cuts_stem(),
        .join_held = settings.join_held, .trim_tails = draft_.cuts_recorded_notes(), .lead_in_end = lead_in_end};
    if (content_request_ == wanted) return;
    content_.reset();
    content_error_.clear();
    content_request_.reset();
    // A cancelled reading may still occupy the job; the next frame asks again.
    content_job_.cancel();
    if (content_job_.request([&] { return wanted; }, generation_, &audio_slicer_t::read_content))
        content_request_ = std::move(wanted);
}

auto runtime::audio_slicer_t::lead_in_piece() const -> const audio::slice_event_t* {
    const bool has_lead_in = content_ && !content_->events.empty() && content_->events.front().range.begin_frame < start_;
    return has_lead_in ? &content_->events.front() : nullptr;
}

auto runtime::audio_slicer_t::find_lead_in(const chart_document_t& chart, std::uint64_t frames, std::uint64_t beat) const
    -> std::optional<lead_in_t> {
    if (existing_sounds().empty()) return lead_in_t::from(chart, frames, start_, source_.rate, beat);
    const auto length = start_ - existing_slices_.front().begin_frame;
    const auto row = row_before_sound(chart, length, source_.rate, beat);
    return row ? std::optional{lead_in_t{.row = *row, .frames = length}} : std::nullopt;
}

void runtime::audio_slicer_t::place_lead_in(const chart_document_t* chart) {
    if (is_lead_in_current_ || !content_) return;
    is_lead_in_current_ = true;
    lead_in_.reset();
    const auto* piece = lead_in_piece();
    if (piece && chart && places_sounds())
        lead_in_ = find_lead_in(*chart, start_ - piece->range.begin_frame,
                                replaces_copies() ? copies_.front().row : cut_rows_.front());
}
#endif

auto runtime::audio_slicer_t::keeps_lead_in() const -> bool {
    // A stem plays on from its first sample.
    return start_ && !draft_.cuts_recorded_notes() && (draft_.keep_lead_in || cuts_stem());
}

auto runtime::audio_slicer_t::keeps_sound_whole() const -> bool {
    return plan_.ranges.size() == 1 && start_ == 0 && !draft_.cuts_recorded_notes();
}

auto runtime::audio_slicer_t::existing_sounds() const -> std::vector<resource_id_t> {
    std::vector<resource_id_t> sounds;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_ || sound_count() != existing_slices_.size()) return sounds;
    const auto copies = sound_copies();
    for (std::size_t index = 0; index < copies.size(); ++index) {
        const auto& wanted = content_->sounds[index];
        for (std::size_t copy = 0; copy < copies[index]; ++copy) {
            const auto& existing = existing_slices_[sounds.size()];
            // The length of a lead-in follows from the place it got in a chart.
            const bool is_lead_in = wanted.end_frame <= start_;
            if (wanted.end_frame != existing.end_frame || (!is_lead_in && wanted.begin_frame != existing.begin_frame))
                return {};
            sounds.push_back(existing.sound);
        }
    }
#endif
    return sounds;
}

auto runtime::audio_slicer_t::is_already_sliced() const -> bool {
    if (existing_sounds().empty()) return false;
    // Notes of a MIDI file can start at another measure too.
    const bool has_place = replaces_copies() || draft_.cuts_recorded_notes() || !plays_slices_;
    return !has_place || bgm_events().empty();
}

auto runtime::audio_slicer_t::slice_label() const -> std::string {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (cuts_stem()) {
        const auto cuts = content_ ? stem_cut_count() : 0;
        if (!cuts) return has_stem_template() ? "New copies get these cuts" : "Use these cuts for new copies";
        const auto copies = static_cast<std::size_t>(std::ranges::count_if(copies_, [&](const auto& copy) {
            return !missing_rows(copy).empty();
        }));
        return "Cut " + (copies_.size() == 1 ? "the stem" : count_text(copies, "copy", "copies")) +
               " in the chart · " + count_text(cuts, "place", "places");
    }
    if (content_ && !keeps_sound_whole())
        return existing_sounds().empty() ? "Slice into " + count_text(sound_count(), "sound", "sounds")
                                         : "Place its " + count_text(sound_count(), "slice", "slices");
#endif
    return "Slice";
}

auto runtime::audio_slicer_t::stem_problem() const -> std::string {
    if (lacks_room_for_start_)
        return "The chart starts too soon to put the stem's Start there. Move the stem to a later measure first.";
    if (is_channel_ambiguous_)
        return "Several channels of the chart play this sound, so it cannot be cut as a stem. Choose Make sounds.";
    const auto cuts = stem_cut_count();
    if (cuts > maximum_bmson_sound_markers)
        return std::to_string(cuts) + " cuts, and one step makes at most " +
               std::to_string(maximum_bmson_sound_markers) + ". Use fewer cuts.";
    if (cuts || lacks_stem_template()) return {};
    if (!placement_blocked_.empty() && is_played_)
        return "New copies of the stem come with these cuts. " + placement_blocked_;
    return is_played_ ? "New copies of the stem come with these cuts. Clear cuts to choose others."
                           : "The stem comes with these cuts when you draw it in Compose. Clear cuts to choose others.";
}

auto runtime::audio_slicer_t::content_problem() const -> std::string {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_) return {};
    if (keeps_sound_whole())
        return "Nothing to cut: no line of the grid falls inside this sound. Use a finer grid, or double-click the waveform to cut there.";
    // Notes of a MIDI file have no other way into the chart than slicing again.
    if (cuts_stem() && !content_->events.empty()) return stem_problem();
    if (is_already_sliced())
        return "This sound already has these slices. To place them again, draw the sound in Compose.";
    const auto count = sound_count();
    if (auto problem = check_sound_count(count); !problem.empty()) return problem;
    const auto unnamed = existing_sounds().empty() ? count : unnamed_slices_;
    if (free_ids_ && places_sounds() && unnamed > *free_ids_)
        return count_text(unnamed, "sound needs", "sounds need") + " a WAV ID each, and the chart has " +
               std::to_string(*free_ids_) + " free. Use fewer cuts, or do not place the sounds in the chart.";
#endif
    return {};
}

// What the recorded notes do in the chart, and which of them the recording lacks.
auto runtime::audio_slicer_t::midi_message() const -> std::string {
    std::string message;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    message = sounds_message();
    if (!cut_rows_.empty()) message += " · plays " + count_text(midi_events().size(), "note", "notes");
    if (const auto silent = plan_.ranges.size() - content_->events.size())
        message += " · " + count_text(silent, "recorded note is", "recorded notes are") + " silent";
#endif
    return message;
}

auto runtime::audio_slicer_t::sounds_message() const -> std::string {
    if (existing_sounds().empty()) return count_text(sound_count(), "sound", "sounds");
    return "Uses the " + count_text(sound_count(), "slice", "slices") + " it has, no new sounds";
}

auto runtime::audio_slicer_t::stem_message() const -> std::string {
    if (stem_cut_count()) return "Cuts the stem where it plays, and every copy you draw later · no new files";
    const auto cuts = count_text(piece_frames().size(), "cut", "cuts");
    if (!is_played_) return cuts + " · draw the stem in Compose, and it comes down cut · no new files";
    return cuts + " for the copies you draw from now on · those in the chart stay as they are";
}

// What the pieces of the sound become, and where they go.
auto runtime::audio_slicer_t::pieces_message() const -> std::string {
    std::string message;
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    message = cuts_stem() ? stem_message() : sounds_message();
    if (const auto repeats = content_->events.size() - content_->sounds.size())
        message += " · " + count_text(repeats, "repeat reuses", "repeats reuse") + " them";
    if (lead_in_piece() && !cuts_stem())
        message += lead_in_ || !places_sounds() ? " · with its lead-in" : " · no room in the chart for the lead-in";
    if (replaces_copies() && copies_.size() > 1) message += " · in place of " + std::to_string(copies_.size()) + " copies";
    else if (!cuts_stem() && !first_measure_.empty()) message += " · in BGM from " + first_measure_;
    std::uint64_t silent{};
    for (const auto& range : content_->silences) silent += range.end_frame - range.begin_frame;
    if (silent * 10 >= source_.rate) message += silence_text(static_cast<double>(silent) / source_.rate);
    if (!cuts_stem() && existing_sounds().empty()) message += " · one WAV each on export";
#endif
    return message;
}

auto runtime::audio_slicer_t::plan_message() const -> std::string {
    if (!plan_error_.empty()) return plan_error_;
    auto message = count_text(plan_.ranges.size(), "slice", "slices");
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (!content_error_.empty()) return content_error_;
    if (content_) {
        if (auto problem = content_problem(); !problem.empty()) return problem;
        message = draft_.cuts_recorded_notes() ? midi_message() : pieces_message();
        if (!draft_.cuts_recorded_notes() && !cuts_stem() && !places_sounds())
            message += is_bmson_ && is_played_ ? " · draw the sound in an ordinary BGM column to place them"
                                               : " · draw the sound in Compose to place them";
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
                               &event == lead_in_piece() ? kind_t::lead_in : event.is_repeat ? kind_t::repeat : kind_t::sound});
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
    place_lead_in(session.document.read_chart(source_.chart.chart));
    available_ = content_ && content_problem().empty();
#endif

    auto& view = audio.slicer;
    view.cut_frames.clear();
    for (const auto& range : plan_.ranges)
        if (range.begin_frame > start_) view.cut_frames.push_back(range.begin_frame);
    view.start_frame = start_;
    view.aligned_start_frame = aligned_start();
    view.first_note_frame = first_note_frame();
    view.has_placed_cuts = has_placed_cuts_;
    view.snap_frames = snap_frames_;
    populate_pieces(view);
    populate_grid(view.grid);
    view.message = plan_message();
    view.slice_label = slice_label();
    view.midi = midi_view_;
    view.midi.awaits_recording = awaits_recording();
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    if (const auto part = midi_part(); part && content_ && content_->first_attack_frame)
        view.midi.aligned_offset = part->aligned_offset(*content_->first_sound_frame, *content_->first_attack_frame,
                                                        draft_.chord_spread);
#endif
    const auto charts = session.document.read_charts();
    const auto* chart = charts.size() > 1 ? session.document.read_chart(source_.chart.chart) : nullptr;
    view.placement = {.blocked = placement_blocked_, .difficulty = chart ? chart->metadata.name : std::string{}, .offers_stem = offers_stem(), .copies = copies_.size(),
                      .missing_cuts = available_ ? stem_cut_count() : 0, .is_cut_stem = playback_ && playback_->is_cut_stem()};
    view.draft = draft_;
    view.plan_key = plan_key_;
    view.can_slice = available_;
}
}
