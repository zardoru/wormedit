#pragma once

#include <wormedit/core/bms36.h>

#include <compare>
#include <optional>
#include <string>

namespace wormedit {

// A two-digit BMS code. Callers decide when 00 is reserved or is padding.
class bms_slot_t {
public:
    [[nodiscard]] static constexpr auto from(std::size_t value) noexcept -> std::optional<bms_slot_t> {
        if (value >= bms_slot_count) return std::nullopt;
        return bms_slot_t{value};
    }

    [[nodiscard]] static constexpr auto from(std::string_view text,
        bms36_case_policy_t policy = bms36_case_policy_t::allow_lowercase) noexcept
        -> std::optional<bms_slot_t> {
        if (text.size() != 2) return std::nullopt;
        const auto high = bms36_value(static_cast<unsigned char>(text[0]), policy);
        const auto low = bms36_value(static_cast<unsigned char>(text[1]), policy);
        if (high < 0 || low < 0) return std::nullopt;
        return bms_slot_t{static_cast<std::size_t>(high) * bms36_digits.size() +
                          static_cast<std::size_t>(low)};
    }

    [[nodiscard]] static constexpr auto is_payload(std::string_view text,
        bms36_case_policy_t policy = bms36_case_policy_t::allow_lowercase) noexcept -> bool {
        if (text.empty() || text.size() % 2 != 0) return false;
        for (std::size_t offset = 0; offset < text.size(); offset += 2)
            if (!from(text.substr(offset, 2), policy)) return false;
        return true;
    }

    [[nodiscard]] constexpr auto value() const noexcept -> std::size_t { return value_; }
    [[nodiscard]] constexpr auto is_zero() const noexcept -> bool { return value_ == 0; }

    [[nodiscard]] auto to_text() const -> std::string {
        return {bms36_digits[value_ / bms36_digits.size()], bms36_digits[value_ % bms36_digits.size()]};
    }

    auto operator<=>(const bms_slot_t&) const = default;

private:
    constexpr explicit bms_slot_t(std::size_t value) noexcept : value_(value) {}

    std::size_t value_;
};

} // namespace wormedit
