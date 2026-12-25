#pragma once

#include <wormedit/core/midi_division_types.h>
#include <wormedit/core/result.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace wormedit {

inline constexpr std::size_t maximum_midi_file_bytes = std::size_t{16} << 20U;

struct midi_note_t {
    std::uint64_t tick{};
    std::uint64_t length{};
    std::uint8_t pitch{};
    std::uint8_t velocity{};
    auto operator==(const midi_note_t&) const -> bool = default;
};

struct midi_tempo_change_t {
    std::uint64_t tick{};
    double beats_per_minute{};
    double elapsed_beats{}; // up to here, counted in beats of the phrase's first tempo
    auto operator==(const midi_tempo_change_t&) const -> bool = default;
};

// The notes of a Standard MIDI File. All tracks and channels count as one instrument, and
// everything that is not a note or a tempo is left out.
struct midi_phrase_t {
    [[nodiscard]] static auto from(std::span<const std::byte> bytes) -> result_t<midi_phrase_t, std::string>;
    // Writes the notes at the first tempo.
    [[nodiscard]] auto to_bytes() const -> std::string;
    // The time from the start to a tick, counted in beats of the first tempo.
    [[nodiscard]] auto elapsed_beats(std::uint64_t tick) const -> double;
    // The first note of every chord, by index. A chord's notes all start less than `spread` beats
    // after its first.
    [[nodiscard]] auto chord_starts(const rational_t& spread) const -> std::vector<std::size_t>;

    std::uint32_t ticks_per_beat{480};
    std::optional<double> beats_per_minute; // the first tempo
    std::vector<midi_tempo_change_t> tempo_changes; // after it, by tick
    std::vector<midi_note_t> notes; // by tick, then pitch; at most one per tick and pitch
    auto operator==(const midi_phrase_t&) const -> bool = default;
};

// Which notes of a phrase need a recording: of notes with the same pitch and nearly the same
// length and velocity, one is enough (the bmhelper model).
struct midi_division_t {
    [[nodiscard]] static auto from(const midi_phrase_t& phrase, const midi_division_options_t& options)
        -> midi_division_t;

    struct use_t {
        std::size_t recorded_note{}; // an index into recording.notes
        std::size_t voice{};         // which of its copies plays
        auto operator==(const use_t&) const -> bool = default;
    };
    // The notes to record, in the order asked for, one after another and each on a beat.
    midi_phrase_t recording;
    // Where the recording ends, with the last note's tail.
    std::uint64_t end_tick{};
    // One per note of the phrase.
    std::vector<use_t> uses;
    // One per recorded note: how many copies its repeats need, and how many notes it plays.
    std::vector<std::size_t> voices;
    std::vector<std::size_t> plays;
};

} // namespace wormedit
