#include "nuklear_event_harness.h"
#include "ui/frontend/setup_view.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace {
// The form of the only export target, open.
struct target_form_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    explicit target_form_fixture_t(wormedit::format_family_t family) {
        REQUIRE(harness.ready());
        auto& view = harness.view();
        view.active_tab = wormedit::workspace_tab_t::setup;
        view.compose.visible = false;
        auto& setup = *view.setup;
        setup.visible = true;
        setup.song_id = wormedit::song_id_t{1};
        setup.document_revision = 1;
        setup.project_has_native_path = true;
        setup.charts = {
            {.chart_id = wormedit::chart_id_t{2}, .name = "Normal", .author = "", .rating = "", .mode = "4K",
             .output_groups = "", .length = "", .diagnostic = "",
             .osu_difficulty = {.hp_drain = "6.2", .overall_difficulty = "7.1"}},
            {.chart_id = wormedit::chart_id_t{3}, .name = "Hard", .author = "", .rating = "", .mode = "4K",
             .output_groups = "", .length = "", .diagnostic = "",
             .osu_difficulty = {.hp_drain = "8.3", .overall_difficulty = "8.4"}}};
        setup.chart_count = 2;
        setup.output_groups = {{.document_index = 0, .name = "Target", .family = family, .path = "exports/song",
            .chart_ids = {wormedit::chart_id_t{2}, wormedit::chart_id_t{3}}, .preview_status = "Preview not run"}};
        (void)harness.frame();
        (void)click("⋯");
        (void)click("Edit");
        (void)harness.frame();
    }
    // The lowest copy: the menu bar has an Edit of its own.
    auto click(std::string_view text) -> std::vector<workspace_action_snapshot_t> {
        (void)harness.frame();
        const auto bounds = harness.drawn_text_bounds();
        const auto lowest = std::ranges::max_element(bounds, {}, [&](const auto& drawn) {
            return drawn.text == text ? drawn.y : -1.0f;
        });
        INFO(text);
        REQUIRE((lowest != bounds.end() && lowest->text == text));
        return wormedit::test::click_at(harness, lowest->x + lowest->width / 2.0f, lowest->y + lowest->height / 2.0f);
    }
    void append(std::string_view field, const char* typed) {
        (void)click(field);
        SDL_Event end{};
        end.type = SDL_EVENT_KEY_DOWN;
        end.key.key = SDLK_END;
        end.key.scancode = SDL_SCANCODE_END;
        end.key.down = true;
        SDL_Event text{};
        text.type = SDL_EVENT_TEXT_INPUT;
        text.text.text = typed;
        (void)harness.frame(std::array{end});
        (void)harness.frame(std::array{text});
        (void)harness.frame();
    }
    [[nodiscard]] auto draws(std::string_view text) const -> bool {
        return harness.drawn_text().find(text) != std::string::npos;
    }
    [[nodiscard]] auto save() -> std::optional<wormedit::ui::project_output_group_action_t> {
        for (const auto& frame : click("Save"))
            if (frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE)
                return frame.get().project_output_group;
        return {};
    }
};
} // namespace

TEST_CASE("An osu! target sets HP and OD for each of its charts",
          "[frontend-state][event-harness][osu-export-settings]") {
    target_form_fixture_t f{wormedit::format_family_t::osu_mania};
    CHECK(f.draws("HP and OD go from 0 to 10"));
    f.append("6.2", "5");
    const auto saved = f.save();
    REQUIRE(saved);
    // A chart whose values stay as they were is not part of the edit.
    CHECK(saved->osu_difficulties == std::vector<wormedit::osu_difficulty_edit_t>{
        {.chart = wormedit::chart_id_t{2}, .value = {.hp_drain = "6.25", .overall_difficulty = "7.1"}}});
}

TEST_CASE("An osu! target with an impossible OD cannot be saved",
          "[frontend-state][event-harness][osu-export-settings]") {
    target_form_fixture_t f{wormedit::format_family_t::osu_mania};
    f.append("8.4", ".1");
    CHECK(f.draws("Hard: "));
    CHECK_FALSE(f.save());
}

TEST_CASE("Other targets have no osu! settings", "[frontend-state][event-harness][osu-export-settings]") {
    target_form_fixture_t f{wormedit::format_family_t::stepmania};
    CHECK_FALSE(f.draws("HP and OD go from 0 to 10"));
    CHECK_FALSE(f.draws("6.2"));
    const auto saved = f.save();
    REQUIRE(saved);
    CHECK(saved->osu_difficulties.empty());
}

TEST_CASE("A new frontend session does not inherit an invalid export draft for the same song",
          "[frontend-state][event-harness][osu-export-settings]") {
    {
        target_form_fixture_t first{wormedit::format_family_t::osu_mania};
        first.append("8.4", ".1");
        REQUIRE_FALSE(first.save());
    }
    target_form_fixture_t next{wormedit::format_family_t::stepmania};
    CHECK_FALSE(next.draws("HP and OD go from 0 to 10"));
    const auto saved = next.save();
    REQUIRE(saved);
    CHECK(saved->osu_difficulties.empty());
}
