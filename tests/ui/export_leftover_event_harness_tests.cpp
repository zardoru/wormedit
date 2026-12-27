#include "nuklear_event_harness.h"
#include "ui/frontend/compose_request.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <optional>
#include <string>

using namespace wormedit;

namespace {
struct export_question_t {
    nuklear_event_harness_t harness{960, 720};

    explicit export_question_t(std::string_view replaced) {
        auto& compose = harness.view().compose;
        compose.export_confirmation_required = true;
        compose.export_confirmation_message = "Other charts in the export folder";
        compose.export_confirmation_detail = replaced;
        compose.export_confirmation_leftover_charts = "osu/old.osu\nosu/older.osu\n";
        (void)harness.frame();
        (void)harness.frame();
    }
    // The confirmation that a click on `label` sends.
    [[nodiscard]] auto click(const std::string& label) -> std::optional<ui::compose_request_t> {
        const auto text = harness.drawn_text_center(label);
        INFO(label);
        REQUIRE(text);
        for (const auto& frame : test::click_at(harness, text->first, text->second))
            if (frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_CONFIRM_OUTPUT_EXPORT) return frame.get().compose;
        return std::nullopt;
    }
};
}

TEST_CASE("The export question deletes other charts only when their box is checked",
          "[frontend-state][event-harness][export-leftovers]") {
    const auto checked = GENERATE(false, true);
    const auto replaced = GENERATE(std::string_view{}, std::string_view{"osu!: osu/new.osu"});
    export_question_t question{replaced};
    // Each on its own line.
    CHECK(question.harness.drawn_text_center("osu/old.osu").has_value());
    CHECK(question.harness.drawn_text_center("osu/older.osu").has_value());
    CHECK(question.harness.drawn_text_center("These files already exist. Replace them for this run?").has_value() ==
          !replaced.empty());
    if (checked) CHECK_FALSE(question.click("Delete these charts permanently"));
    const auto confirmed = question.click(replaced.empty() ? "Export" : "Replace");
    REQUIRE(confirmed);
    CHECK(confirmed->resource.deletes_leftover_charts == checked);
}

TEST_CASE("The export question forgets the checked box", "[frontend-state][event-harness][export-leftovers]") {
    export_question_t question{""};
    (void)question.click("Delete these charts permanently");
    question.harness.view().compose.export_confirmation_required = false;
    (void)question.harness.frame();
    question.harness.view().compose.export_confirmation_required = true;
    (void)question.harness.frame();
    (void)question.harness.frame();
    const auto confirmed = question.click("Export");
    REQUIRE(confirmed);
    CHECK_FALSE(confirmed->resource.deletes_leftover_charts);
}
