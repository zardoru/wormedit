#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace wormedit {

enum class storyboard_opcode_t : std::uint8_t {
    fade,
    move,
    move_x,
    move_y,
    scale,
    vector_scale,
    rotate,
    color,
};

struct storyboard_command_t {
    storyboard_opcode_t opcode{storyboard_opcode_t::fade};
    std::int32_t easing{};
    std::int64_t start_time_ms{};
    std::int64_t end_time_ms{};
    std::array<double, 4> from{};
    std::array<double, 4> to{};
    std::uint8_t value_count{};
    std::uint64_t source_order{};

    auto operator==(const storyboard_command_t&) const -> bool = default;
};

enum class storyboard_node_kind_t : std::uint8_t {
    command,
    loop,
    retained_line,
};

// Loop children keep their OSB-relative timestamps. The evaluator computes
// the active iteration arithmetically, so even very large iteration counts do
// not create a correspondingly large event list.
struct storyboard_node_t {
    storyboard_node_kind_t kind{storyboard_node_kind_t::command};
    storyboard_command_t command;
    std::int64_t loop_start_time_ms{};
    std::uint64_t loop_iteration_count{};
    std::uint64_t source_order{};
    std::string retained_line;
    std::vector<storyboard_node_t> children;

    auto operator==(const storyboard_node_t&) const -> bool = default;
};

struct storyboard_sprite_t {
    std::uint64_t stable_id{};
    std::uint64_t source_order{};
    std::string layer;
    std::string origin;
    std::string path;
    double x{};
    double y{};
    std::vector<storyboard_node_t> nodes;

    auto operator==(const storyboard_sprite_t&) const -> bool = default;
};

struct storyboard_top_level_line_t {
    std::uint64_t source_order{};
    std::string text;

    auto operator==(const storyboard_top_level_line_t&) const -> bool = default;
};

struct storyboard_document_model_t {
    std::vector<storyboard_sprite_t> sprites;
    std::vector<storyboard_top_level_line_t> retained_top_level_lines;

    auto operator==(const storyboard_document_model_t&) const -> bool = default;
};

} // namespace wormedit
