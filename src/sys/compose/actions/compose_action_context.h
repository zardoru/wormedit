#pragma once
#include <wormedit/core/proposal.h>
#include "sys/app/application_edit_inputs.h"
#include "sys/compose/actions/compose_action_outcome.h"
#include "ui/frontend/compose_window.h"

namespace wormedit { struct semantic_layer_t; }

namespace wormedit::sys::compose_action_detail {
class resolved_catalog_layer_t {
  public:
    static auto from(const chart_document_t* chart, layer_id_t id)
        -> std::optional<resolved_catalog_layer_t>;

    auto chart() const -> const chart_document_t& { return *chart_; }
    auto layer() const -> const semantic_layer_t& { return *layer_; }

  private:
    resolved_catalog_layer_t(const chart_document_t& chart, const semantic_layer_t& layer)
        : chart_(&chart), layer_(&layer) {}

    const chart_document_t* chart_;
    const semantic_layer_t* layer_;
};


struct compose_action_context_t {
    using outcome_type = compose_action_outcome_t;
    const compose_action_inputs_t& environment;
    const wormedit::ui::compose_window_t& action;
    wormedit::editor_interaction_state_t& state;
    double viewport_height;
    bool external_file_job_busy;
    wormedit::editor_field_scroll_direction_t scroll_direction;
    notification_sink_t notifications{notification_sink_t::muted()};
    // Borrowed for layer validation in this route, before any document edit.
    std::optional<resolved_catalog_layer_t> captured_layer{};

    [[nodiscard]] auto require_resources() const -> std::optional<compose_action_outcome_t>;
    [[nodiscard]] auto require_no_gesture(std::string_view message) const
        -> std::optional<compose_action_outcome_t>;
};



auto finish_compose_action(compose_action_context_t& context, compose_action_outcome_t outcome)
    -> std::string;

} // namespace wormedit::sys::compose_action_detail
