#pragma once

#include <wormedit/audio/decoder.h>
#include <wormedit/core/audio_slicer.h>
#include <wormedit/core/result.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace wormedit::audio {

struct slice_content_options_t {
    // Drop pieces that stay below -60 dBFS.
    bool skip_silence{true};
    // Give pieces that sound the same one shared file.
    bool reuse_repeats{true};
    // Cut only where a sound starts, so a note held over several grid lines stays whole.
    bool join_held{false};
    // End each piece with its last audible frame. Needs skip_silence, and not together with
    // join_held.
    bool trim_tails{false};
    // The first cut ends here and is what sounds before the first beat, such as a reverse reverb: it
    // begins with its first audible frame, is left out when silent, and stays a sound of its own.
    std::optional<std::uint64_t> lead_in_end;
    std::stop_token stop;
};

// One audible piece of the source, and the sound (an index into slice_content_t::sounds) it plays.
struct slice_event_t {
    audio_slice_range_t range;
    std::size_t sound{};
    bool is_repeat{};
    auto operator==(const slice_event_t&) const -> bool = default;
};

// What a cut grid finds in the audio: which pieces need a file, and when each file plays.
struct slice_content_t {
    // Reads every cut once from the decoder's 44.1 kHz stereo output. `cuts` must be ascending,
    // non-overlapping and inside the stream.
    [[nodiscard]] static auto from(decoder_t& decoder, std::span<const audio_slice_range_t> cuts,
                                   const slice_content_options_t& options)
        -> result_t<slice_content_t, error_t<failure_code_t>>;

    // One range per file to render, ascending.
    std::vector<audio_slice_range_t> sounds;
    // Every audible piece, ascending. Playing them all in place reproduces the source.
    std::vector<slice_event_t> events;
    // Skipped stretches; neighbouring silent cuts are merged.
    std::vector<audio_slice_range_t> silences;
    // The first audible frame of the stream, also when it lies before the first cut.
    std::optional<std::uint64_t> first_sound_frame;
    // Where the first note is struck: first_sound_frame, or later when the sound first swells up to it.
    std::optional<std::uint64_t> first_attack_frame;
    auto operator==(const slice_content_t&) const -> bool = default;
};

} // namespace wormedit::audio
