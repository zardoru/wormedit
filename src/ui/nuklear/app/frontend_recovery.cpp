#include "ui/nuklear/chrome/text_layout.h"
#include "ui/nuklear/app/frontend_recovery.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/frontend/workspace.h"
#include "ui/frontend/session_requests.h"
#include "ui/frontend/setup_view.h"
#include "ui/frontend/metadata_view.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/scroll_group.h"
#include "ui/nuklear/chrome/text_input.h"

#include <algorithm>
#include <array>

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;

namespace {
struct frontend_recovery_state_t {
    char recovery_save_as_destination[wormedit::maximum_recovery_destination_bytes + 1]{};
};
frontend_recovery_state_t recovery_state;
} // namespace

using recovery_card_layout_t = wormedit::ui::workspace_view_t::recovery_card_layout_t;

struct recovery_button_t {
    wormedit::native_project_recovery_action_t action;
    const char* label;
    WormUiWorkspaceActionKind kind;
    wormedit::ui::chrome::ButtonKind look;
};

// Recover is the expected path; Discard is the one that loses data.
static constexpr std::array<recovery_button_t, 5> recovery_buttons{{
    {wormedit::native_project_recovery_action_t::recover_into_session, "Recover",
     WORM_UI_WORKSPACE_ACTION_RECOVERY_RECOVER, wormedit::ui::chrome::ButtonKind::primary},
    {wormedit::native_project_recovery_action_t::inspect_read_only, "Inspect",
     WORM_UI_WORKSPACE_ACTION_RECOVERY_INSPECT, wormedit::ui::chrome::ButtonKind::secondary},
    {wormedit::native_project_recovery_action_t::save_as_new_project, "Save as",
     WORM_UI_WORKSPACE_ACTION_RECOVERY_SAVE_AS, wormedit::ui::chrome::ButtonKind::secondary},
    {wormedit::native_project_recovery_action_t::quarantine, "Quarantine",
     WORM_UI_WORKSPACE_ACTION_RECOVERY_QUARANTINE, wormedit::ui::chrome::ButtonKind::secondary},
    {wormedit::native_project_recovery_action_t::discard, "Discard",
     WORM_UI_WORKSPACE_ACTION_RECOVERY_DISCARD, wormedit::ui::chrome::ButtonKind::destructive},
}};
static constexpr float recovery_button_width = 104.0f;
static constexpr float recovery_status_width = 96.0f;
static constexpr float recovery_field_label_width = 140.0f;

// A pill of fixed height, centered in its cell and clear of the file name beside it.
static void render_recovery_status(const wormedit::ui::recovery_candidate_view_t& candidate) {
    using namespace wormedit::ui::chrome;
    struct nk_rect bounds{};
    if (nk_widget(&bounds, ui_context()) == NK_WIDGET_INVALID) return;
    constexpr float chip_height = 18.0f;
    const auto chip = nk_rect(bounds.x, bounds.y + (bounds.h - chip_height) * 0.5f,
                              bounds.w - wormedit::ui::metrics::gap_medium, chip_height);
    const auto tone = candidate.problem ? color(UiColor::conflict) : color(UiColor::text_muted);
    auto* canvas = nk_window_get_canvas(ui_context());
    nk_fill_rect(canvas, chip, chip_height * 0.5f, color(UiColor::surface_active));
    nk_stroke_rect(canvas, chip, chip_height * 0.5f, 1.0f, tone);
    const std::string_view status = candidate.status.empty() ? "unknown" : candidate.status;
    const auto* font = ui_context()->style.font;
    const float width = text_width(font, status);
    nk_draw_text(canvas, nk_rect(chip.x + (chip.w - width) * 0.5f, chip.y + (chip.h - font->height) * 0.5f,
                                 width, font->height),
                 status.data(), static_cast<int>(status.size()), font, color(UiColor::surface_active), tone);
}

static void render_recovery_buttons(const wormedit::ui::recovery_candidate_view_t& candidate,
                                    wormedit::ui::recovery_request_t& request, WormUiWorkspaceActionKind& kind) {
    for (const auto& button : recovery_buttons) {
        if (!candidate.can(button.action)) continue;
        const bool save_as = button.kind == WORM_UI_WORKSPACE_ACTION_RECOVERY_SAVE_AS;
        const bool ready = !save_as || recovery_state.recovery_save_as_destination[0] != '\0';
        const wormedit::ui::chrome::Button control{.label = button.label, .kind = button.look,
            .tooltip = ready ? nullptr : "Enter a new project path first.", .enabled = ready};
        if (!control.render(ui_context()) || kind != WORM_UI_WORKSPACE_ACTION_NONE) continue;
        kind = button.kind;
        request.scan_generation = candidate.scan_generation;
        request.row_index = candidate.row_index;
        request.candidate_index = candidate.candidate_index;
        if (save_as) request.save_as_destination = recovery_state.recovery_save_as_destination;
    }
}

static void render_recovery_save_as(const wormedit::ui::recovery_candidate_view_t& candidate) {
    if (!candidate.can(wormedit::native_project_recovery_action_t::save_as_new_project)) return;
    using namespace wormedit::ui::chrome;
    nk_layout_row_template_begin(ui_context(), recovery_card_layout_t::field);
    nk_layout_row_template_push_static(ui_context(), recovery_field_label_width);
    nk_layout_row_template_push_dynamic(ui_context());
    nk_layout_row_template_end(ui_context());
    nk_label_colored(ui_context(), "New project path", NK_TEXT_LEFT, color(UiColor::text_muted));
    (void)worm_ui_nuklear_text_field(ui_context(), NK_EDIT_FIELD, recovery_state.recovery_save_as_destination,
                                     sizeof(recovery_state.recovery_save_as_destination), nk_filter_default);
    if (recovery_state.recovery_save_as_destination[0] != '\0') return;
    nk_layout_row_dynamic(ui_context(), recovery_card_layout_t::note, 1);
    nk_label_colored(ui_context(), "Save as is available once a new destination is entered.",
                     NK_TEXT_LEFT, color(UiColor::text_muted));
}

static void render_recovery_candidate(const wormedit::ui::recovery_candidate_view_t& candidate,
                                      wormedit::ui::recovery_request_t& request, WormUiWorkspaceActionKind& kind) {
    using namespace wormedit::ui::chrome;
    const auto offered = std::ranges::count_if(recovery_buttons,
        [&](const recovery_button_t& button) { return candidate.can(button.action); });
    nk_layout_row_template_begin(ui_context(), recovery_card_layout_t::candidate);
    nk_layout_row_template_push_static(ui_context(), recovery_status_width);
    nk_layout_row_template_push_dynamic(ui_context());
    for (std::ptrdiff_t button = 0; button < offered; ++button)
        nk_layout_row_template_push_static(ui_context(), recovery_button_width);
    nk_layout_row_template_end(ui_context());
    render_recovery_status(candidate);
    const auto file_name = candidate.file_name();
    nk_text_colored(ui_context(), file_name.data(), static_cast<int>(file_name.size()), NK_TEXT_LEFT,
                    color(UiColor::text_bright));
    render_recovery_buttons(candidate, request, kind);
    nk_layout_row_template_begin(ui_context(), recovery_card_layout_t::detail);
    nk_layout_row_template_push_static(ui_context(), recovery_status_width);
    nk_layout_row_template_push_dynamic(ui_context());
    nk_layout_row_template_end(ui_context());
    nk_spacing(ui_context(), 1);
    nk_labelf_colored(ui_context(), NK_TEXT_LEFT, color(UiColor::text_muted), "%s  ·  %s",
                      candidate.summary.c_str(), candidate.path_label.c_str());
    render_recovery_save_as(candidate);
}

// Candidates without a safe action are context, not choices: one muted line each.
static void render_inactive_recovery_candidate(const wormedit::ui::recovery_candidate_view_t& candidate) {
    using namespace wormedit::ui::chrome;
    nk_layout_row_template_begin(ui_context(), recovery_card_layout_t::inactive);
    nk_layout_row_template_push_static(ui_context(), recovery_status_width);
    nk_layout_row_template_push_dynamic(ui_context());
    nk_layout_row_template_end(ui_context());
    render_recovery_status(candidate);
    const auto file_name = candidate.file_name();
    nk_labelf_colored(ui_context(), NK_TEXT_LEFT, color(UiColor::text_muted), "%.*s  ·  %s  ·  %.*s",
                      static_cast<int>(file_name.size()), file_name.data(), candidate.summary.c_str(),
                      static_cast<int>(candidate.disabled_reason.size()), candidate.disabled_reason.data());
}

static void render_recovery_header(const wormedit::ui::workspace_view_t& view) {
    using namespace wormedit::ui::chrome;
    const std::string_view heading = view.recovery_heading.empty() ? "Recovery" : view.recovery_heading;
    nk_layout_row_template_begin(ui_context(), recovery_card_layout_t::header);
    nk_layout_row_template_push_static(ui_context(),
        text_width(ui_context()->style.font, heading) + 2.0f * wormedit::ui::metrics::gap_large);
    nk_layout_row_template_push_dynamic(ui_context());
    nk_layout_row_template_end(ui_context());
    nk_text_colored(ui_context(), heading.data(), static_cast<int>(heading.size()), NK_TEXT_LEFT,
                    color(UiColor::text_bright));
    nk_text_colored(ui_context(), view.recovery_notice.data(), static_cast<int>(view.recovery_notice.size()),
                    NK_TEXT_LEFT, color(UiColor::text_muted));
}

static void render_recovery_rows(const wormedit::ui::workspace_view_t& view,
                                 wormedit::ui::recovery_request_t& request, WormUiWorkspaceActionKind& kind) {
    using namespace wormedit::ui::chrome;
    render_recovery_header(view);
    for (const auto& candidate : view.recovery_candidates) {
        if (candidate.actions.empty()) render_inactive_recovery_candidate(candidate);
        else render_recovery_candidate(candidate, request, kind);
    }
    nk_layout_row_dynamic(ui_context(), recovery_card_layout_t::note, 1);
    if (view.recovery_rows_truncated)
        nk_label_colored(ui_context(), "Additional recovery candidates are not shown.", NK_TEXT_LEFT,
                         color(UiColor::text_muted));
    for (const auto& diagnostic : view.recovery_diagnostics) {
        if (!diagnostic.empty())
            nk_label_colored(ui_context(), diagnostic.c_str(), NK_TEXT_LEFT, color(UiColor::conflict));
    }
}

// One bordered card. Its height comes from the view, so the content below never moves when the
// card's rows change; more rows than the view reserves scroll inside the card.
auto frontend::render_recovery_panel(const wormedit::ui::workspace_view_t& view,
                                  wormedit::ui::recovery_request_t& request, WormUiWorkspaceActionKind& kind) -> float {
    if (!view.recovery_panel_visible || !view.recovery_has_actionable_candidate) return 0.0f;
    using namespace wormedit::ui::chrome;
    const auto height = view.recovery_panel_height(recovery_state.recovery_save_as_destination[0] != '\0');
    auto& style = ui_context()->style;
    nk_style_push_style_item(ui_context(), &style.window.fixed_background, nk_style_item_color(color(UiColor::surface)));
    nk_style_push_color(ui_context(), &style.window.group_border_color, color(UiColor::border));
    nk_style_push_vec2(ui_context(), &style.window.group_padding,
                       nk_vec2(recovery_card_layout_t::padding, recovery_card_layout_t::padding));
    nk_layout_row_dynamic(ui_context(), height, 1);
    const nk_flags flags = NK_WINDOW_BORDER | (view.has_scrollable_recovery() ? 0 : NK_WINDOW_NO_SCROLLBAR);
    if (nk_group_begin(ui_context(), "project-recovery", flags)) {
        render_recovery_rows(view, request, kind);
        nk_group_end(ui_context());
    }
    nk_style_pop_vec2(ui_context());
    nk_style_pop_color(ui_context());
    nk_style_pop_style_item(ui_context());
    return height;
}

// Project and Metadata draw the card at the top of their own column.
auto frontend::render_recovery_above_content(const wormedit::ui::workspace_view_t& view,
    wormedit::ui::recovery_request_t& request, WormUiWorkspaceActionKind& kind) -> float {
    if (view.setup->visible || view.metadata->visible) return 0.0f;
    return render_recovery_panel(view, request, kind);
}
