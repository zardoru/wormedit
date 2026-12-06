#include "sys/app/application_command_state.h"
#include "sys/app/semantic_layer_state.h"
#include <wormedit/core/document.h>

#include <algorithm>

namespace wormedit::sys {

auto semantic_layer_command_state_t::effective_solo_layer(
    const wormedit::chart_document_t& chart) const -> std::optional<wormedit::layer_id_t> {
    if (!semantic_layer_solo_active || semantic_layer_target_none || !semantic_layer_target)
        return std::nullopt;
    const auto found = std::ranges::find(chart.semantic_layers, *semantic_layer_target,
                                       &wormedit::semantic_layer_t::id);
    return found == chart.semantic_layers.end() ? std::nullopt : semantic_layer_target;
}

application_command_state_t::project_t::project_t() = default;
application_command_state_t::project_t::~project_t() = default;
application_command_state_t::project_t::project_t(const project_t&) = default;
application_command_state_t::project_t::project_t(project_t&&) noexcept = default;
auto application_command_state_t::project_t::operator=(const project_t&) -> project_t& = default;
auto application_command_state_t::project_t::operator=(project_t&&) noexcept -> project_t& = default;

} // namespace wormedit::sys
