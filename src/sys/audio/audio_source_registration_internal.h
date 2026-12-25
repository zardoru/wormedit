#pragma once
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/core/id.h>

#include <cstdint>

namespace wormedit {
namespace audio { class decoded_source_registry_t; }
}

namespace wormedit::sys {
struct audition_asset_entry_t;
[[nodiscard]] auto register_one_asset(song_id_t, const audition_asset_entry_t&,
    std::uint64_t, audio::decoded_source_registry_t&, bool) -> bool;
} // namespace wormedit::sys
#endif
