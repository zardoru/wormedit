#include "bms_program_evaluations.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace wormedit {
namespace {
auto over_budget() -> std::unexpected<error_t<failure_code_t>> {
    return std::unexpected(error_t<failure_code_t>{failure_code_t::capacity_exceeded,
        "Scoped edit exceeds its bounded evaluation budget."});
}

auto first_value_outside(const std::set<std::int64_t>& values, std::int64_t first) -> std::int64_t {
    while (values.contains(first)) ++first;
    return first;
}

// A #RANDOM or #SWITCH that branches, with the values that lead to different charts.
struct selector_t {
    branch_id_t id;
    std::vector<std::int64_t> values;
};

struct program_selectors_t {
    const bms_program_t& program;
    std::vector<selector_t> selectors;
    bool has_fixed_random{};
    bool has_fixed_switch{};

    static auto from(const bms_program_t& program) -> program_selectors_t {
        program_selectors_t result{.program = program};
        std::map<std::uint64_t, std::set<std::int64_t>> named;
        std::set<std::uint64_t> with_default;
        for (const auto& node : program.nodes()) {
            result.has_fixed_random |= std::holds_alternative<bms_set_random_t>(node.value);
            result.has_fixed_switch |= std::holds_alternative<bms_set_switch_t>(node.value);
            const auto selector = program.conditional_selector(node.id);
            if (!selector) continue;
            if (const auto value = arm_value(node)) named[selector->value].insert(*value);
            else with_default.insert(selector->value);
        }
        for (const auto& node : program.nodes()) {
            auto values = values_of(node, named[node.id.value], with_default.contains(node.id.value));
            if (!values.empty()) result.selectors.push_back({node.id, std::move(values)});
        }
        return result;
    }

    static auto arm_value(const bms_program_node_t& node) -> std::optional<std::int64_t> {
        if (const auto* arm = std::get_if<bms_if_scope_t>(&node.value)) return arm->value;
        if (const auto* arm = std::get_if<bms_else_if_scope_t>(&node.value)) return arm->value;
        if (const auto* arm = std::get_if<bms_case_scope_t>(&node.value)) return arm->value;
        return std::nullopt;
    }

    static auto values_of(const bms_program_node_t& node, const std::set<std::int64_t>& named,
                          bool has_default) -> std::vector<std::int64_t> {
        std::vector<std::int64_t> values;
        if (const auto* random = std::get_if<bms_random_scope_t>(&node.value)) {
            std::ranges::copy_if(named, std::back_inserter(values), [&](auto value) {
                return value >= 1 && value <= random->range;
            });
            if (const auto other = first_value_outside(named, 1); other <= random->range)
                values.push_back(other);
        } else if (std::holds_alternative<bms_switch_scope_t>(node.value)) {
            values.assign(named.begin(), named.end());
            if (has_default) values.push_back(first_value_outside(named, 0));
        }
        return values;
    }

    // A #SETRANDOM or #SETSWITCH only acts where no choice was made.
    [[nodiscard]] auto can_be_fixed(const selector_t& selector) const -> bool {
        const auto is_random = std::holds_alternative<bms_random_scope_t>(program.find(selector.id)->value);
        return is_random ? has_fixed_random : has_fixed_switch;
    }
};

using choices_t = std::map<std::uint64_t, std::int64_t>;

auto evaluation_of(const program_selectors_t& selectors, const choices_t& choices) -> bms_program_evaluation_t {
    bms_program_evaluation_t evaluation;
    for (const auto& selector : selectors.selectors) {
        const auto found = choices.find(selector.id.value);
        evaluation.selections.push_back(
            {selector.id, found == choices.end() ? selector.values.front() : found->second});
    }
    return evaluation;
}

// Finds the choices that lead to a selector, outermost blocks included.
class route_finder_t {
public:
    explicit route_finder_t(const program_selectors_t& selectors) : program_(selectors.program) {
        for (const auto& selector : selectors.selectors) values_.emplace(selector.id.value, &selector.values);
    }

    // Nothing when no outcome reaches the selector, as in #IF 2 inside #IF 1.
    [[nodiscard]] auto route_to(branch_id_t selector, std::int64_t value) const -> std::optional<choices_t> {
        choices_t choices{{selector.value, value}};
        for (auto arm = program_.parent(selector); arm; arm = program_.parent(*arm)) {
            const auto owner = program_.conditional_selector(*arm);
            if (!owner) continue;
            const auto needed = value_entering(*program_.find(*arm), *owner);
            if (!needed) return std::nullopt;
            const auto [known, inserted] = choices.emplace(owner->value, *needed);
            if (!inserted && known->second != *needed) return std::nullopt;
        }
        return choices;
    }

private:
    [[nodiscard]] auto value_entering(const bms_program_node_t& arm, branch_id_t selector) const
        -> std::optional<std::int64_t> {
        if (const auto value = program_selectors_t::arm_value(arm)) return value;
        const auto found = values_.find(selector.value);
        if (found == values_.end()) return std::nullopt;
        // #DEF takes the one value no #CASE names, #ELSE any value its group leaves over.
        if (std::holds_alternative<bms_case_scope_t>(arm.value)) return found->second->back();
        const auto taken = values_before(arm);
        const auto left = std::ranges::find_if(*found->second, [&](auto value) { return !taken.contains(value); });
        return left == found->second->end() ? std::nullopt : std::optional{*left};
    }

    [[nodiscard]] auto values_before(const bms_program_node_t& arm) const -> std::set<std::int64_t> {
        std::set<std::int64_t> taken;
        for (const auto* previous = arm_before(arm); previous; previous = arm_before(*previous))
            if (const auto value = program_selectors_t::arm_value(*previous)) taken.insert(*value);
        return taken;
    }

    [[nodiscard]] auto arm_before(const bms_program_node_t& arm) const -> const bms_program_node_t* {
        if (const auto* next = std::get_if<bms_else_if_scope_t>(&arm.value)) return program_.find(next->previous_arm);
        if (const auto* last = std::get_if<bms_else_scope_t>(&arm.value)) return program_.find(last->previous_arm);
        return nullptr;
    }

    const bms_program_t& program_;
    std::map<std::uint64_t, const std::vector<std::int64_t>*> values_;
};

auto can_join(const choices_t& choices, const choices_t& route) -> bool {
    return std::ranges::all_of(route, [&](const auto& choice) {
        const auto found = choices.find(choice.first);
        return found == choices.end() || found->second == choice.second;
    });
}
} // namespace

auto every_bms_combination(const bms_program_t& program, std::size_t maximum) -> bms_program_evaluations_t {
    if (!maximum) return std::unexpected(error_t<failure_code_t>{failure_code_t::capacity_exceeded,
        "Scoped publication needs an evaluation budget."});
    const auto selectors = program_selectors_t::from(program);
    std::vector<bms_program_evaluation_t> candidates(1);
    for (const auto& selector : selectors.selectors) {
        const auto include_unset = selectors.can_be_fixed(selector);
        if (selector.values.size() + static_cast<std::size_t>(include_unset) > maximum / candidates.size())
            return over_budget();
        std::vector<bms_program_evaluation_t> expanded;
        for (const auto& candidate : candidates) {
            // Leaving this choice unset exercises authored SETRANDOM/SETSWITCH.
            // Explicit preview choices override settings and cannot prove them valid.
            if (include_unset) expanded.push_back(candidate);
            for (const auto value : selector.values) {
                auto evaluation = candidate;
                evaluation.selections.push_back({selector.id, value});
                expanded.push_back(std::move(evaluation));
            }
        }
        candidates = std::move(expanded);
    }
    return candidates;
}

auto every_bms_value_once(const bms_program_t& program, std::size_t maximum) -> bms_program_evaluations_t {
    const auto selectors = program_selectors_t::from(program);
    const route_finder_t routes(selectors);
    std::vector<choices_t> pending;
    for (const auto& selector : selectors.selectors)
        for (const auto value : selector.values)
            if (auto route = routes.route_to(selector.id, value)) pending.push_back(std::move(*route));

    std::vector<bms_program_evaluation_t> evaluations;
    // No choice at all exercises authored SETRANDOM/SETSWITCH.
    if (selectors.has_fixed_random || selectors.has_fixed_switch) evaluations.emplace_back();
    while (!pending.empty()) {
        if (evaluations.size() >= maximum) return over_budget();
        choices_t choices;
        std::erase_if(pending, [&](const choices_t& route) {
            if (!can_join(choices, route)) return false;
            choices.insert(route.begin(), route.end());
            return true;
        });
        evaluations.push_back(evaluation_of(selectors, choices));
    }
    return evaluations;
}
} // namespace wormedit
