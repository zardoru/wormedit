#pragma once

#include "ui/nuklear/app/frontend_frame.h"

namespace wormedit::ui::nuklear::frontend {

void consume_layer_creation_request(const wormedit::ui::workspace_view_t& view,
                                            wormedit::ui::workspace_action_t& action);
void close_unavailable_inline_offset(const wormedit::ui::workspace_view_t& view);
void retire_unavailable_layer_actions(const wormedit::ui::workspace_view_t& view);

} // namespace wormedit::ui::nuklear::frontend
