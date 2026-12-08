#pragma once

#include <cstdint>

namespace wormedit {
struct chart_document_t;
namespace ui { struct compose_semantic_layers_view_t; }

namespace sys {
struct semantic_layer_command_state_t;
struct semantic_layer_query_caches_t;
struct semantic_layer_membership_counts_t;

[[nodiscard]] auto refill_compose_semantic_layers(
    const chart_document_t& chart, ui::compose_semantic_layers_view_t& view,
    std::uint64_t revision, std::uint64_t query_session_generation,
    semantic_layer_command_state_t& state, semantic_layer_query_caches_t& queries,
    semantic_layer_membership_counts_t& membership,
    bool membership_is_current, bool assist_available) -> bool;

} // namespace sys
} // namespace wormedit
