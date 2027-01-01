#pragma once
#include "sys/audio/midi_part.h"
#include "sys/audio/midi_slicing.h"
#include "ui/frontend/audio_slicer.h"
#include <wormedit/core/async_job.h>
#include <wormedit/core/audio_slicer.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/sound_import.h>
#include <wormedit/core/sound_pieces.h>
#include <wormedit/core/workspace.h>
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include "sys/audio/audio_source_registration.h"
#include <wormedit/audio/slice_content.h>
#endif

namespace wormedit::ui { struct audio_slices_view_t; }

namespace wormedit::sys {
class compose_auditions_t;
class sdl_audition_output_t;

// Where a chart starts to play a whole recording, when it does so exactly once.
struct whole_playback_t {
    [[nodiscard]] static auto find(const chart_document_t&, resource_id_t) -> std::optional<whole_playback_t>;

    [[nodiscard]] auto is_stem() const -> bool { return !stem_rows.empty(); }
    // A stem's later events hold it in place, so its start cannot move.
    [[nodiscard]] auto is_cut_stem() const -> bool { return stem_rows.size() > 1; }

    std::vector<object_id_t> events; // in the BGM area
    std::uint64_t row{};
    // A BMSON stem's events, which start or continue the recording. Empty in other charts.
    std::vector<std::uint64_t> stem_rows;
};

// A place where the BGM of a chart plays a sound from its start, and can play its slices instead. A
// BMSON chart can also cut it there.
struct sound_copy_t {
    // The copies of a sound that have no cuts yet; with a single copy that one, cut or not.
    [[nodiscard]] static auto find_all(const song_document_t&, const chart_document_t&, resource_id_t,
                                       const std::optional<whole_playback_t>&) -> std::vector<sound_copy_t>;
    std::vector<object_id_t> events; // in the BGM area
    std::uint64_t row{};
    std::vector<std::uint64_t> taken_rows; // where a stem has events already
    std::optional<std::uint64_t> end_row; // where the sound starts again
    std::vector<std::uint64_t> cut_rows{}; // one per cut of the plan
};

// The cuts for one sound. `chart` supplies the grid unless the settings type a tempo. The sound
// starts at `source_row`, or with the song audio.
[[nodiscard]] auto build_audio_slicer_plan(const ui::audio_slicer_settings_t&, const chart_document_t* chart,
    std::uint32_t rate, std::uint64_t frames, std::optional<std::uint64_t> source_row = {})
    -> result_t<audio_slice_plan_t, std::string>;
// The same for the cuts stored on a sound whose slices begin at `start`. Cuts past its end are left
// out; empty without any.
[[nodiscard]] auto build_placed_slicer_plan(std::span<const std::uint64_t> cut_frames, std::uint64_t frames,
    std::uint64_t start = 0) -> audio_slice_plan_t;
// The measures and beats of the same tempo; empty when the settings give none.
[[nodiscard]] auto build_audio_slicer_grid(const ui::audio_slicer_settings_t&, const chart_document_t* chart,
    std::uint32_t rate, std::uint64_t frames, std::optional<std::uint64_t> source_row = {}) -> source_grid_t;

namespace runtime {
class audio_slicer_t {
public:
    // The open project the view shows.
    struct session_t {
        const song_document_t& document;
        const std::filesystem::path& asset_base;
    };

    explicit audio_slicer_t(task_scheduler_t&, notification_sink_t = notification_sink_t::muted());
    void revise_draft(const ui::audio_slicer_settings_t&);
    void open_midi(const ui::audio_midi_open_t&);
    void save_midi(const ui::audio_midi_save_t&);
    void use_recording(const ui::audio_midi_recording_t&);
    // Applies the plan the author looked at as one edit: a BMSON stem is cut where it plays, or every
    // piece becomes a sound. Neither writes a file.
    void slice(document_history_t&, workspace_controller_t&, ui::audio_slicer_plan_key_t);
    void populate(ui::audio_slices_view_t&, const session_t&);
    void dispatch(const ui::audio_slicer_action_t&, document_history_t&, workspace_controller_t&,
                  compose_auditions_t&, sdl_audition_output_t*);
private:
    notification_sink_t notifications_;
    struct source_t {
        [[nodiscard]] static auto from(const ui::audio_slices_view_t&) -> source_t;
        chart_stamp_t chart;
        resource_id_t resource;
        asset_id_t asset;
        std::uint32_t rate{};
        std::uint64_t frames{};
        auto operator==(const source_t&) const -> bool = default;
    };
    void rebuild_plan(const source_t&, const song_document_t&);
    // Where the slices of the read sound begin: 0 where the start stored on it does not apply.
    [[nodiscard]] auto find_start(const song_document_t&) const -> std::uint64_t;
    // The start that moves the first note onto the grid line before it; empty while it is there.
    [[nodiscard]] auto aligned_start() const -> std::optional<std::uint64_t>;
    [[nodiscard]] auto first_note_frame() const -> std::optional<std::uint64_t>;
    // Fills plan_ with the cuts for the read sound, or returns why there are none.
    [[nodiscard]] auto plan_cuts(const song_document_t&, const chart_document_t*) -> result_t<void, std::string>;
    void plan_placement(const chart_document_t&);
    // The audio in front of the start is wanted: it becomes a slice of its own.
    [[nodiscard]] auto keeps_lead_in() const -> bool;
    // The only copy of the stem moves, so that the start takes its place, and is then cut.
    [[nodiscard]] auto recuts_copy() const -> bool { return cuts_copies() && playback_ && start_; }
    // How many cuts the copies in the chart get, the one at a start included.
    [[nodiscard]] auto stem_cut_count() const -> std::size_t { return stem_cut_rows().size() + (recuts_copy() ? 1 : 0); }
    // Cuts placed by hand are the stem's as soon as they are placed, so nothing is left to keep.
    [[nodiscard]] auto has_stem_template() const -> bool;
    // The copies drawn from now on do not come with these cuts yet.
    [[nodiscard]] auto lacks_stem_template() const -> bool;
    // The draft, less what does not apply to cuts placed by hand.
    [[nodiscard]] auto effective_settings() const -> ui::audio_slicer_settings_t;
    [[nodiscard]] auto offers_stem() const -> bool { return is_bmson_ && !draft_.cuts_recorded_notes(); }
    // The slices are cuts of a stem and not sounds.
    [[nodiscard]] auto cuts_stem() const -> bool { return offers_stem() && !draft_.makes_sounds; }
    [[nodiscard]] auto changes_copies() const -> bool {
        return !draft_.cuts_recorded_notes() && draft_.place_in_chart && !copies_.empty();
    }
    [[nodiscard]] auto cuts_copies() const -> bool { return changes_copies() && cuts_stem(); }
    // New sounds play where the chart has the stem now.
    [[nodiscard]] auto replaces_copies() const -> bool { return changes_copies() && !cuts_stem(); }
    [[nodiscard]] auto places_sounds() const -> bool { return !cut_rows_.empty() || replaces_copies(); }
    // The cuts of the only copy hold the stem in place, so its start cannot move.
    [[nodiscard]] auto holds_start() const -> bool { return cuts_copies() && playback_ && playback_->is_cut_stem(); }
    // Where the chart starts to play the sound, if it does.
    [[nodiscard]] auto source_row() const -> std::optional<std::uint64_t>;
    void find_stem(const song_document_t&, const chart_document_t&);
    void plan_copies(const chart_document_t&);
    // Why the slices cannot go where the chart plays the sound; empty when they can.
    [[nodiscard]] auto copies_problem() const -> std::string;
    void cut_stem(document_history_t&, workspace_controller_t&);
    void add_slices(document_history_t&, workspace_controller_t&);
    void place_slices(document_history_t&, workspace_controller_t&, std::span<const resource_id_t> sounds);
    void publish(document_history_t&, workspace_controller_t&, const document_command_result_t&, std::string_view success);
    // The BGM events that the sounds take over from.
    [[nodiscard]] auto replaced_events() const -> std::vector<object_id_t>;
    // Where the slices play; empty when they are not placed in the chart.
    [[nodiscard]] auto bgm_events() const -> std::vector<imported_sound_event_t>;
    // Only the user knows which sound is a recording of the notes, so none is taken for it unasked.
    [[nodiscard]] auto awaits_recording() const -> bool {
        return draft_.cuts_recorded_notes() && (!midi_ || recording_ != source_.resource);
    }
    // What the author has to do before there is a sound to cut.
    [[nodiscard]] auto missing_sound_message() const -> std::string;
    // Decides which notes to record, or where a whole part is cut, and shows them.
    void read_midi_notes();
    // The open MIDI file over the read sound, when that is a whole part. Borrows the file.
    [[nodiscard]] auto midi_part() const -> std::optional<midi_part_t>;
    // The tempo typed is only the first of the file's, so its grid would not fit.
    [[nodiscard]] auto follows_tempo_changes() const -> bool;
    // The proposed cuts of a whole part: one per chord.
    [[nodiscard]] auto plan_part_cuts() const -> result_t<audio_slice_plan_t, std::string>;
    [[nodiscard]] auto midi_events() const -> std::vector<imported_sound_event_t>;
    // How many copies each audible sound needs, for repeats that overlap.
    [[nodiscard]] auto sound_copies() const -> std::vector<std::size_t>;
    // The sounds that slicing adds, copies included.
    [[nodiscard]] auto sound_count() const -> std::size_t;
    // Which of the plan's cuts a piece starts at.
    [[nodiscard]] auto cut_of(std::uint64_t begin_frame) const -> std::size_t;
    // The chart rows where a copy of the stem, or all of them, get a new event.
    [[nodiscard]] auto missing_rows(const sound_copy_t&) const -> std::vector<std::uint64_t>;
    [[nodiscard]] auto stem_cut_rows() const -> std::vector<std::uint64_t>;
    // Where the pieces of the read sound begin, less its own start.
    [[nodiscard]] auto piece_frames() const -> std::vector<std::uint64_t>;
    [[nodiscard]] auto plan_message() const -> std::string;
    [[nodiscard]] auto midi_message() const -> std::string;
    [[nodiscard]] auto sounds_message() const -> std::string;
    [[nodiscard]] auto pieces_message() const -> std::string;
    [[nodiscard]] auto stem_message() const -> std::string;
    // Why the stem cannot be cut with these settings, or that it already is; empty when it can.
    [[nodiscard]] auto stem_problem() const -> std::string;
    [[nodiscard]] auto slice_label() const -> std::string;
    // The slices the sound has already, one for each sound that these settings would make. Empty when they differ.
    [[nodiscard]] auto existing_sounds() const -> std::vector<resource_id_t>;
    // Those slices are there and nothing is left to place.
    [[nodiscard]] auto is_already_sliced() const -> bool;
    // Neither a cut nor the start takes anything off the sound.
    [[nodiscard]] auto keeps_sound_whole() const -> bool;
    // Why the read sound cannot become keysounds with these settings; empty when it can.
    [[nodiscard]] auto content_problem() const -> std::string;
    void populate_pieces(ui::audio_slicer_view_t&) const;
    void populate_grid(ui::audio_grid_view_t&) const;

    ui::audio_slicer_settings_t draft_;
    source_t source_;
    std::uint64_t generation_{};
    std::optional<ui::audio_slicer_plan_key_t> plan_key_;
    std::uint64_t start_{};
    audio_slice_plan_t plan_; // the sound's own cuts when it has any, otherwise the grid's
    bool has_placed_cuts_{};
    std::vector<std::uint64_t> snap_frames_; // the grid's cuts, for placing cuts by hand
    source_grid_t grid_;
    bool is_bms_grid_{};
    std::optional<whole_playback_t> playback_;
    std::vector<made_slice_t> existing_slices_; // by the newest slicing of the sound
    bool plays_slices_{}; // the chart plays some of them
    std::size_t unnamed_slices_{}; // those without a WAV ID in a BMS chart
    bool is_bmson_{};
    std::vector<sound_copy_t> copies_;
    bool is_played_{}; // by a note or the BGM of the chart
    // The sound's channel in a BMSON chart: whether it is one of several, and has a column of its own.
    bool is_channel_ambiguous_{}, has_stem_lane_{};
    // One per cut, or one per note of the MIDI file, when the result goes into the chart.
    std::vector<std::uint64_t> cut_rows_;
    std::optional<midi_slicing_t> midi_;
    struct saved_notes_t {
        std::string name, bytes; // of the file
    };
    std::optional<saved_notes_t> saved_notes_;
    std::optional<resource_id_t> recording_; // of the open file's notes
    ui::audio_midi_view_t midi_view_;
    std::string first_measure_; // names the measure where the result begins; empty past the chart's end
    std::string placement_blocked_;
    // The stem would have to begin before the chart for its start to be where it is.
    bool lacks_room_for_start_{};
    std::string plan_error_;
    // WAV IDs left in a BMS chart; other charts have no such limit.
    std::optional<std::size_t> free_ids_;
    bool available_{};

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    // Reads the sound in the background, so the plan can say which cuts are worth a sound.
    struct content_request_t {
        audition_asset_entry_t source;
        std::vector<audio_slice_range_t> cuts;
        bool skip_silence{}, reuse_repeats{}, join_held{}, trim_tails{};
        std::optional<std::uint64_t> lead_in_end;
        auto operator==(const content_request_t&) const -> bool = default;
    };
    using content_job_t = async_job_t<content_request_t, audio::slice_content_t, std::uint64_t>;
    static auto read_content(const content_request_t&, std::stop_token) -> content_job_t::work_outcome_t;
    void refresh_content(const session_t&);
    // The piece in front of the start; none without audible sound there.
    [[nodiscard]] auto lead_in_piece() const -> const audio::slice_event_t*;
    void place_lead_in(const chart_document_t*);
    // Where `frames` in front of the start play before the row of the beat, or the lead-in there is already.
    [[nodiscard]] auto find_lead_in(const chart_document_t&, std::uint64_t frames, std::uint64_t beat) const
        -> std::optional<lead_in_t>;

    content_job_t content_job_;
    std::optional<content_request_t> content_request_; // the plan content_ describes or is being read for
    std::shared_ptr<const audio::slice_content_t> content_;
    std::string content_error_;
    // Where the piece in front of the start plays; empty without one, or without room for it.
    std::optional<lead_in_t> lead_in_;
    bool is_lead_in_current_{};
#endif
};
}
}
