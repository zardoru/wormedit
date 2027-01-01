#include "sys/project/workspace_navigation.h"
#include "../core/interaction_test_fixture.h"

#include <catch2/catch_test_macros.hpp>

#include <optional>

using namespace wormedit;
using namespace wormedit::sys;

namespace {

struct open_gesture_t {
    document_history_t history{document_history_t::from(interaction_test::make_song())};
    workspace_controller_t workspace;
    std::optional<editor_interaction_state_t> interaction{interaction_test::make_state(history)};

    open_gesture_t() {
        auto bound = workspace_controller_t::from(history);
        REQUIRE(bound.value);
        workspace = *bound.value;
        workspace.selected_chart = interaction->chart;
        workspace.active_tab = workspace_tab_t::compose;
        REQUIRE(dispatch_editor_action(history, *interaction, begin_hold_action_t{{measure_id_t{1}, 720}}));
        REQUIRE(interaction->is_pending());
    }
    void drop_stale() { drop_stale_interaction(interaction, history, workspace); }
};

} // namespace

TEST_CASE("an open gesture survives while its chart stays in Compose", "[sys][workspace-navigation]") {
    open_gesture_t editor;
    editor.drop_stale();
    REQUIRE(editor.interaction);
    CHECK(editor.interaction->is_pending());
}

TEST_CASE("a gesture ends with its tab or revision and keeps the cursor", "[sys][workspace-navigation]") {
    open_gesture_t editor;
    const auto cursor = editor.interaction->cursor;
    SECTION("tab") { editor.workspace.active_tab = workspace_tab_t::metadata; }
    SECTION("revision") { ++editor.history.document.revision; }
    editor.drop_stale();
    REQUIRE(editor.interaction);
    CHECK_FALSE(editor.interaction->is_pending());
    CHECK(editor.interaction->cursor == cursor);
}

TEST_CASE("selecting another chart drops the editor state", "[sys][workspace-navigation]") {
    open_gesture_t editor;
    editor.workspace.selected_chart.reset();
    editor.drop_stale();
    CHECK_FALSE(editor.interaction);
}
