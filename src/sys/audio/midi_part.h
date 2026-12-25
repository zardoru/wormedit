#pragma once
#include "sys/audio/midi_slicing.h"
#include <cstdint>
#include <string>
#include <vector>

namespace wormedit::sys {

// A MIDI phrase over a sound that plays all of it, such as a stem. Borrows the phrase.
struct midi_part_t {
    // The phrase begins at the tempo's offset after `start_frame`.
    [[nodiscard]] static auto from(const midi_phrase_t& phrase, const typed_tempo_t& tempo, std::uint32_t rate,
                                   std::uint64_t start_frame) -> midi_part_t;

    // Where the chords start, less those before the sound's beginning.
    [[nodiscard]] auto cut_frames(const rational_t& chord_spread) const -> std::vector<std::uint64_t>;
    // The notes as the sound has them, grouped by the cut they make.
    [[nodiscard]] auto build_view(const rational_t& chord_spread) const -> ui::audio_midi_view_t;
    // The offset, in seconds, that puts the first note where the sound has it; empty while it is there.
    // The sound is first heard at one frame and struck at another, after what swells up to it.
    [[nodiscard]] auto aligned_offset(std::uint64_t first_sound_frame, std::uint64_t first_attack_frame,
                                      const rational_t& chord_spread) const -> std::string;
    // Negative before the sound.
    [[nodiscard]] auto frame_at(std::uint64_t tick) const -> double;

    const midi_phrase_t& phrase;
    std::uint32_t rate{};
    std::uint64_t start_frame{};
    double offset_frames{};
    double frames_per_beat{}; // at the phrase's first tempo
};

} // namespace wormedit::sys
