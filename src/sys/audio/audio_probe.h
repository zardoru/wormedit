#pragma once

#include <wormedit/core/document.h>

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/audio/decoder.h>
#endif

#include <filesystem>
#include <optional>
#include <string>

namespace wormedit::sys {

// The length and format of an audio file. Empty, with the reason in `error` when the decoder gives
// one, for a file that cannot be decoded and in builds without a decoder.
[[nodiscard]] inline auto probe_audio(const std::filesystem::path& path, std::string* error = nullptr)
    -> std::optional<audio_stream_info_t> {
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    audio::decoder_t decoder;
    if (!decoder.open(path, error, audio::decoder_index_t::skip)) return std::nullopt;
    const auto info = decoder.info();
    if (!info || info->source_sample_rate == 0) return std::nullopt;
    return audio_stream_info_t{.sample_rate = info->source_sample_rate,
                               .channels = info->source_channel_count,
                               .frame_count = info->source_frame_count,
                               .seekable = info->seekable};
#else
    static_cast<void>(path);
    static_cast<void>(error);
    return std::nullopt;
#endif
}

} // namespace wormedit::sys
