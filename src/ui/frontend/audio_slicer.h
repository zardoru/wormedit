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

// What the selected sound is to a MIDI file: a recording of the notes the slicer asked for, or of the
// whole part as the song plays it, which is cut where its notes start.
enum class audio_midi_sound_t : std::uint8_t { recorded_notes, whole_part };

struct audio_slicer_settings_t {
    [[nodiscard]] auto cuts_recorded_notes() const -> bool {
        return tempo == audio_slicer_tempo_t::midi && midi_sound == audio_midi_sound_t::recorded_notes;
    }
    [[nodiscard]] auto cuts_whole_part() const -> bool {
        return tempo == audio_slicer_tempo_t::midi && midi_sound == audio_midi_sound_t::whole_part;
    }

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
    // In a BMSON chart: slices become sounds instead of cuts of the stem.
    bool makes_sounds{};
    audio_midi_sound_t midi_sound{audio_midi_sound_t::recorded_notes};
    // For the whole part: notes that start less than this many beats apart make one cut.
    rational_t chord_spread{1, 16};
    // For recorded notes: which to record and how, and the measure the file starts at (empty: the
    // chart's first).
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
// Stops the sound that plays, and leaves Compose's playback alone.
struct audio_slicer_stop_t {};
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
// Takes a sound for the recording of the notes that were to be recorded.
struct audio_midi_recording_t {
    resource_id_t resource;
};
// An edited draft, a request to slice the plan the user is looking at, one piece to hear or to stop, moved cuts,
// or a MIDI file and its recording.
using audio_slicer_action_t =
    std::variant<audio_slicer_settings_t, audio_slicer_plan_key_t, audio_slicer_audition_t, audio_slicer_stop_t,
                 audio_cuts_edit_t, audio_midi_open_t, audio_midi_save_t, audio_midi_recording_t>;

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

// The open MIDI file, and which of its notes to record. Over a whole part, its notes as the sound has
// them and no recording.
struct audio_midi_view_t {
    struct note_t {
        std::uint64_t begin_frame{}, end_frame{};
        std::uint8_t pitch{}, velocity{};
        std::size_t group{}; // the note to record that stands for it, or the cut it makes, by index
        auto operator==(const note_t&) const -> bool = default;
    };
    struct roll_t {
        std::vector<note_t> notes; // by begin
        std::uint64_t end_frame{};
    };
    // How many notes of the file a group has, with how many copies for repeats that overlap.
    struct use_t {
        std::size_t notes{}, sounds{};
        auto operator==(const use_t&) const -> bool = default;
    };
    std::string summary; // names the file; empty without one
    // Empty without a tempo. The recording starts late by the offset and ends with the last note's tail.
    roll_t file, recording;
    std::vector<use_t> uses; // one per group
    // Over a whole part, the offset that puts the file's first note on the first one heard; empty while it is there.
    std::string aligned_offset;
    double frames_per_beat{};
    std::uint32_t sample_rate{}; // of the selected sound, or a common one
    // The selected sound is not the one that was taken for the recording of these notes.
    bool awaits_recording{};
    // The file the notes to record were saved to, and whether they are other notes by now.
    std::string saved_name;
    bool is_saved_outdated{};
};

struct audio_slicer_view_t {
    // A recording of single notes is cut between them and nowhere else.
    [[nodiscard]] auto can_place_cuts() const -> bool { return !draft.cuts_recorded_notes(); }
    // The notes of the MIDI file that the selected sound plays; none on a grid.
    [[nodiscard]] auto notes_of_sound() const -> const audio_midi_view_t::roll_t& {
        static const audio_midi_view_t::roll_t none;
        if (draft.tempo != audio_slicer_tempo_t::midi) return none;
        return draft.cuts_whole_part() ? midi.file : midi.recording;
    }
    // The slices are cuts of the stem, for the copies drawn later and, if wanted, those in the chart.
    [[nodiscard]] auto cuts_stem() const -> bool { return placement.offers_stem && !draft.makes_sounds; }
    // The events of a BMSON stem that is already cut hold it in place.
    [[nodiscard]] auto can_move_start() const -> bool {
        return can_place_cuts() && !(cuts_stem() && draft.place_in_chart && placement.is_cut_stem);
    }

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
        // The difficulty that gets them, when the project has several.
        std::string difficulty;
        // The chart can play parts of this recording, so cutting it needs no new sounds.
        bool offers_stem{};
        // How many copies of the sound in the chart can be cut or replaced, and how many cuts a stem's still lack.
        std::size_t copies{}, missing_cuts{};
        bool is_cut_stem{}; // the only copy, which has cuts
    } placement;
    audio_slicer_settings_t draft;
    std::optional<audio_slicer_plan_key_t> plan_key;
    bool can_slice{};
};
} // namespace wormedit::ui
