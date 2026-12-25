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

// The slices that together play `sound`, in order: those of its newest slicing, or none.
[[nodiscard]] auto find_sound_pieces(const song_document_t& song, resource_id_t sound) -> std::vector<sound_piece_t>;

// The chart row nearest to each frame of a sound that starts at `source_row`, or with the song audio.
[[nodiscard]] auto rows_of_sound_frames(const chart_document_t& chart, std::span<const std::uint64_t> frames,
                                        std::uint32_t rate, std::optional<std::uint64_t> source_row)
    -> result_t<std::vector<std::uint64_t>, std::string>;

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
// The chart grows as far as the last one. Not for BMSON, where a stem plays its own slices.
[[nodiscard]] auto place_sound_pieces(document_command_transaction_t& transaction,
                                      const place_sound_pieces_action_t& action) -> placed_sound_pieces_t;

// insert_bmson_stem_point, and where the stem starts anew also a point at each cut stored on the
// sound, up to the channel's next point. One history step.
[[nodiscard]] auto insert_bmson_cut_stem(document_history_t& history, chart_id_t chart, object_id_t channel,
                                         local_position_t target, bool prefer_restart,
                                         std::optional<bmson_source_geometry_t> geometry = {})
    -> placed_sound_pieces_t;

} // namespace wormedit
