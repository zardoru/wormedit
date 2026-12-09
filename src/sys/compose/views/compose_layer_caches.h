#pragma once

#include <wormedit/core/id.h>
#include <wormedit/core/keyed_cache.h>
#include <wormedit/core/semantic_layer_editor.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace wormedit::sys {

struct semantic_layer_query_binding_t {
    const chart_document_t* document{};
    chart_id_t chart;
    std::uint64_t revision{}, session_generation{};
    auto operator==(const semantic_layer_query_binding_t&) const -> bool = default;
};

struct semantic_layer_window_source_t {
    semantic_layer_query_binding_t binding;
    std::size_t first_row{}, row_limit{};
    auto operator==(const semantic_layer_window_source_t&) const -> bool = default;
};
struct semantic_layer_window_query_t {
    semantic_layer_window_source_t source;
    std::string_view name_filter;
};
struct semantic_layer_window_key_t {
    semantic_layer_window_source_t source;
    std::string name_filter;
    auto operator==(const semantic_layer_window_key_t&) const -> bool = default;
    auto operator==(const semantic_layer_window_query_t& query) const -> bool {
        return source == query.source &&
               name_filter == query.name_filter;
    }
    void assign(const semantic_layer_window_query_t& query) {
        source = query.source;
        name_filter = query.name_filter;
    }
    [[nodiscard]] static auto from(const semantic_layer_window_query_t& query) -> semantic_layer_window_key_t {
        semantic_layer_window_key_t key;
        key.assign(query);
        return key;
    }
};

struct semantic_layer_unlink_key_t {
    semantic_layer_query_binding_t binding;
    std::size_t threshold{};
    auto operator==(const semantic_layer_unlink_key_t&) const -> bool = default;
};

struct semantic_layer_query_caches_t {
    using window_cache_t = keyed_cache_t<semantic_layer_window_key_t,
        std::optional<semantic_layer_palette_window_t>>;
    window_cache_t palette, note_menu;
    // The "Unlink small layers" preview for one threshold of one chart revision.
    using unlink_preview_cache_t = keyed_cache_t<semantic_layer_unlink_key_t, small_semantic_layers_t>;
    unlink_preview_cache_t unlink_preview;
};

struct semantic_layer_membership_counts_t {
    std::unordered_map<std::uint64_t, std::size_t> notes, bgm, bgm_with_sound;

    void refill(const chart_document_t& chart);
};

} // namespace wormedit::sys
