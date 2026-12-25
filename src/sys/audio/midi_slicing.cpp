#include "sys/audio/midi_slicing.h"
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

auto midi_slicing_t::open(const std::filesystem::path& path) -> result_t<midi_slicing_t, std::string> {
    std::error_code error;
    if (std::filesystem::file_size(path, error) > maximum_midi_file_bytes && !error)
        return std::unexpected("The MIDI file is too large.");
    std::ifstream file{path, std::ios::binary};
    const std::string bytes{std::istreambuf_iterator{file}, {}};
    if (!file) return std::unexpected("The MIDI file could not be read.");
    auto phrase = midi_phrase_t::from(std::as_bytes(std::span{bytes}));
    if (!phrase) return std::unexpected(std::move(phrase.error()));
    const auto name = path.filename().u8string();
    return midi_slicing_t{.name = {name.begin(), name.end()}, .phrase = std::move(*phrase)};
}

void midi_slicing_t::divide(const ui::audio_slicer_settings_t& settings) {
    division = midi_division_t::from(phrase,
        {.tail_beats = settings.tail_beats, .overlap_repeats = settings.overlap_repeats});
}

auto midi_slicing_t::save(const std::filesystem::path& path, const typed_tempo_t& tempo) const
    -> result_t<void, std::string> {
    auto recording = division.recording;
    recording.beats_per_minute = static_cast<double>(tempo.beats_per_minute.numerator) /
                                 static_cast<double>(tempo.beats_per_minute.denominator);
    auto file = prepared_atomic_file_t::from(path, recording.to_bytes(), maximum_midi_file_bytes);
    if (!file) return std::unexpected(std::move(file.error()));
    return file->publish();
}

auto midi_slicing_t::build_plan(const typed_tempo_t& tempo, std::uint32_t rate, std::uint64_t frames) const
    -> result_t<audio_slice_plan_t, std::string> {
    const auto frames_per_tick = 60.0 * rate * static_cast<double>(tempo.beats_per_minute.denominator) /
                                 static_cast<double>(tempo.beats_per_minute.numerator) / phrase.ticks_per_beat;
    const auto offset = static_cast<double>(tempo.offset_seconds.numerator) * rate /
                        static_cast<double>(tempo.offset_seconds.denominator);
    const auto frame_at = [&](std::uint64_t tick) {
        const auto frame = std::round(offset + static_cast<double>(tick) * frames_per_tick);
        return static_cast<std::uint64_t>(std::clamp(frame, 0.0, static_cast<double>(frames)));
    };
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

auto midi_slicing_t::summary() const -> std::string {
    return name + " · " + std::to_string(phrase.notes.size()) + " notes, " +
           std::to_string(division.recording.notes.size()) + " to record";
}

} // namespace wormedit::sys
