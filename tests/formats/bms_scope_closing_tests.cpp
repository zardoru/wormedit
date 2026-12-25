#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators_all.hpp>

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

using namespace wormedit;
namespace {
struct scope_closing_case_t {
    std::string_view name;
    std::string_view source;
    std::string_view closed;
};

auto parsed(std::string_view source) -> bms_parse_outcome_t {
    return parse_bms_bytes(std::as_bytes(std::span{source}), {.lane_profile_id = "bme-7k-outside-scratch"});
}
auto text_of(const std::vector<std::byte>& bytes) -> std::string {
    std::string text;
    for (const auto byte : bytes) text += std::to_integer<char>(byte);
    return text;
}
auto is_closing_warning(const bms_parse_diagnostic_t& diagnostic) -> bool {
    return diagnostic.code == bms_parse_diagnostic_code_t::missing_scope_close;
}

constexpr scope_closing_case_t closing_cases[]{
    {"the main chart after a RANDOM stays outside it",
     "#RANDOM 2\n#IF 1\n#00111:01\n#ENDIF\n#IF 2\n#00112:01\n#ENDIF\n#00211:01\n",
     "#RANDOM 2\n#IF 1\n#00111:01\n#ENDIF\n#IF 2\n#00112:01\n#ENDIF\n#ENDRANDOM\n#00211:01\n"},
    {"a RANDOM ends where the next one starts",
     "#RANDOM 2\n#IF 1\n#ENDIF\n#RANDOM 3\n#IF 1\n#ENDIF\n",
     "#RANDOM 2\n#IF 1\n#ENDIF\n#ENDRANDOM\n#RANDOM 3\n#IF 1\n#ENDIF\n#ENDRANDOM\n"},
    {"a closed RANDOM between two IFs of an open one stays nested",
     "#RANDOM 2\n#IF 1\n#ENDIF\n#RANDOM 3\n#IF 1\n#ENDIF\n#ENDRANDOM\n#IF 2\n#ENDIF\n",
     "#RANDOM 2\n#IF 1\n#ENDIF\n#RANDOM 3\n#IF 1\n#ENDIF\n#ENDRANDOM\n#IF 2\n#ENDIF\n#ENDRANDOM\n"},
    {"a RANDOM inside an IF ends with that IF",
     "#RANDOM 2\n#IF 1\n#RANDOM 3\n#IF 1\n#ENDIF\n#00111:01\n#ENDIF\n#ENDRANDOM\n",
     "#RANDOM 2\n#IF 1\n#RANDOM 3\n#IF 1\n#ENDIF\n#ENDRANDOM\n#00111:01\n#ENDIF\n#ENDRANDOM\n"},
    {"IF blocks that never end follow each other",
     "#RANDOM 3\n#IF 1\n#00111:01\n#IF 2\n#00112:01\n#IF 3\n#00113:01\n#ENDIF\n#00211:01\n",
     "#RANDOM 3\n#IF 1\n#00111:01\n#ENDIF\n#IF 2\n#00112:01\n#ENDIF\n#IF 3\n#00113:01\n#ENDIF\n#ENDRANDOM\n#00211:01\n"},
    {"ENDRANDOM ends the IF left open inside it",
     "#RANDOM 2\n#IF 1\n#00111:01\n#ENDRANDOM\n", "#RANDOM 2\n#IF 1\n#00111:01\n#ENDIF\n#ENDRANDOM\n"},
    {"END IF is the common misspelling of ENDIF",
     "#RANDOM 2\n#IF 1\n#00111:01\n#END IF\n#00211:01\n",
     "#RANDOM 2\n#IF 1\n#00111:01\n#END IF\n#ENDIF\n#ENDRANDOM\n#00211:01\n"},
    {"a RANDOM inside a CASE ends with the CASE",
     "#SWITCH 2\n#CASE 1\n#RANDOM 2\n#IF 1\n#ENDIF\n#CASE 2\n#00111:01\n#ENDSW\n",
     "#SWITCH 2\n#CASE 1\n#RANDOM 2\n#IF 1\n#ENDIF\n#ENDRANDOM\n#CASE 2\n#00111:01\n#ENDSW\n"},
    {"an unended last line keeps the file's line endings",
     "#RANDOM 2\r\n#IF 1\r\n#00111:01", "#RANDOM 2\r\n#IF 1\r\n#00111:01\r\n#ENDIF\r\n#ENDRANDOM"},
};
} // namespace

TEST_CASE("Unclosed BMS blocks end where LR2 and beatoraja end them", "[unit][format][bms][scope-closing]") {
    const auto& item = GENERATE_REF(from_range(closing_cases));
    INFO(item.name);
    const auto result = parsed(item.source);
    REQUIRE(result.value.song);
    REQUIRE(result.value.encoding.original_bytes);
    CHECK(text_of(*result.value.encoding.original_bytes) == item.closed);
    CHECK(std::ranges::count_if(result.diagnostics, is_closing_warning) == 1);
}

TEST_CASE("Closed BMS blocks are left as written", "[unit][format][bms][scope-closing]") {
    const auto source = GENERATE(as<std::string_view>{},
        "#RANDOM 2\n#RANDOM 3\n#IF 1\n#ENDIF\n#ENDRANDOM\n#IF 2\n#ENDIF\n#ENDRANDOM\n",
        "#RANDOM 2\n#IF 1\n#00111:01\n#ELSE\n#00112:01\n#ENDIF\n#ENDRANDOM\n", "#00111:01\n");
    const auto result = parsed(source);
    REQUIRE(result.value.song);
    CHECK(text_of(*result.value.encoding.original_bytes) == source);
    CHECK(std::ranges::none_of(result.diagnostics, is_closing_warning));
}

TEST_CASE("Saving a BMS never leaves a block open", "[unit][format][bms][scope-closing]") {
    const auto result = parsed("#WAV01 a.wav\n#RANDOM 2\n#IF 1\n#00111:01\n#IF 2\n#00112:01\n");
    REQUIRE(result.value.song);
    const auto written = write_bms(*result.value.song);
    REQUIRE(written.value);
    CHECK(*written.value ==
          "#WAV01 a.wav\n#RANDOM 2\n#IF 1\n#00111:01\n#ENDIF\n#IF 2\n#00112:01\n#ENDIF\n#ENDRANDOM\n");
}
