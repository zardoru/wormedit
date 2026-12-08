#pragma once

#include <wormedit/core/id.h>
#include <wormedit/core/keyed_cache.h>
#include <wormedit/core/semantic_layer_editor.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>

namespace wormedit::sys {

struct semantic_layer_query_caches_t {
    using window_cache_t = keyed_cache_t<std::tuple<const chart_document_t*, chart_id_t,
        std::uint64_t, std::uint64_t, std::size_t, std::size_t, std::string>,
        std::optional<semantic_layer_palette_window_t>>;
    window_cache_t palette, note_menu;
    // The "Unlink small layers" preview for one threshold of one chart revision.
    using unlink_preview_cache_t = keyed_cache_t<std::tuple<const chart_document_t*, chart_id_t,
        std::uint64_t, std::uint64_t, std::size_t>, small_semantic_layers_t>;
    unlink_preview_cache_t unlink_preview;
};

struct semantic_layer_membership_counts_t {
    std::unordered_map<std::uint64_t, std::size_t> notes, bgm, bgm_with_sound;

    void refill(const chart_document_t& chart);
};

} // namespace wormedit::sys
