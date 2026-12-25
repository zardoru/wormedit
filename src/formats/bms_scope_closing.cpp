#include "bms_scope_closing.h"
#include "../core/text_util.h"

#include <algorithm>
#include <array>
#include <utility>

namespace wormedit {
auto bms_scope_closing_t::directive_t::from(std::string_view token) -> const directive_t* {
    static constexpr std::array directives{
        directive_t{"RANDOM", action_t::open, scope_t::random},
        directive_t{"ENDRANDOM", action_t::close, scope_t::random},
        directive_t{"IF", action_t::open, scope_t::if_group},
        directive_t{"ELSEIF", action_t::next_arm, scope_t::if_group},
        directive_t{"ELIF", action_t::next_arm, scope_t::if_group},
        directive_t{"ELSE", action_t::next_arm, scope_t::if_group},
        directive_t{"ENDIF", action_t::close, scope_t::if_group},
        directive_t{"SWITCH", action_t::open, scope_t::switch_block},
        directive_t{"CASE", action_t::next_arm, scope_t::switch_block},
        directive_t{"DEF", action_t::next_arm, scope_t::switch_block},
        directive_t{"ENDSW", action_t::close, scope_t::switch_block},
    };
    const auto name = text_util::ascii_upper(token);
    const auto found = std::ranges::find(directives, std::string_view{name}, &directive_t::name);
    return found == directives.end() ? nullptr : &*found;
}

void bms_scope_closing_t::read(std::size_t line, std::string_view token, std::string_view value) {
    if (const auto* directive = directive_t::from(token)) {
        if (directive->action == action_t::open) {
            open(line, directive->scope);
            return;
        }
        const auto is_inside = close_down_to(directive->scope, line);
        if (directive->action != action_t::close) return;
        if (is_inside) close_present(line);
        else if (directive->scope != scope_t::switch_block) stray_.push_back(line);
        return;
    }
    // LR2 takes this common typo as #ENDIF; beatoraja does not.
    if (text_util::ascii_upper(token) != "END" || text_util::ascii_upper(value) != "IF") return;
    if (!close_down_to(scope_t::if_group, line)) return;
    open_.back().first_inner_selector.reset();
    close_missing(line + 1);
}

auto bms_scope_closing_t::finish(std::size_t line_count) && -> bms_scope_repair_t {
    while (!open_.empty()) {
        if (open_.back().kind == scope_t::switch_block) open_.pop_back();
        else close_missing(line_count);
    }
    // Inner blocks were recorded first, so equal lines keep the inner close first.
    std::ranges::stable_sort(missing_, {}, &bms_missing_close_t::before_line);
    return {.missing = std::move(missing_), .stray = std::move(stray_)};
}

void bms_scope_closing_t::open(std::size_t line, scope_t kind) {
    if (kind != scope_t::switch_block && !open_.empty() && !open_.back().first_inner_selector)
        open_.back().first_inner_selector = line;
    open_.push_back({.kind = kind, .after_last_if = line + 1});
}

// Ends the unclosed blocks inside the nearest open block of this kind. A #SWITCH
// is a boundary: a directive cannot reach a block outside it.
auto bms_scope_closing_t::close_down_to(scope_t kind, std::size_t line) -> bool {
    const auto target = std::find_if(open_.rbegin(), open_.rend(), [&](const auto& scope) {
        return scope.kind == kind || scope.kind == scope_t::switch_block;
    });
    if (target == open_.rend() || target->kind != kind) return false;
    for (auto inner = target - open_.rbegin(); inner > 0; --inner) close_missing(line);
    return true;
}

void bms_scope_closing_t::close_missing(std::size_t line) {
    const auto scope = open_.back();
    open_.pop_back();
    if (scope.kind == scope_t::random) {
        missing_.push_back({"#ENDRANDOM", scope.after_last_if});
        return;
    }
    const auto end = scope.first_inner_selector.value_or(line);
    missing_.push_back({"#ENDIF", end});
    end_if_group(scope, end);
}

void bms_scope_closing_t::close_present(std::size_t line) {
    const auto scope = open_.back();
    open_.pop_back();
    if (scope.kind == scope_t::if_group) end_if_group(scope, line + 1);
}

// The #IF blocks that followed an unclosed one belong to the same #RANDOM.
void bms_scope_closing_t::end_if_group(const open_scope_t& group, std::size_t end) {
    if (open_.empty()) return;
    auto& parent = open_.back().after_last_if;
    parent = std::max({parent, end, group.after_last_if});
}
} // namespace wormedit
