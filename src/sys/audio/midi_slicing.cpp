#include "sys/audio/midi_slicing.h"
#include "core/text_util.h"
#include <wormedit/core/atomic_file_storage.h>
#include <wormedit/core/numeric_text.h>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <utility>

namespace wormedit::sys {
namespace {

// Measure `number` of the chart, counted from 0. Past the end the measures are standard ones.
auto row_of_measure(const chart_document_t& chart, const measure_index_t& measures, std::uint64_t number)
    -> std::uint64_t {
    if (number < measures.entries.size()) return measures.entries[number].absolute_begin_row;
    return measures.total_rows + (number - measures.entries.size()) * chart.divisions_per_standard_measure;
}

auto parse_start_measure(const chart_document_t& chart, std::string_view text) -> std::optional<std::uint64_t> {
    constexpr std::uint32_t maximum_measure = 99'999;
    if (text.empty()) return 0;
    const std::uint32_t first = chart.source_family == format_family_t::bms ? 0 : 1;
    std::uint32_t number{};
    if (!parse_integer(text, number) || number < first || number > maximum_measure) return std::nullopt;
    return number - first;
}

// Where the ticks of a phrase are in a recording of it.
struct recording_scale_t {
    [[nodiscard]] static auto from(const typed_tempo_t& tempo, std::uint32_t rate, std::uint32_t ticks_per_beat)
        -> recording_scale_t {
        return {.frames_per_tick = tempo.frames_per_beat(rate) / ticks_per_beat, .offset = tempo.offset_frames(rate)};
    }
    // Past the largest frame any sound has it stays there.
    [[nodiscard]] auto frame_at(std::uint64_t tick) const -> std::uint64_t {
        constexpr double maximum_frame = 1.0e15;
        return static_cast<std::uint64_t>(
            std::clamp(std::round(offset + static_cast<double>(tick) * frames_per_tick), 0.0, maximum_frame));
    }
    double frames_per_tick{}, offset{};
};

} // namespace

auto typed_tempo_t::from(const ui::audio_slicer_settings_t& settings) -> result_t<typed_tempo_t, std::string> {
    constexpr std::int64_t maximum_bpm_numerator = std::int64_t{1} << 40;
    const auto bpm = parse_exact_decimal(settings.bpm);
    const auto offset = parse_exact_decimal(settings.offset);
    if (!bpm || bpm->numerator <= 0 || bpm->numerator > maximum_bpm_numerator)
        return std::unexpected("Enter a positive BPM.");
    if (!offset) return std::unexpected("Enter the offset in seconds.");
    return typed_tempo_t{.beats_per_minute = {static_cast<std::uint64_t>(bpm->numerator), bpm->denominator},
                         .offset_seconds = *offset};
}

auto typed_tempo_t::frames_per_beat(std::uint32_t rate) const -> double {
    return 60.0 * rate * static_cast<double>(beats_per_minute.denominator) / static_cast<double>(beats_per_minute.numerator);
}

auto typed_tempo_t::offset_frames(std::uint32_t rate) const -> double {
    return static_cast<double>(offset_seconds.numerator) * rate / static_cast<double>(offset_seconds.denominator);
}

auto midi_slicing_t::open(const std::filesystem::path& path) -> result_t<midi_slicing_t, std::string> {
    std::error_code error;
    if (std::filesystem::file_size(path, error) > maximum_midi_file_bytes && !error)
        return std::unexpected("The MIDI file is too large.");
    std::ifstream file{path, std::ios::binary};
    const std::string bytes{std::istreambuf_iterator{file}, {}};
    if (!file) return std::unexpected("The MIDI file could not be read.");
    auto phrase = midi_phrase_t::from(std::as_bytes(std::span{bytes}));
    if (!phrase) return std::unexpected(std::move(phrase.error()));
    return midi_slicing_t{.name = text_util::path_utf8(path.filename()), .phrase = std::move(*phrase)};
}

void midi_slicing_t::divide(const ui::audio_slicer_settings_t& settings) {
    division = midi_division_t::from(phrase, settings.midi);
}

auto midi_slicing_t::recording_file(const typed_tempo_t& tempo) const -> std::string {
    auto recording = division.recording;
    recording.beats_per_minute = static_cast<double>(tempo.beats_per_minute.numerator) /
                                 static_cast<double>(tempo.beats_per_minute.denominator);
    return recording.to_bytes();
}

auto midi_slicing_t::save(const std::filesystem::path& path, const typed_tempo_t& tempo) const
    -> result_t<void, std::string> {
    auto file = prepared_atomic_file_t::from(path, recording_file(tempo), maximum_midi_file_bytes);
    if (!file) return std::unexpected(std::move(file.error()));
    return file->publish();
}

auto midi_slicing_t::build_plan(const typed_tempo_t& tempo, std::uint32_t rate, std::uint64_t frames) const
    -> result_t<audio_slice_plan_t, std::string> {
    const auto scale = recording_scale_t::from(tempo, rate, phrase.ticks_per_beat);
    const auto frame_at = [&](std::uint64_t tick) { return std::min(frames, scale.frame_at(tick)); };
    const auto& notes = division.recording.notes;
    audio_slice_plan_t plan;
    for (std::size_t index = 0; index < notes.size(); ++index) {
        const auto next = index + 1 < notes.size() ? notes[index + 1].tick : division.end_tick;
        plan.ranges.push_back({frame_at(notes[index].tick), frame_at(next)});
        if (plan.ranges.back().begin_frame < plan.ranges.back().end_frame) continue;
        return std::unexpected("The recording ends before note " + std::to_string(index + 1) + " of " +
                               std::to_string(notes.size()) + ". Check the BPM, the offset and the sound.");
    }
    return plan;
}

auto midi_slicing_t::build_rows(const chart_document_t& chart, std::string_view start_measure) const
    -> result_t<std::vector<std::uint64_t>, std::string> {
    const auto measures = measure_index_t::from(chart);
    const auto number = parse_start_measure(chart, start_measure);
    if (!measures) return std::unexpected("The chart's measures have errors, so notes cannot be placed in it.");
    if (!number) return std::unexpected("Enter the number of the measure where the phrase starts.");
    const auto start = row_of_measure(chart, *measures, *number);
    const auto rows_per_tick = static_cast<double>(chart.divisions_per_standard_measure) / (4.0 * phrase.ticks_per_beat);
    std::vector<std::uint64_t> rows;
    rows.reserve(phrase.notes.size());
    for (const auto& note : phrase.notes)
        rows.push_back(start + static_cast<std::uint64_t>(std::llround(static_cast<double>(note.tick) * rows_per_tick)));
    return rows;
}

auto midi_slicing_t::build_view(const typed_tempo_t& tempo, std::uint32_t rate) const -> ui::audio_midi_view_t {
    const auto scale = recording_scale_t::from(tempo, rate, phrase.ticks_per_beat);
    const recording_scale_t file_scale{.frames_per_tick = scale.frames_per_tick};
    const auto view_of = [](const midi_note_t& note, const recording_scale_t& at, std::size_t recorded) {
        return ui::audio_midi_view_t::note_t{.begin_frame = at.frame_at(note.tick), .end_frame = at.frame_at(note.tick + note.length),
                                             .pitch = note.pitch, .velocity = note.velocity, .group = recorded};
    };
    ui::audio_midi_view_t view{.summary = summary(), .recording = {.end_frame = scale.frame_at(division.end_tick)},
        .frames_per_beat = scale.frames_per_tick * phrase.ticks_per_beat, .sample_rate = rate};
    for (std::size_t index = 0; index < phrase.notes.size(); ++index) {
        view.file.notes.push_back(view_of(phrase.notes[index], file_scale, division.uses[index].recorded_note));
        view.file.end_frame = std::max(view.file.end_frame, view.file.notes.back().end_frame);
    }
    for (std::size_t index = 0; index < division.recording.notes.size(); ++index) {
        view.recording.notes.push_back(view_of(division.recording.notes[index], scale, index));
        view.uses.push_back({.notes = division.plays[index], .sounds = division.voices[index]});
    }
    return view;
}

auto midi_slicing_t::summary() const -> std::string {
    return name + " · " + std::to_string(phrase.notes.size()) + " notes, " +
           std::to_string(division.recording.notes.size()) + " to record";
}

} // namespace wormedit::sys
