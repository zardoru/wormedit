#pragma once

#include <wormedit/audio/decoder.h>
#include <wormedit/core/audio_slicer.h>

#include <vector>

namespace wormedit::audio {

// Replaces `samples` with the range's interleaved stereo frames. False when the stream ends early.
[[nodiscard]] auto read_slice(decoder_t& decoder, const audio_slice_range_t& range,
                              std::vector<float>& samples) -> bool;

} // namespace wormedit::audio
