#pragma once

// A parsed native project. The arrays that make a project large are held as the records they
// decode to, and everything else as JSON. Loading and journal replay both work on this tree.
#include "native_project_value_codec.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace wormedit::native_project_internal {

// Where a project keeps each kind of large array: its key, and how deep it is nested, counting
// the document and the array itself.
struct native_array_place_t {
    std::string_view key;
    std::size_t depth{};
};
template<class Record> inline constexpr native_array_place_t native_array_place{};
template<> inline constexpr native_array_place_t native_array_place<note_t>{"notes", 7};
template<> inline constexpr native_array_place_t native_array_place<bgm_event_t>{"bgm_events", 7};
template<> inline constexpr native_array_place_t native_array_place<bms_content_item_t>{"items", 9};

struct native_array_t {
    std::variant<std::vector<note_t>, std::vector<bgm_event_t>, std::vector<bms_content_item_t>> records;
    std::size_t bytes{}; // Of its saved text.
    native_extent_t extent;
};

struct native_tree_size_t {
    std::size_t bytes{};
    std::size_t json_nodes{};
    std::size_t retained_nodes{}; // Not counting what is held as records.
};

struct native_tree_t {
    [[nodiscard]] static auto from(std::string_view text, native_project_limits_t limits)
        -> result_t<native_tree_t, error_t<failure_code_t>>;
    // Holds every array as JSON, which is what schema migrations edit.
    [[nodiscard]] static auto from_json_only(std::string_view text, native_project_limits_t limits)
        -> result_t<native_tree_t, error_t<failure_code_t>>;

    [[nodiscard]] auto has_schema(std::uint32_t version) const -> bool;
    // The records `value` stands for, or null when it is ordinary JSON.
    [[nodiscard]] auto find(const nlohmann::json& value) -> native_array_t*;
    [[nodiscard]] auto measure(const nlohmann::json& value) const -> native_tree_size_t;
    // Turns large arrays that are still JSON into records, except any that do not decode. Returns
    // how many JSON values the tree no longer holds.
    auto adopt_arrays() -> std::size_t;

    // Records appear in the tree as an empty binary value whose subtype is their index in `arrays`.
    // JSON text cannot spell a binary value.
    nlohmann::json root;
    std::vector<native_array_t> arrays;
};

[[nodiscard]] auto decode_native_tree(native_tree_t tree, native_project_limits_t limits) -> native_project_parse_outcome_t;

inline auto find_native_field(nlohmann::json& owner, std::string_view key) -> nlohmann::json* {
    if (!owner.is_object()) return nullptr;
    const auto found = owner.find(key);
    return found == owner.end() ? nullptr : &*found;
}

template<class Visit> void for_each_native_entry(nlohmann::json& owner, std::string_view key, const Visit& visit) {
    auto* entries = find_native_field(owner, key);
    if (!entries || !entries->is_array()) return;
    for (auto& entry : *entries) visit(entry);
}

// Calls visit(std::type_identity<Record>, value) for the value found at each large array's place, in
// document order: every measure's notes then BGM events, then every BMS chart's items.
template<class Visit> void visit_native_arrays(nlohmann::json& document, const Visit& visit) {
    const auto visit_field = [&]<class Record>(nlohmann::json& owner, std::type_identity<Record> record) {
        if (auto* value = find_native_field(owner, native_array_place<Record>.key)) visit(record, *value);
    };
    for_each_native_entry(document, "charts", [&](auto& chart) {
        for_each_native_entry(chart, "measures", [&](auto& measure) {
            visit_field(measure, std::type_identity<note_t>{});
            visit_field(measure, std::type_identity<bgm_event_t>{});
        });
    });
    for_each_native_entry(document, "prepared_bms_programs", [&](auto& owner) {
        for_each_native_entry(owner, "nodes", [&](auto& node) {
            auto* items = &node;
            for (const auto key : native_bms_content_fields)
                if (items) items = find_native_field(*items, key);
            if (items) visit(std::type_identity<bms_content_item_t>{}, *items);
        });
    });
}

} // namespace wormedit::native_project_internal
