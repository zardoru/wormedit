#pragma once

#include <cmath>

namespace wormedit::ui {
struct compose_rect_t {
    double left{};
    double top{};
    double right{};
    double bottom{};
    template<class Rect>
    [[nodiscard]] static auto from(const Rect& rect) -> compose_rect_t {
        return {.left = rect.left, .top = rect.top, .right = rect.right, .bottom = rect.bottom};
    }
    [[nodiscard]] auto is_valid() const -> bool {
        constexpr double coordinate_limit = 10000000.0;
        return std::isfinite(left) && std::isfinite(top) && std::isfinite(right) &&
            std::isfinite(bottom) && right >= left && bottom >= top &&
            std::abs(left) <= coordinate_limit && std::abs(top) <= coordinate_limit &&
            std::abs(right) <= coordinate_limit && std::abs(bottom) <= coordinate_limit;
    }
    [[nodiscard]] auto contains(double x, double y) const -> bool {
        return x >= left && x < right && y >= top && y < bottom;
    }
    auto operator==(const compose_rect_t&) const -> bool = default;
};
} // namespace wormedit::ui
