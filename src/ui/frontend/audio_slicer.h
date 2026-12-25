#pragma once
#include <wormedit/core/midi_division_types.h>
#include <wormedit/core/vocabulary.h>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace wormedit::ui {
// Where the cuts come from: a grid at the chart's or a typed tempo, or the notes of a MIDI file.
enum class audio_slicer_tempo_t : std::uint8_t { chart, typed, midi };

struct audio_slicer_settings_t {
    audio_slicer_tempo_t tempo{audio_slicer_tempo_t::chart};
    // Cuts per whole note: 16 cuts sixteenth notes.
    std::uint32_t division{16};
    // The typed tempo, also of a recording made from a MIDI file. The offset is where its first
    // beat falls in the sound.
    std::string bpm{"120"}, offset{"0"};
    bool skip_silence{true};
    bool reuse_repeats{true};
    bool join_held{false};
    // What sounds before Start, such as a reverse reverb, gets a slice of its own.
    bool keep_lead_in{true};
    bool place_in_chart{true};
    // For a MIDI file: which of its notes to record and how, and the measure it starts at (empty:
    // the chart's first).
    midi_division_options_t midi;
    std::string start_measure;
    auto operator==(const audio_slicer_settings_t&) const -> bool = default;
};
struct audio_slicer_plan_key_t {
    std::uint64_t generation{};
    auto operator==(const audio_slicer_plan_key_t&) const -> bool = default;
};
// Plays part of the selected sound.
struct audio_slicer_audition_t {
    resource_id_t resource;
    std::uint64_t begin_frame{};
    std::uint64_t end_frame{};
};
// Replaces the cuts stored on the selected sound; none hands the sound back to the grid.
struct audio_cuts_edit_t {
    resource_id_t resource;
    std::uint64_t document_revision{};
    std::vector<std::uint64_t> cut_frames;
    // Where the first slice begins; empty leaves it where it is.
    std::optional<std::uint64_t> start_frame{};
};
// Reads the notes of a MIDI file, or writes those that need recording.
struct audio_midi_open_t {
    std::string path;
};
struct audio_midi_save_t {
    std::string path;
};
// An edited draft, a request to slice the plan the user is looking at, one piece to hear, moved cuts,
// or a MIDI file.
using audio_slicer_action_t =
    std::variant<audio_slicer_settings_t, audio_slicer_plan_key_t, audio_slicer_audition_t, audio_cuts_edit_t,
                 audio_midi_open_t, audio_midi_save_t>;

enum class audio_slicer_piece_kind_t : std::uint8_t { sound, repeat, silence, lead_in };
struct audio_slicer_piece_t {
    std::uint64_t begin_frame{};
    std::uint64_t end_frame{};
    audio_slicer_piece_kind_t kind{audio_slicer_piece_kind_t::sound};
    auto operator==(const audio_slicer_piece_t&) const -> bool = default;
};

// The measures and beats behind a waveform.
struct audio_grid_line_t {
    std::uint64_t frame{};
    std::uint64_t measure_number{}; // of the measure it starts, from 1; 0 on beats
    auto operator==(const audio_grid_line_t&) const -> bool = default;
};
struct audio_grid_view_t {
    std::vector<audio_grid_line_t> lines;
    // A standard measure at the tempo the sound starts with; 0 without a tempo.
    double frames_per_measure{};
    bool bms_measure_labels{};
};

// The open MIDI file, and which of its notes to record.
struct audio_midi_view_t {
    struct note_t {
        std::uint64_t begin_frame{}, end_frame{};
        std::uint8_t pitch{}, velocity{};
        std::size_t recorded_note{}; // the note to record that stands for it, by index
        auto operator==(const note_t&) const -> bool = default;
    };
    struct roll_t {
        std::vector<note_t> notes; // by begin
        std::uint64_t end_frame{};
    };
    // How many notes of the file a recorded note plays, with how many copies for repeats that overlap.
    struct use_t {
        std::size_t notes{}, sounds{};
        auto operator==(const use_t&) const -> bool = default;
    };
    std::string summary; // names the file; empty without one
    // Empty without a tempo. The recording starts late by the offset and ends with the last note's tail.
    roll_t file, recording;
    std::vector<use_t> uses; // one per note to record
    double frames_per_beat{};
    std::uint32_t sample_rate{}; // of the selected sound, or a common one
};

struct audio_slicer_view_t {
    // The notes of a MIDI file decide their own cuts.
    [[nodiscard]] auto can_place_cuts() const -> bool { return draft.tempo != audio_slicer_tempo_t::midi; }
    [[nodiscard]] auto cuts_stem() const -> bool { return placement.in_stem && draft.place_in_chart; }
    // The events of a BMSON stem that is already cut hold it in place.
    [[nodiscard]] auto can_move_start() const -> bool { return can_place_cuts() && !(cuts_stem() && placement.is_cut_stem); }

    audio_grid_view_t grid;
    // Where the first slice begins. The grid and the proposed cuts count from here.
    std::uint64_t start_frame{};
    // The start that puts the first note on the grid line before it; empty while it is there.
    std::optional<std::uint64_t> aligned_start_frame;
    // Where the first note is struck, after a gap or a swell in front of it. Start snaps to it.
    std::optional<std::uint64_t> first_note_frame;
    // The cuts after the start, and once the audio has been read, the pieces they leave.
    std::vector<std::uint64_t> cut_frames;
    // The cuts are the author's own, stored on the sound, and not what the grid proposes.
    bool has_placed_cuts{};
    // The grid's cuts, where a cut placed by hand lands.
    std::vector<std::uint64_t> snap_frames;
    std::vector<audio_slicer_piece_t> pieces;
    std::string message;
    std::string slice_label;
    audio_midi_view_t midi;
    // How a slice reaches the selected chart.
    struct placement_t {
        // Why it cannot; empty when it can.
        std::string blocked;
        // The chart plays this stem's own audio, so cutting it adds no sounds.
        bool in_stem{};
        bool is_cut_stem{};
    } placement;
    audio_slicer_settings_t draft;
    std::optional<audio_slicer_plan_key_t> plan_key;
    bool can_slice{};
};
} // namespace wormedit::ui
