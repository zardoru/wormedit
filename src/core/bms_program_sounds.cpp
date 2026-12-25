#include "bms_program_sounds.h"
#include "bms_native_content_internal.h"

#include <algorithm>
#include <map>
#include <utility>

namespace wormedit {
namespace {

using resources_of_identifier_t = std::map<std::pair<bms_resource_namespace_t, std::string>, std::set<resource_id_t>>;

template <typename Visit> void for_each_item(const bms_program_t& program, const Visit& visit) {
    for (const auto& node : program.nodes())
        if (const auto* chart = std::get_if<bms_chart_content_t>(&node.value))
            for (const auto& item : chart->items) visit(item);
}

// Branches may give one identifier to different resources.
auto declared_resources(const bms_program_t& program) -> resources_of_identifier_t {
    resources_of_identifier_t result;
    for_each_item(program, [&](const bms_content_item_t& item) {
        if (const auto* declaration = std::get_if<bms_resource_declaration_t>(&item.value))
            result[{declaration->name_space, declaration->identifier}].insert(declaration->resource);
    });
    return result;
}

auto used_resources(const bms_content_item_t& item, const resources_of_identifier_t& declared) -> std::set<resource_id_t> {
    if (std::holds_alternative<bms_resource_declaration_t>(item.value)) return {};
    if (const auto reference = item.resource_identifier()) {
        const auto found = declared.find({reference->name_space, reference->identifier});
        return found == declared.end() ? std::set<resource_id_t>{} : found->second;
    }
    const auto* native = std::get_if<bms_native_content_t>(&item.value);
    const auto resource = native ? event_resource(native->payload()) : std::nullopt;
    return resource && *resource ? std::set{*resource} : std::set<resource_id_t>{};
}

auto is_bgm(const bms_content_item_t& item) -> bool {
    const auto* native = std::get_if<bms_native_content_t>(&item.value);
    return std::holds_alternative<bms_bgm_content_t>(item.value) ||
           (native && std::holds_alternative<bgm_event_t>(native->payload()));
}

} // namespace

auto count_program_uses(const bms_program_t& program) -> resource_reference_counts_t {
    const auto declared = declared_resources(program);
    resource_reference_counts_t uses, hold_ends;
    for_each_item(program, [&](const bms_content_item_t& item) {
        auto& counts = std::holds_alternative<bms_hold_endpoint_t>(item.value) ? hold_ends : uses;
        for (const auto resource : used_resources(item, declared)) ++counts[resource.value];
    });
    // A hold is one note with two ends.
    for (const auto& [resource, ends] : hold_ends) uses[resource] += (ends + 1) / 2;
    return uses;
}

auto sounds_of_notes(const bms_program_document_t& source) -> std::set<resource_id_t> {
    const auto& program = source.prepared().program;
    const auto declared = declared_resources(program);
    std::set<resource_id_t> sounds;
    for_each_item(program, [&](const bms_content_item_t& item) {
        if (!is_bgm(item)) sounds.merge(used_resources(item, declared));
    });
    return sounds;
}

auto without_resources(const bms_program_document_t& source, const std::set<resource_id_t>& resources)
    -> result_t<std::shared_ptr<const bms_program_document_t>, std::string> {
    auto prepared = source.prepared();
    const auto declared = declared_resources(prepared.program);
    const auto is_dropped = [&](const bms_content_item_t& item) {
        if (const auto* declaration = std::get_if<bms_resource_declaration_t>(&item.value))
            return resources.contains(declaration->resource);
        return is_bgm(item) && std::ranges::any_of(used_resources(item, declared),
            [&](resource_id_t resource) { return resources.contains(resource); });
    };
    std::vector<bms_program_node_t> nodes(prepared.program.nodes().begin(), prepared.program.nodes().end());
    for (auto& node : nodes)
        if (auto* chart = std::get_if<bms_chart_content_t>(&node.value)) std::erase_if(chart->items, is_dropped);
    auto program = bms_program_t::from(std::move(nodes));
    if (!program) return std::unexpected(program.error().message);
    prepared.program = std::move(*program);
    std::erase_if(prepared.sound_layer_defaults,
                  [&](const auto& defaults) { return resources.contains(defaults.resource); });
    std::erase_if(prepared.resources, [&](const auto& resource) { return resources.contains(resource.id); });
    auto result = bms_program_document_t::from(source.difficulty(), std::move(prepared), source.evaluation());
    if (!result.value) return std::unexpected(result.diagnostics.empty() ? "The BMS chart cannot lose these sounds."
                                                                         : result.diagnostics.front().message);
    return std::move(*result.value);
}

} // namespace wormedit
