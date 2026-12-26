#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/timing.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_all.hpp>

#include <algorithm>
#include <iterator>
#include <span>
#include <string>
#include <string_view>

using namespace wormedit;
// Sources that break the format's rules in ways players accept.
namespace {
auto opened(std::string_view source) -> bms_parse_outcome_t {
    auto result = parse_bms_bytes(std::as_bytes(std::span{source}), {.lane_profile_id = "bme-7k-outside-scratch"});
    for (const auto& diagnostic : result.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE(result.value.song);
    return result;
}
auto chart_of(const bms_parse_outcome_t& result) -> const chart_document_t& {
    const auto* chart = result.value.song->prepared_bms_programs.front()->read_chart();
    REQUIRE(chart);
    return *chart;
}
auto notes_of(const chart_document_t& chart) -> std::vector<note_t> {
    std::vector<note_t> notes;
    for (const auto& measure : chart.measures) std::ranges::copy(measure.notes, std::back_inserter(notes));
    return notes;
}
auto message_of(const bms_parse_outcome_t& result, bms_parse_diagnostic_code_t code) -> std::string {
    const auto found = std::ranges::find(result.diagnostics, code, &bms_parse_diagnostic_t::code);
    return found == result.diagnostics.end() ? std::string{} : found->message;
}
void delete_first_root_note(document_history_t& history) {
    const auto difficulty = history.document.prepared_bms_programs.front()->difficulty();
    const auto target = bms_program_edit_target_t::from(history.document, difficulty);
    REQUIRE(target);
    const auto& items = std::get<bms_chart_content_t>(
        history.document.find_bms_program(difficulty)->prepared().program.find(target->chart)->value).items;
    const auto note = std::ranges::find_if(items, [](const auto& item) {
        return std::holds_alternative<bms_note_content_t>(item.value); });
    REQUIRE(note != items.end());
    document_command_transaction_t transaction(history);
    const auto staged = transaction.stage(bms_program_content_edit_batch_t{.target = *target,
        .edits = {bms_program_content_delete_t{.owner = {.scope = target->scope, .chart = target->chart,
            .item = note->id}}}, .label = "Delete note"});
    REQUIRE(transaction.finish_execution(staged).applied);
}
} // namespace

TEST_CASE("A BMS keeps its negative BPM and the measure of every note", "[unit][format][bms][player-tolerance]") {
    constexpr std::string_view source = "#BPM 120\n#WAV01 a.wav\n#BPM01 -120\n#BPM02 120\n"
                                        "#00108:01\n#00208:02\n#00111:0001\n#00211:01\n";
    const auto result = opened(source);
    const auto& chart = chart_of(result);
    CHECK(std::ranges::any_of(chart.bpms, [](const auto& bpm) { return bpm.beats_per_minute == signed_rational_t{-120, 1}; }));
    const auto notes = notes_of(chart);
    REQUIRE(notes.size() == 2);
    CHECK(notes.front().position.measure == chart.measures[1].id);
    CHECK(timing_index_t::from(chart).value);
    const auto written = write_bms(*result.value.song);
    REQUIRE(written.value);
    CHECK(written.value->contains("#BPM01 -120"));
}

TEST_CASE("A digit without a partner is left out of its channel line", "[unit][format][bms][player-tolerance]") {
    const auto result = opened("#WAV01 a.wav\n#00011:01010\n#00012:0\n");
    const auto notes = notes_of(chart_of(result));
    REQUIRE(notes.size() == 2);
    CHECK(notes.back().position.row * 2 == chart_of(result).divisions_per_standard_measure);
    CHECK(message_of(result, bms_parse_diagnostic_code_t::lone_payload_digit) ==
          "Left out the last digit of 2 channel lines, which has no partner (first on line 2).");
}

TEST_CASE("A close without its block is left out", "[unit][format][bms][player-tolerance]") {
    const auto result = opened("#WAV01 a.wav\n#ENDIF\n#RANDOM 2\n#IF 1\n#00011:01\n#ENDIF\n#ENDRANDOM\n#ENDRANDOM\n#00111:01\n");
    CHECK(message_of(result, bms_parse_diagnostic_code_t::stray_scope_close) ==
          "Left out 2 #ENDIF or #ENDRANDOM closing nothing (first on line 2).");
    const auto written = write_bms(*result.value.song);
    REQUIRE(written.value);
    CHECK(*written.value == "#WAV01 a.wav\n#RANDOM 2\n#IF 1\n#00011:01\n#ENDIF\n#ENDRANDOM\n#00111:01\n");
}

TEST_CASE("A long note without an end is a normal note", "[unit][format][bms][player-tolerance]") {
    const auto result = opened("#WAV01 a.wav\n#00051:0101\n#00151:01\n");
    const auto notes = notes_of(chart_of(result));
    REQUIRE(notes.size() == 2);
    CHECK(notes.front().kind == note_kind_t::hold);
    CHECK(notes.back().kind == note_kind_t::tap);
    CHECK(message_of(result, bms_parse_diagnostic_code_t::unpaired_long_note) ==
          "1 long note has no end and became a normal note.");
}

TEST_CASE("A chart with too many RANDOM combinations opens with a lighter check", "[unit][format][bms][player-tolerance]") {
    std::string source = "#WAV01 a.wav\n";
    for (int block = 0; block < 9; ++block)
        source += "#RANDOM 2\n#IF 1\n#00" + std::to_string(block) + "11:01\n#ENDIF\n#ENDRANDOM\n";
    const auto count = GENERATE(8, 9);
    if (count == 8) source.resize(source.rfind("#RANDOM"));
    const auto result = opened(source);
    CHECK(message_of(result, bms_parse_diagnostic_code_t::unproven_combinations).empty() == (count == 8));
}

TEST_CASE("An edited BMS writes a measure length that has no exact decimal", "[unit][format][bms][player-tolerance]") {
    auto result = opened("#WAV01 a.wav\n#00002:0.0416666666666667\n#00102:0.75\n#00111:01\n");
    const auto length = chart_of(result).measures.front().definition.length;
    auto history = document_history_t::from(std::move(*result.value.song));
    CHECK(length == rational_t{1, 24});
    delete_first_root_note(history);
    const auto written = write_bms(history.document);
    REQUIRE(written.value);
    CHECK(written.value->contains("#00102:0.75\n"));
    CHECK(chart_of(opened(*written.value)).measures.front().definition.length == length);
}
