#pragma once

#include <array>
#include <cstdint>

namespace wormedit {
enum class timing_position_policy_t { musical, audio };
struct timing_anchoring_t {
    timing_position_policy_t positions{timing_position_policy_t::musical};
    bool allow_quantization{};
    auto operator==(const timing_anchoring_t&) const -> bool = default;
};

// Factors available to both sides of the exact range-warp ratio: 2^0..2^3,
// with optional factors of 3 and 5.
inline constexpr std::array<std::uint64_t, 16> bpm_range_warp_factors{
    1, 2, 3, 4, 5, 6, 8, 10, 12, 15, 20, 24, 30, 40, 60, 120};
} // namespace wormedit
