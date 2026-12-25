#pragma once

#include <wormedit/core/rational.h>
#include <wormedit/core/vocabulary.h>

#include <span>
#include <string_view>

namespace wormedit {

struct sv_curve_preset_parameter_t {
    std::string_view name; // in the source's ctx.parameters
    const char* label{};
    const char* hint{};
    signed_rational_t value;
};

// A ready-made scroll curve. It is ordinary Lua source, which a recipe copies: a project keeps
// playing the curve it was made with, and nothing but the recipe form knows about presets.
struct sv_curve_preset_definition_t {
    sv_curve_preset_t id{};
    const char* label{};
    std::span<const sv_curve_preset_parameter_t> parameters;
    std::string_view source;
    // The factory in `source`, or empty when it returns the curve itself.
    std::string_view entry_point{};

    [[nodiscard]] static auto all() -> std::span<const sv_curve_preset_definition_t>;
    // Nothing for `custom`.
    [[nodiscard]] static auto find(sv_curve_preset_t id) -> const sv_curve_preset_definition_t*;
    [[nodiscard]] static auto find(std::string_view source) -> const sv_curve_preset_definition_t*;
};

} // namespace wormedit
