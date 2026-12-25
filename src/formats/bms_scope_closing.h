#pragma once
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace wormedit {
// A #ENDIF or #ENDRANDOM the source leaves out, and the line it belongs before.
struct bms_missing_close_t {
    std::string_view directive;
    std::size_t before_line{};
    auto operator==(const bms_missing_close_t&) const -> bool = default;
};

// What it takes to close every block exactly once.
struct bms_scope_repair_t {
    std::vector<bms_missing_close_t> missing;
    // Lines with a #ENDIF or #ENDRANDOM that closes nothing. Players pass over them.
    std::vector<std::size_t> stray;
    [[nodiscard]] auto is_needed() const -> bool { return !missing.empty() || !stray.empty(); }
};

// Finds where LR2 and beatoraja end the #RANDOM and #IF blocks a source never
// closes. Neither player needs #ENDRANDOM: a #RANDOM lasts until the next one, and
// only #IF looks at it, so an unclosed #RANDOM ends after its last #IF block. An
// unclosed #IF ends at the next #IF or #RANDOM, or with the block around it.
// #SWITCH is never closed here: #ENDSW may not be left out, nor stand alone.
class bms_scope_closing_t {
public:
    void read(std::size_t line, std::string_view token, std::string_view value);
    [[nodiscard]] auto finish(std::size_t line_count) && -> bms_scope_repair_t;

private:
    enum class scope_t { random, if_group, switch_block };
    enum class action_t { open, next_arm, close };
    struct directive_t {
        std::string_view name;
        action_t action{action_t::open};
        scope_t scope{scope_t::random};
        [[nodiscard]] static auto from(std::string_view token) -> const directive_t*;
    };
    struct open_scope_t {
        scope_t kind{scope_t::random};
        std::size_t after_last_if{};
        std::optional<std::size_t> first_inner_selector;
    };

    void open(std::size_t line, scope_t kind);
    auto close_down_to(scope_t kind, std::size_t line) -> bool;
    void close_missing(std::size_t line);
    void close_present(std::size_t line);
    void end_if_group(const open_scope_t& group, std::size_t end);

    std::vector<open_scope_t> open_;
    std::vector<bms_missing_close_t> missing_;
    std::vector<std::size_t> stray_;
};
} // namespace wormedit
