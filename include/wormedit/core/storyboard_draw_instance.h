#pragma once

#include <cstdint>
#include <string_view>

namespace wormedit {

struct storyboard_draw_instance_t {
    std::uint64_t stable_id{};
    std::uint64_t source_order{};
    std::uint8_t layer_order{};
    std::string_view layer;
    std::string_view origin;
    std::string_view path;
    double x{};
    double y{};
    double scale_x{1.0};
    double scale_y{1.0};
    double rotation_radians{};
    double opacity{1.0};
    double red{255.0};
    double green{255.0};
    double blue{255.0};

    auto operator==(const storyboard_draw_instance_t&) const -> bool = default;
};

} // namespace wormedit
