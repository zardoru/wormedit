#pragma once

#include <wormedit/core/bms_program.h>

#include <cstddef>
#include <vector>

namespace wormedit {
// The #RANDOM and #SWITCH outcomes a chart is checked in. Values no arm names give
// the same chart, so one of them stands for the rest.
using bms_program_evaluations_t = result_t<std::vector<bms_program_evaluation_t>, error_t<failure_code_t>>;

// Every combination of values: proof for each chart the file can produce.
[[nodiscard]] auto every_bms_combination(const bms_program_t& program, std::size_t maximum = 256)
    -> bms_program_evaluations_t;

// Every value at least once, for programs with too many combinations. This proves
// each arm on its own, but not each pair of arms from independent blocks.
[[nodiscard]] auto every_bms_value_once(const bms_program_t& program, std::size_t maximum = 256)
    -> bms_program_evaluations_t;
} // namespace wormedit
