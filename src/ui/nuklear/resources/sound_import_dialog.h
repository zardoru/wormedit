#pragma once

#include "ui/frontend/catalog.h"

#include "ui/nuklear/resources/sound_import_state.h"
#include "ui/nuklear/resources/keysound_list_state.h"
#include "ui/frontend/compose_request.h"
#include "ui/frontend/sound_requests.h"

struct nk_context;
namespace wormedit::ui { struct compose_view_t; }

enum class worm_ui_sound_import_dialog_action_t : std::uint8_t {
    none,
    confirm,
    cancel,
};

// Draws the retained import review overlay. Confirm returns intent only; the
// caller serializes the state and reports success/failure explicitly.
[[nodiscard]] auto worm_ui_nuklear_render_sound_import_dialog(
    nk_context* context, worm_ui_sound_import_state_t& state, int window_width,
    int window_height, const wormedit::ui::kind_catalog_view_t<wormedit::sound_kind_t>& catalog)
    -> worm_ui_sound_import_dialog_action_t;

void worm_ui_nuklear_render_keysound_group_review(
    nk_context* context, const wormedit::ui::compose_view_t& view, wormedit::ui::compose_request_t& compose, wormedit::ui::request_stamp_t& stamp,
    worm_ui_keysound_group_review_t& state, bool& release_pending,
    int window_width, int window_height);
