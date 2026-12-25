#pragma once

#include <wormedit/core/measure.h>

#include <cstdint>
#include <optional>

namespace wormedit {

// What the notes to record are sorted by, most important first: low before high, long before short
// and loud before soft.
enum class midi_recording_order_t : std::uint8_t {
    as_played,
    pitch_length_velocity,
    pitch_velocity_length,
    length_pitch_velocity,
    length_velocity_pitch,
    velocity_pitch_length,
    velocity_length_pitch,
};

struct midi_division_options_t {
    midi_recording_order_t order{midi_recording_order_t::pitch_length_velocity};
    // How far apart, in beats and MIDI velocity, two notes still count as the same.
    rational_t length_tolerance{1, 8};
    std::uint8_t velocity_tolerance{5};
    // Silence before the first note to record, and after each one for its tail.
    std::uint32_t lead_beats{0};
    std::uint32_t tail_beats{1};
    // A note that repeats sooner than this many beats after its end gets another sound, so neither
    // cuts the other off. Without it every repeat shares one sound.
    std::optional<rational_t> repeat_gap{rational_t{1, 2}};
    auto operator==(const midi_division_options_t&) const -> bool = default;
};

} // namespace wormedit
