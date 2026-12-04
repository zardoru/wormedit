#pragma once

#include <wormedit/core/bms36.h>

namespace wormedit {

// One base-36 digit with lowercase accepted, as the scoped BMS importer and the channel map
// editor read slot text.
[[nodiscard]] constexpr auto is_bms36_digit_any_case(char byte) noexcept -> bool {
    return bms36_value(static_cast<unsigned char>(byte), bms36_case_policy_t::allow_lowercase) >= 0;
}

// One base-36 digit in the uppercase form the BMS writer emits and accepts.
[[nodiscard]] constexpr auto is_bms36_digit_uppercase(char byte) noexcept -> bool {
    return bms36_value(static_cast<unsigned char>(byte), bms36_case_policy_t::uppercase_only) >= 0;
}

} // namespace wormedit
