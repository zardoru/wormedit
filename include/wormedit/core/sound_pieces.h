#pragma once

#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/command.h>
#include <wormedit/core/result.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace wormedit {

// One slice of a sound at one of the places it plays: a slice that repeats has several.
struct sound_piece_t {
    std::uint64_t begin_frame{}; // from the start of the sliced sound, at sound_cut_rate
    resource_id_t sound;
    auto operator==(const sound_piece_t&) const -> bool = default;
};

// One sound that slicing made, as a stretch of the sliced sound at sound_cut_rate.
struct made_slice_t {
    std::uint64_t begin_frame{}, end_frame{};
    resource_id_t sound;
    auto operator==(const made_slice_t&) const -> bool = default;
};

// The sounds that the newest slicing of `sound` made, in the order it made them, copies included.
[[nodiscard]] auto find_made_slices(const song_document_t& song, resource_id_t sound) -> std::vector<made_slice_t>;

// The slices that together play `sound`, in order: those of its newest slicing, or none.
[[nodiscard]] auto find_sound_pieces(const song_document_t& song, resource_id_t sound) -> std::vector<sound_piece_t>;

// The chart row nearest to each frame of a sound that starts at `source_row`, or with the song audio.
[[nodiscard]] auto rows_of_sound_frames(const chart_document_t& chart, std::span<const std::uint64_t> frames,
                                        std::uint32_t rate, std::optional<std::uint64_t> source_row)
    -> result_t<std::vector<std::uint64_t>, std::string>;

// The row nearest to `frames` before a sound's start at `source_row`; none before the chart's first.
[[nodiscard]] auto row_before_sound(const chart_document_t& chart, std::uint64_t frames, std::uint32_t rate,
                                    std::uint64_t source_row) -> std::optional<std::uint64_t>;

// Where the part of a sound in front of its first beat plays. It ends exactly at that beat, so it
// begins on a row, and with a little more or less of the sound than asked for.
struct lead_in_t {
    // The beat is `source_row`. `frames` should play before it, and `available` could. None without
    // room before the beat.
    [[nodiscard]] static auto from(const chart_document_t& chart, std::uint64_t frames, std::uint64_t available,
                                   std::uint32_t rate, std::uint64_t source_row) -> std::optional<lead_in_t>;
    std::uint64_t row{};
    std::uint64_t frames{}; // from that row to the beat
    auto operator==(const lead_in_t&) const -> bool = default;
};

// The rows where one click with Draw puts events, in order; or why it puts none.
struct drawn_pieces_t {
    // As place_sound_pieces does, or the sound itself when it has no slices.
    [[nodiscard]] static auto of_sound(const song_document_t& song, const chart_document_t& chart, resource_id_t sound,
                                       std::uint64_t row) -> result_t<drawn_pieces_t, std::string>;
    // As insert_bmson_cut_stem does.
    [[nodiscard]] static auto of_stem(const song_document_t& song, chart_id_t chart, object_id_t channel,
                                      local_position_t target, bool prefer_restart,
                                      std::optional<bmson_source_geometry_t> geometry = {})
        -> result_t<drawn_pieces_t, std::string>;
    std::vector<std::uint64_t> rows;
    bool continues{}; // the click only cuts a stem that already plays there
    auto operator==(const drawn_pieces_t&) const -> bool = default;
};

struct placed_sound_pieces_t {
    document_command_result_t command;
    std::vector<object_id_t> events; // the new BGM events
};

struct place_sound_pieces_action_t {
    chart_id_t chart;
    resource_id_t sound;
    local_position_t position;
    // The BGM column to use when the pieces fit between its events; otherwise they get another.
    object_id_t source_lane;
};

// Puts every piece of a sliced sound where it plays when the whole sound starts at `position`.
// The chart grows as far as the last one. In a BMSON chart they go to ordinary columns, also when
// the sound itself has a stem's.
[[nodiscard]] auto place_sound_pieces(document_command_transaction_t& transaction,
                                      const place_sound_pieces_action_t& action) -> placed_sound_pieces_t;

// Plays a catalog sound in the BGM area at an absolute chart row.
struct sound_event_t {
    std::uint64_t row{};
    resource_id_t sound;
};

struct play_slices_action_t {
    chart_id_t chart;
    resource_id_t sliced_sound;
    std::vector<sound_event_t> events;
    // The BGM events of the sliced sound that `events` take over from.
    std::vector<object_id_t> replaced_events;
};

// Plays slices that the project has already, as apply_bulk_sound_import does with new ones. One
// history step.
[[nodiscard]] auto play_slices(document_history_t& history, const play_slices_action_t& action)
    -> document_command_result_t;

// insert_bmson_stem_point, and where the stem starts anew also a point at each cut stored on the
// sound, up to the channel's next point. A stem whose start is not its first frame begins that much
// before `target`, so that its start is there. One history step.
[[nodiscard]] auto insert_bmson_cut_stem(document_history_t& history, chart_id_t chart, object_id_t channel,
                                         local_position_t target, bool prefer_restart,
                                         std::optional<bmson_source_geometry_t> geometry = {})
    -> placed_sound_pieces_t;

// Cuts a stem that plays from `event` on, its only point, at the cuts and the start stored on the
// sound, and moves it so that the start is where the event was. One history step.
[[nodiscard]] auto recut_bmson_stem(document_history_t& history, chart_id_t chart, object_id_t event,
                                    std::vector<std::uint64_t> cut_frames) -> placed_sound_pieces_t;

// Stores cuts on a BMSON chart's sound, so that every copy drawn from now on is cut like this. The
// sound becomes a stem with a column of its own when it was not one. One history step.
[[nodiscard]] auto save_bmson_stem_cuts(document_history_t& history, chart_id_t chart, resource_id_t sound,
                                        std::vector<std::uint64_t> cut_frames) -> document_command_result_t;

// Stores the cuts of a stem on its sound, so that the next copies are cut the same. They are those of
// the copy with the given BGM event, or of the first copy, also where a playable lane plays them.
[[nodiscard]] auto keep_bmson_stem_cuts(document_history_t& history, chart_id_t chart, object_id_t channel,
                                        std::optional<object_id_t> bgm_event = {}) -> document_command_result_t;

} // namespace wormedit
