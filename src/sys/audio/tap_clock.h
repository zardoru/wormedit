#pragma once

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/core/document_command_types.h>
#include <wormedit/core/keyed_cache.h>

#include <cstdint>
#include <vector>
#endif

namespace wormedit {
struct chart_document_t;
struct song_document_t;
namespace audio { class preview_transport_bridge_t; }

namespace sys {
class sdl_preview_output_t;
struct tap_timing_clock_t;
namespace runtime { struct chart_preview_t; }

class tap_clock_t {
public:
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    tap_clock_t(const song_document_t&, const runtime::chart_preview_t&,
                const audio::preview_transport_bridge_t&, const sdl_preview_output_t&);
#endif
    [[nodiscard]] auto read() -> tap_timing_clock_t;

private:
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    struct meter_cache_key_t {
        document_stamp_t document;
        chart_id_t chart;
        std::uint64_t fingerprint{};
        auto operator==(const meter_cache_key_t&) const -> bool = default;
    };

    struct meter_entry_t {
        std::uint64_t begin_row{};
        std::uint32_t beats_per_measure{};
    };

    static void build_meter_entries(const chart_document_t&, std::vector<meter_entry_t>&);
    [[nodiscard]] auto meter_at(std::uint64_t source_frame) -> std::uint16_t;

    const song_document_t& document_;
    const runtime::chart_preview_t& preview_;
    const audio::preview_transport_bridge_t& bridge_;
    const sdl_preview_output_t& output_;
    std::uint64_t epoch_{};
    std::uint64_t epoch_begin_ns_{};
    keyed_cache_t<meter_cache_key_t, std::vector<meter_entry_t>> meters_;
#endif
};

} // namespace sys
} // namespace wormedit
