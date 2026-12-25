#include "core/bms_program_evaluations.h"
#include "../support/bms_program_fixture.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>

using namespace wormedit;
using namespace wormedit::test::bms_program;

namespace {
using choice_t = std::pair<std::uint64_t, std::int64_t>;
// Every evaluation must show a chart, or it proves nothing.
auto reached(const bms_prepared_program_t& input, const bms_program_evaluations_t& evaluations) -> std::set<choice_t> {
    REQUIRE(evaluations);
    std::set<choice_t> choices;
    for (auto evaluation : *evaluations) {
        std::vector<branch_id_t> inactive;
        for (const auto& diagnostic : bms_program_projection_t::from(input, evaluation).diagnostics)
            if (diagnostic.code == failure_code_t::unavailable) inactive.push_back(diagnostic.node);
        for (const auto& selection : evaluation.selections)
            if (std::ranges::find(inactive, selection.branch) == inactive.end())
                choices.emplace(selection.branch.value, selection.selected_value);
    }
    return choices;
}
} // namespace

TEST_CASE("Checking every value once reaches nested, ELSE and DEF branches", "[unit][core][bms-program-evaluations]") {
    const auto input = prepared("#RANDOM 3\n#IF 1\n#ENDIF\n#IF 2\n#RANDOM 2\n#IF 1\n#ENDIF\n#ENDRANDOM\n"
                                "#ELSE\n#SWITCH 2\n#CASE 1\n#SKIP\n#DEF\n#ENDSW\n#ENDIF\n#ENDRANDOM\n");
    const auto every = reached(input, every_bms_combination(input.program));
    const auto once = every_bms_value_once(input.program);
    CHECK(reached(input, once) == every);
    CHECK(once->size() == 5); // IF 1, and two values each in the blocks of IF 2 and ELSE.
}

TEST_CASE("Independent blocks share evaluations", "[unit][core][bms-program-evaluations]") {
    std::string source;
    for (int block = 0; block < 12; ++block) source += "#RANDOM 3\n#IF 1\n#ENDIF\n#IF 2\n#ENDIF\n#ENDRANDOM\n";
    const auto input = prepared(source);
    CHECK_FALSE(every_bms_combination(input.program));
    const auto once = every_bms_value_once(input.program);
    CHECK(reached(input, once).size() == 36);
    CHECK(once->size() == 3);
}
