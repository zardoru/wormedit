#pragma once

#include "sys/compose/compose_onset_snap.h"

#include <wormedit/audio/waveform.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <span>
#include <stop_token>
#include <vector>

namespace wormedit::audio {
struct decoded_source_binding_t;
class decoded_source_registry_t;
}

namespace wormedit::sys {

// The onsets of one song binding, found from its short-time spectrum: a spectral flux (the rise
// of each log-spaced band's compressed level over its highest level 10 to 30 ms earlier, measured
// against the neighbouring bands too so vibrato does not count) whose peaks stand out of the flux
// between hits. A quiet hi-hat over a loud pad rises in its own bands, where a full-band level would
// not move. A second pass with a shorter window places each onset.
struct compose_onset_analysis_t {
    // The whole song; empty when it cannot be decoded or the pass is stopped.
    [[nodiscard]] static auto from(audio::decoded_source_registry_t& sources,
                                   const audio::decoded_source_binding_t& binding,
                                   std::stop_token stop, std::atomic<unsigned>* progress = nullptr)
        -> std::shared_ptr<const compose_onset_analysis_t>;
    // Interleaved stereo frames at `sample_rate`.
    [[nodiscard]] static auto from(std::span<const float> interleaved_stereo, std::uint32_t sample_rate)
        -> compose_onset_analysis_t;

    // Whether these onsets were found in this waveform's source at its rate.
    [[nodiscard]] auto is_for(const audio::waveform_t& waveform) const -> bool {
        return source == waveform.key.source && sample_rate == waveform.sample_rate;
    }

    // The onsets in [begin, end).
    [[nodiscard]] auto between(std::uint64_t begin, std::uint64_t end) const -> std::vector<std::uint64_t> {
        const auto first = std::ranges::lower_bound(frames, begin);
        return {first, std::ranges::lower_bound(first, frames.end(), std::max(begin, end))};
    }

    audio::audio_source_identity_t source;
    std::uint32_t sample_rate{};
    std::uint64_t total_frames{};
    // Sorted source frames.
    std::vector<std::uint64_t> frames;
};

// The song's spectral onsets in [begin_frame, end_frame) once they exist for this waveform's
// source, and its level rises until then.
[[nodiscard]] inline auto capture_compose_onsets(const audio::waveform_t& waveform,
    std::uint64_t begin_frame, std::uint64_t end_frame, const compose_onset_analysis_t* spectral)
    -> compose_onset_snap_t {
    if (spectral && spectral->is_for(waveform)) return {spectral->between(begin_frame, end_frame)};
    return capture_compose_level_onsets(waveform, begin_frame, end_frame);
}

} // namespace wormedit::sys
