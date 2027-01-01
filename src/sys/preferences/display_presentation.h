#pragma once

#include <wormedit/core/lane_presentation.h>
#include <wormedit/core/position_types.h>

#include <optional>
#include <string>
#include <vector>

namespace wormedit {
struct chart_document_t;
struct display_preferences_t;
struct lane_layout_t;
namespace ui { struct compose_lane_view_t; }

namespace sys {

struct options_runtime_t;
enum class display_preferences_update_t { saved, draft_preview };

[[nodiscard]] auto active_field_skin_layout(const chart_document_t*, std::optional<local_position_t>)
    -> const lane_layout_t*;
[[nodiscard]] auto current_display_preferences(const options_runtime_t&, const display_preferences_t& saved)
    -> const display_preferences_t&;
auto configure_field_skin(const lane_layout_t*, options_runtime_t&, const display_preferences_t&,
                          editor_scratch_presentation_t& scratch_on_right)
    -> std::vector<ui::compose_lane_view_t>;
auto update_frontend_display_preferences(const lane_layout_t*, options_runtime_t&, const display_preferences_t&,
                                         editor_scratch_presentation_t& scratch_on_right,
                                         display_preferences_update_t = display_preferences_update_t::saved)
    -> std::string;

} // namespace sys
} // namespace wormedit
