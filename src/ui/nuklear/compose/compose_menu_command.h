#pragma once

#include "ui/nuklear/compose/compose_ui_window.h"
#include "ui/frontend/common.h"
#include "ui/frontend/compose.h"
#include "ui/frontend/project.h"
#include "ui/frontend/timing_preview.h"
#include <cstdio>

// A popup activation belongs to the chart/revision that drew it. Native/global
// menu commands remain unstamped and resolve their target at invocation time.
inline void emit_compose_menu_command(wormedit::ui::compose_request_t& request,
    wormedit::ui::request_stamp_t& stamp, std::string& menu_command,
    wormedit::ui::request_stamp_t captured, const char* command) {
    if (menu_command[0]) return;
    menu_command = command;
    request.menu_command = true;
    stamp = captured;
}

inline void emit_compose_menu_command(wormedit::ui::compose_ui_window_t& action,
    const wormedit::ui::compose_view_t& view, const char* command) {
    emit_compose_menu_command(action.compose, action.stamp, action.menu_command_id,
                              wormedit::ui::request_stamp_t::of(view), command);
}
