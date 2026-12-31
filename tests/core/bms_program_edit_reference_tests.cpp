#include "../support/bms_program_fixture.h"
#include <wormedit/core/bms_program_edit.h>

using namespace wormedit;
using namespace wormedit::test::bms_program;
namespace {
// Channel 31 is an invisible note whose #WAVFF was never declared: a pre-existing unresolved reference.
constexpr auto source = "#WAV01 a.wav\n#BPM 120\n#00111:01\n#00131:FF\n";
constexpr chart_id_t difficulty{9100};

auto history_from() -> document_history_t {
    auto input = prepared(source);
    auto owner = bms_program_document_t::from(difficulty, std::move(input), bms_program_evaluation_t{});
    REQUIRE(owner.value);
    return document_history_t::from(song_document_t{.id = song_id_t{9101},
        .prepared_bms_programs = {std::move(*owner.value)}});
}
auto items(const document_history_t& history, branch_id_t chart) -> const shared_blocks_t<bms_content_item_t>& {
    const auto& program = history.document.prepared_bms_programs.front()->prepared().program;
    return std::get<bms_chart_content_t>(program.find(chart)->value).items;
}
auto unresolved_item(const document_history_t& history, branch_id_t chart) -> const bms_content_item_t& {
    for (const auto& item : items(history, chart)) {
        const auto reference = item.resource_identifier();
        if (reference && reference->identifier == "FF" &&
            !std::holds_alternative<bms_resource_declaration_t>(item.value)) return item;
    }
    FAIL("fixture has no #WAVFF reference");
    return items(history, chart).front();
}
auto update(document_history_t& history, const bms_program_edit_target_t& destination,
    object_id_t item, bms_content_value_t value) -> document_command_result_t {
    document_command_transaction_t transaction(history);
    auto result = transaction.finish_execution(transaction.stage(bms_program_content_edit_batch_t{
        .target = destination, .edits = {bms_program_content_update_t{.owner = {.scope = destination.scope,
            .chart = destination.chart, .item = item}, .value = std::move(value)}}, .label = "Scoped update"}));
    for (const auto& diagnostic : result.diagnostics) UNSCOPED_INFO(diagnostic.message);
    return result;
}
} // namespace

TEST_CASE("Moving content keeps its pre-existing unresolved reference publishable", "[bms-program-edit]") {
    auto history = history_from();
    const auto destination = bms_program_edit_target_t::from(history.document, difficulty, std::nullopt);
    REQUIRE(destination);
    const auto& item = unresolved_item(history, destination->chart);
    auto value = item.value;
    // Timing edits re-place unrelated content to keep it in time; that is not a new reference.
    std::visit([](auto& content) {
        if constexpr (requires { content.position.fraction; }) content.position.fraction = {1, 4};
    }, value);
    REQUIRE(value != item.value);
    CHECK(update(history, *destination, item.id, std::move(value)).applied);
}

TEST_CASE("Retargeting content to another undeclared key is still refused", "[bms-program-edit]") {
    auto history = history_from();
    const auto destination = bms_program_edit_target_t::from(history.document, difficulty, std::nullopt);
    REQUIRE(destination);
    const auto& item = unresolved_item(history, destination->chart);
    auto value = item.value;
    std::visit([](auto& content) {
        if constexpr (requires { content.wav = std::string{"ZZ"}; }) content.wav = std::string{"ZZ"};
    }, value);
    REQUIRE(value != item.value);
    const auto result = update(history, *destination, item.id, std::move(value));
    CHECK_FALSE(result.applied);
    CHECK(history.undo.empty());
}
