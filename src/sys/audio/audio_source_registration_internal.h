#pragma once
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/core/id.h>

#include <cstdint>
#include <filesystem>
#include <optional>

namespace wormedit {
struct audio_asset_t;
namespace audio { class decoded_source_registry_t; }
}

namespace wormedit::sys {
[[nodiscard]] auto resolve_asset_path(const audio_asset_t&, const std::filesystem::path&)
    -> std::optional<std::filesystem::path>;
[[nodiscard]] auto register_one_asset(song_id_t, asset_id_t,
    std::filesystem::path, std::uint64_t, audio::decoded_source_registry_t&, bool) -> bool;
} // namespace wormedit::sys
#endif
