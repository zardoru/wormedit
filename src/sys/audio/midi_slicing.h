#pragma once
#include "ui/frontend/audio_slicer.h"
#include <wormedit/core/audio_slicer.h>
#include <wormedit/core/document.h>
#include <wormedit/core/midi_phrase.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::sys {

// The tempo typed in the slicer, instead of the chart's.
struct typed_tempo_t {
    [[nodiscard]] static auto from(const ui::audio_slicer_settings_t& settings) -> result_t<typed_tempo_t, std::string>;

    [[nodiscard]] auto frames_per_beat(std::uint32_t rate) const -> double;
    [[nodiscard]] auto offset_frames(std::uint32_t rate) const -> double;

    rational_t beats_per_minute;
    signed_rational_t offset_seconds; // where the first beat falls in the sound
};

// A MIDI phrase whose instrument is recorded one note at a time (the bmhelper workflow): the notes
// that sound alike are recorded once, and each cut of that recording plays for all of them.
struct midi_slicing_t {
    [[nodiscard]] static auto open(const std::filesystem::path& path) -> result_t<midi_slicing_t, std::string>;
    // Decides anew which notes to record.
    void divide(const ui::audio_slicer_settings_t& settings);
    // The notes to record, as a MIDI file.
    [[nodiscard]] auto recording_file(const typed_tempo_t& tempo) const -> std::string;
    // Writes them.
    [[nodiscard]] auto save(const std::filesystem::path& path, const typed_tempo_t& tempo) const
        -> result_t<void, std::string>;

    // Where the recorded notes are in a recording: one range per note, in order.
    [[nodiscard]] auto build_plan(const typed_tempo_t& tempo, std::uint32_t rate, std::uint64_t frames) const
        -> result_t<audio_slice_plan_t, std::string>;
    // The chart row each note of the phrase plays on when the phrase starts at a measure, numbered
    // as the chart numbers it. Without a number it starts with the chart.
    [[nodiscard]] auto build_rows(const chart_document_t& chart, std::string_view start_measure) const
        -> result_t<std::vector<std::uint64_t>, std::string>;
    // The notes of the file, and those to record as they are in a recording at `rate`.
    [[nodiscard]] auto build_view(const typed_tempo_t& tempo, std::uint32_t rate) const -> ui::audio_midi_view_t;
    [[nodiscard]] auto summary() const -> std::string;

    std::string name; // of the file
    midi_phrase_t phrase;
    midi_division_t division;
};

} // namespace wormedit::sys
