#pragma once

#include "ui/frontend/frame_input.h"
#include "ui/frontend/compose.h"
#include <wormedit/core/interaction_actions.h>
#include <wormedit/core/result.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>

namespace wormedit::sys::compose_input_detail {

static_assert(static_cast<std::uint8_t>(wormedit::note_paint_intent_t::toggle) == 0);
static_assert(static_cast<std::uint8_t>(wormedit::note_paint_intent_t::draw) == 1);
static_assert(static_cast<std::uint8_t>(wormedit::note_paint_intent_t::erase) == 2);

struct admitted_note_paint_t {
    wormedit::note_paint_intent_t intent{};
    auto operator==(const admitted_note_paint_t&) const -> bool = default;
    [[nodiscard]] static auto from(std::uint8_t raw) -> std::optional<admitted_note_paint_t> {
        if (raw > 2) return std::nullopt;
        return admitted_note_paint_t{static_cast<wormedit::note_paint_intent_t>(raw)};
    }
};
struct admitted_semantic_layer_paint_t {
    wormedit::semantic_layer_paint_mode_t mode{};
    auto operator==(const admitted_semantic_layer_paint_t&) const -> bool = default;
    [[nodiscard]] static auto from(std::uint8_t raw)
        -> std::optional<admitted_semantic_layer_paint_t> {
        using mode_t = wormedit::semantic_layer_paint_mode_t;
        if (raw == 1) return admitted_semantic_layer_paint_t{mode_t::add};
        if (raw == 2) return admitted_semantic_layer_paint_t{mode_t::remove};
        return std::nullopt;
    }
};
struct admitted_bga_draw_t {
    bool erase{};
    auto operator==(const admitted_bga_draw_t&) const -> bool = default;
    [[nodiscard]] static auto from(std::uint8_t raw) -> std::optional<admitted_bga_draw_t> {
        if (raw != 1 && raw != 2) return std::nullopt;
        return admitted_bga_draw_t{raw == 2};
    }
};
inline auto admit_draw_source(const wormedit::ui::compose_input_action_t& input)
    -> std::optional<wormedit::ui::draw_source_t> {
    using wormedit::ui::draw_source_kind_t;
    using wormedit::ui::draw_source_t;
    using role_t = wormedit::resource_role_t;
    if (input.resource_role == role_t::sample)
        return draw_source_t{draw_source_kind_t::sound, input.resource_id};
    if (input.resource_role == role_t::bga)
        return draw_source_t{draw_source_kind_t::bga, input.resource_id};
    if (!input.resource_role && !input.resource_id.value)
        return draw_source_t{};
    return std::nullopt;
}

using admitted_compose_selector_t = std::variant<admitted_note_paint_t,
    admitted_semantic_layer_paint_t, admitted_bga_draw_t, wormedit::ui::draw_source_t, wormedit::span_handle_t,
    wormedit::ui::kiai_span_create_t, wormedit::ui::compose_recipe_command_t>;

using compose_selector_admission_t = wormedit::result_t<
    std::optional<admitted_compose_selector_t>, std::string_view>;

inline constexpr std::string_view unsupported_compose_selector_message =
    "Unsupported Compose input.";
inline constexpr std::string_view stale_export_cut_handle_message = "The export cut handle is stale.";

template <typename Admitted>
auto as_compose_selector(std::optional<Admitted> admitted,
    std::string_view message = unsupported_compose_selector_message) -> compose_selector_admission_t {
    if (!admitted) return std::unexpected{message};
    return std::optional<admitted_compose_selector_t>{admitted_compose_selector_t{*admitted}};
}

inline auto admit_span_handle(const wormedit::ui::compose_span_selector_t& selector)
    -> std::optional<wormedit::span_handle_t> {
    using enum wormedit::span_handle_t;
    const auto* handle = std::get_if<wormedit::span_handle_t>(&selector);
    if (handle && (*handle == begin || *handle == end || *handle == body)) return *handle;
    return std::nullopt;
}

inline auto admit_recipe_command(const wormedit::ui::compose_span_selector_t& selector)
    -> std::optional<wormedit::ui::compose_recipe_command_t> {
    using command_t = wormedit::ui::compose_recipe_command_t;
    const auto* command = std::get_if<command_t>(&selector);
    if (!command) return std::nullopt;
    using enum command_t;
    switch (*command) {
    case toggle_enabled:
    case materialize:
    case remove:
    case duplicate:
    case earlier:
    case later:
    case stack:
    case trim_overlap:
        return *command;
    }
    return std::nullopt;
}

inline auto admit_compose_input_selector(const wormedit::ui::compose_input_action_t& input)
    -> compose_selector_admission_t {
    using namespace wormedit;
    using namespace wormedit::ui;
    const auto raw_paint = input.paint_intent;
    const auto bga_or_bgm = input.resource_role == resource_role_t::bga ||
                            input.resource_role == resource_role_t::bgm;
    switch (input.kind) {
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN:
        if (bga_or_bgm) {
            return as_compose_selector(admitted_bga_draw_t::from(raw_paint));
        }
        if (input.resource_role && *input.resource_role != resource_role_t::sample)
            return std::unexpected{unsupported_compose_selector_message};
        return as_compose_selector(admitted_note_paint_t::from(raw_paint));
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE:
    case WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE:
        if (!bga_or_bgm) return std::optional<admitted_compose_selector_t>{};
        return as_compose_selector(admitted_bga_draw_t::from(raw_paint));
    case WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_BEGIN:
        return as_compose_selector(admitted_semantic_layer_paint_t::from(raw_paint));
    case WORM_UI_COMPOSE_INPUT_KIAI_SPAN_EDIT:
        if (std::holds_alternative<kiai_span_create_t>(input.span_selector))
            return as_compose_selector(std::optional{kiai_span_create_t{}});
        return as_compose_selector(admit_span_handle(input.span_selector));
    case WORM_UI_COMPOSE_INPUT_SPEED_SPAN_EDIT:
    case WORM_UI_COMPOSE_INPUT_PREVIEW_SPAN_EDIT:
    case WORM_UI_COMPOSE_INPUT_RECIPE_RANGE_EDIT:
        return as_compose_selector(admit_span_handle(input.span_selector));
    case WORM_UI_COMPOSE_INPUT_EXPORT_CUT_SPAN_EDIT:
        return as_compose_selector(admit_span_handle(input.span_selector),
                                   stale_export_cut_handle_message);
    case WORM_UI_COMPOSE_INPUT_RECIPE_COMMAND:
        return as_compose_selector(admit_recipe_command(input.span_selector),
                                    "Unknown SV recipe command.");
    case WORM_UI_COMPOSE_INPUT_DRAW_SOURCE:
        return as_compose_selector(admit_draw_source(input), "Unsupported Draw source.");
    default:
        return std::optional<admitted_compose_selector_t>{};
    }
}

} // namespace wormedit::sys::compose_input_detail
