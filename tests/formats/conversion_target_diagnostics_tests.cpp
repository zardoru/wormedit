#include "formats/conversion_target_diagnostics.h"

#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <vector>
#include <span>
#include <string_view>

TEST_CASE("a reimport parse failure keeps its source line and the reimport code",
          "[format][conversion][diagnostics]") {
    // Line 3 is an invalid measure; the same input is pinned by the BMS parser's recovery test.
    constexpr std::string_view source = "#TITLE recover\r\nnot a command\n#00002:bad\r";
    const auto parsed = wormedit::parse_bms_bytes(
        std::as_bytes(std::span{source.data(), source.size()}), {});
    const auto failure = std::ranges::find_if(parsed.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::bms_parse_diagnostic_code_t::invalid_measure;
    });
    REQUIRE(failure != parsed.diagnostics.end());
    REQUIRE(failure->location.line == 3);

    wormedit::conversion_outcome_t outcome;
    wormedit::append_routed_diagnostics(outcome, parsed.diagnostics, wormedit::reimport_route,
                                        wormedit::format_family_t::bms, std::nullopt,
                                        wormedit::loss_policy_t::warn);

    const auto recorded = std::ranges::find_if(outcome.diagnostics, [&](const auto& diagnostic) {
        return diagnostic.message == failure->message;
    });
    REQUIRE(recorded != outcome.diagnostics.end());
    CHECK(recorded->code == wormedit::conversion_diagnostic_code_t::reimport_failed);
    CHECK(recorded->stage == wormedit::conversion_stage_t::reimport);
    CHECK(recorded->source_line == std::optional<std::size_t>{3});
    CHECK(recorded->path.empty());
}

TEST_CASE("a writer diagnostic without a line keeps the serialize code and an empty line",
          "[format][conversion][diagnostics]") {
    const std::vector<wormedit::bms_write_diagnostic_t> diagnostics{
        {.severity = wormedit::diagnostic_severity_t::error,
         .code = wormedit::bms_write_diagnostic_code_t::invalid_document,
         .message = "invalid",
         .location = "$.charts[0]"}};
    wormedit::conversion_outcome_t outcome;
    wormedit::append_routed_diagnostics(outcome, diagnostics, wormedit::serialize_route,
                                        wormedit::format_family_t::bms, std::nullopt,
                                        wormedit::loss_policy_t::warn);
    REQUIRE(outcome.diagnostics.size() == 1);
    CHECK(outcome.diagnostics.front().code == wormedit::conversion_diagnostic_code_t::target_diagnostic);
    CHECK(outcome.diagnostics.front().stage == wormedit::conversion_stage_t::serialize);
    CHECK(outcome.diagnostics.front().path == "$.charts[0]");
    CHECK_FALSE(outcome.diagnostics.front().source_line.has_value());
}
