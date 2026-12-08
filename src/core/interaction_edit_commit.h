#pragma once

#include "interaction_internal.h"
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_dispatch.h>

namespace wormedit {

struct clear_editor_selection_t {};
enum class editor_edit_view_policy_t { build, omit };

struct editor_edit_effect_t {
    std::string label;
    bool has_document_changes{true};
    std::variant<std::monostate, clear_editor_selection_t, std::vector<object_id_t>> selection;
    std::optional<cursor_pose_t> cursor_pose;
    std::optional<local_position_t> cursor;
    std::optional<lane_id_t> lane;
    std::optional<object_id_t> created_note;
    std::optional<editor_object_audition_request_t> audition;
    bool consume_primary_hold{};
    bool retain_commit_diagnostics{};
    command_noop_policy_t noop_policy{command_noop_policy_t::reject};
    editor_edit_view_policy_t view_policy{editor_edit_view_policy_t::build};
    std::optional<kept_editor_cursor_t> kept_cursor;

    void apply_capture(editor_interaction_state_t& state, std::uint64_t revision,
                       bool changed) const {
        if (consume_primary_hold) {
            if (auto* holds = state.gesture<hold_gesture_t>()) {
                holds->discard_primary();
                if (!holds->has_pending())
                    state.clear();
            }
        }
        if (changed && state.active_gesture)
            std::visit(
                [revision](auto& gesture) { gesture.stamp.revision = revision; },
                *state.active_gesture);
    }

    // A pointer edit leaves the cursor where the edit found it; see settle_kept_editor_cursor.
    void keep_cursor(const editor_edit_context_t& context) {
        if (context.edit_cursor != edit_cursor_policy_t::kept) return;
        kept_cursor = kept_editor_cursor_t{context.state.cursor_canvas_row(context.scope.measures),
                                           context.state.cursor_subrow, lane};
        cursor_pose.reset();
        cursor.reset();
        lane.reset();
    }

    void apply_cursor(editor_interaction_state_t& state) const {
        if (cursor_pose)
            restore_cursor_pose(state, *cursor_pose);
        if (cursor)
            place_cursor_at(state, *cursor);
        if (lane)
            state.active_lane = *lane;
    }
};

struct preserve_editor_selection_t {
    void operator()(editor_interaction_state_t&) const {}
};

// Complex mixed selections project their existing domain ranges directly into state after
// publication. The compile-time effect avoids an extra allocated selection or type erasure.
template <class SelectionEffect>
[[nodiscard]] auto
finish_editor_edit(document_history_t& history, editor_interaction_state_t& state,
                   std::uint64_t before_revision, document_command_result_t command,
                   editor_edit_effect_t effect, SelectionEffect select)
    -> editor_interaction_result_t {
    if ((effect.has_document_changes && !command.applied) ||
        diagnostic_queries::has_errors(command.diagnostics))
        return {.diagnostics = std::move(command.diagnostics)};
    const auto changed = history.document.revision != before_revision;
    if (auto* notes = std::get_if<std::vector<object_id_t>>(&effect.selection))
        interaction_detail::set_selected_notes(state, std::move(*notes));
    else if (std::holds_alternative<clear_editor_selection_t>(effect.selection)) {
        // Deletion retains the selected canvas measure and selection storage capacity.
        state.clear_object_selection();
    }
    select(state);
    effect.apply_capture(state, history.document.revision, changed);
    effect.apply_cursor(state);
    if (effect.kept_cursor) settle_kept_editor_cursor(history, state, *effect.kept_cursor);
    if (effect.audition)
        effect.audition->document_revision = history.document.revision;
    auto result = effect.view_policy == editor_edit_view_policy_t::omit
                      ? editor_interaction_result_t{.accepted = true, .document_changed = changed}
                      : editor_interaction_result_t::from(history, state, changed);
    result.created_note = effect.created_note;
    result.audition = effect.audition;
    if (effect.retain_commit_diagnostics)
        result.diagnostics = std::move(command.diagnostics);
    return result;
}

template <class SelectionEffect = preserve_editor_selection_t>
[[nodiscard]] auto commit_editor_edit(document_history_t& history,
                                      editor_interaction_state_t& state,
                                      document_command_transaction_t& transaction,
                                      editor_edit_effect_t effect, SelectionEffect select = {})
    -> editor_interaction_result_t {
    const auto before_revision = history.document.revision;
    auto command = effect.has_document_changes ? transaction.commit(std::move(effect.label))
                                               : transaction.finish_without_commit();
    return finish_editor_edit(history, state, before_revision, std::move(command),
                              std::move(effect), std::move(select));
}

template <class SelectionEffect = preserve_editor_selection_t>
[[nodiscard]] auto commit_editor_edit(editor_edit_context_t& context,
                                      document_command_transaction_t& transaction,
                                      editor_edit_effect_t effect, SelectionEffect select = {})
    -> editor_interaction_result_t {
    effect.keep_cursor(context);
    return commit_editor_edit(context.history, context.state, transaction, std::move(effect),
                              std::move(select));
}

// Domain commands with their own transaction keep that owner; publication of editor effects
// still has exactly the same success/failure boundary as a locally staged transaction.
template <class Command, class SelectionEffect = preserve_editor_selection_t>
    requires std::invocable<Command&>
[[nodiscard]] auto commit_editor_edit(editor_edit_context_t& context, editor_edit_effect_t effect,
                                      Command command, SelectionEffect select = {})
    -> editor_interaction_result_t {
    effect.keep_cursor(context);
    const auto before_revision = context.history.document.revision;
    auto committed = effect.has_document_changes
                         ? command()
                         : document_command_result_t{.revision = before_revision};
    if (effect.noop_policy == command_noop_policy_t::accept_without_diagnostics &&
        !committed.applied && committed.diagnostics.empty())
        effect.has_document_changes = false;
    return finish_editor_edit(context.history, context.state, before_revision, std::move(committed),
                              std::move(effect), std::move(select));
}

struct prepared_editor_edit_t {
    std::optional<song_document_t> document;
    editor_edit_effect_t effect;
};

inline auto make_editor_edit_transaction(const editor_edit_context_t& context)
    -> document_command_transaction_t {
    auto stamp = context.gesture_capture.value_or(chart_stamp_t::from(context.history, context.state.chart).document);
    if (context.state.active_gesture)
        std::visit([&](const auto& gesture) { stamp = gesture.stamp; }, *context.state.active_gesture);
    const auto identity = stamp.bms_target && stamp.project ? document_identity_policy_t::project_and_revision
        : document_identity_policy_t::revision_only;
    return document_command_transaction_t(context.history, stamp, "Editor gesture", identity);
}

template <class Stage>
[[nodiscard]] auto stage_editor_edit(document_command_transaction_t& transaction, Stage& stage)
    -> attempt_t<editor_edit_effect_t> {
    auto staged = stage(transaction);
    if (!staged.value || !staged.ok())
        return {.diagnostics = std::move(staged.diagnostics)};
    if (!transaction.is_ready())
        return {.diagnostics = std::move(transaction.finish_without_commit().diagnostics)};
    return staged;
}

template <class Stage>
[[nodiscard]] auto prepare_editor_edit(editor_edit_context_t& context, Stage stage)
    -> attempt_t<prepared_editor_edit_t> {
    auto transaction = make_editor_edit_transaction(context);
    auto staged = stage_editor_edit(transaction, stage);
    if (!staged.value)
        return {.diagnostics = std::move(staged.diagnostics)};
    prepared_editor_edit_t prepared{.effect = std::move(*staged.value)};
    if (transaction.has_copy())
        prepared.document = std::move(transaction.document());
    (void)transaction.finish_without_commit();
    return {.value = std::move(prepared), .diagnostics = std::move(staged.diagnostics)};
}

template <class Stage, class SelectionEffect = preserve_editor_selection_t>
[[nodiscard]] auto run_editor_edit(editor_edit_context_t& context, Stage stage,
                                   SelectionEffect select = {}) -> editor_interaction_result_t {
    auto transaction = make_editor_edit_transaction(context);
    auto staged = stage_editor_edit(transaction, stage);
    if (!staged.value)
        return {.diagnostics = std::move(staged.diagnostics)};
    // Editor feedback comes from publication. Staging warnings belong to the detached result.
    transaction.outcome().diagnostics.clear();
    return commit_editor_edit(context, transaction, std::move(*staged.value),
                              std::move(select));
}

} // namespace wormedit
