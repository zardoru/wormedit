#pragma once

#include <wormedit/core/id.h>
#include <optional>
#include <span>

namespace wormedit::sys {
struct compose_action_outcome_t;

namespace compose_action_detail {
struct compose_action_context_t;
struct compose_action_route_t;

extern const std::span<const compose_action_route_t> compose_layer_routes;

auto assign_compose_layer_membership(compose_action_context_t& context, bool none, layer_id_t target)
    -> compose_action_outcome_t;
auto target_captured_semantic_layer_action(compose_action_context_t& context, bool rejects_locked_target)
    -> std::optional<compose_action_outcome_t>;

} // namespace compose_action_detail
} // namespace wormedit::sys
