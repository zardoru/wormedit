#pragma once

#include <cstdint>

// The overlap picker the canvas opens over a stacked BGA lane row.
struct compose_bga_stack_state_t {
    std::uint8_t kind{};
    bool open{};
    bool release_pending{};
    std::uint64_t project_id{};
    std::uint64_t chart_id{};
    std::uint64_t revision{};
    std::uint64_t row{};
};
