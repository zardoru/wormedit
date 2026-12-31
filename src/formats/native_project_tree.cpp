#include "native_project_tree.h"

#include "native_record_text.h"
#include "../core/fork_join.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>

namespace wormedit::native_project_internal {
namespace {
using json = nlohmann::json;
using failure_t = std::unexpected<error_t<failure_code_t>>;

auto limit_failure(std::string message) -> failure_t {
    return failure_t{{failure_code_t::capacity_exceeded, std::move(message)}};
}

// Counts values as the library reads them, and stops at the first one past a limit.
class extent_sax_t final : public nlohmann::json_sax<json> {
  public:
    explicit extent_sax_t(native_project_limits_t limits) : limits_(limits) {}
    auto extent() const -> native_extent_t { return extent_; }
    auto is_past_limit() const -> bool { return is_past_limit_; }

    auto null() -> bool override { return count(); }
    auto boolean(bool) -> bool override { return count(); }
    auto number_integer(number_integer_t) -> bool override { return count(); }
    auto number_unsigned(number_unsigned_t) -> bool override { return count(); }
    auto number_float(number_float_t, const string_t&) -> bool override { return count(); }
    auto string(string_t&) -> bool override { return count(); }
    auto binary(binary_t&) -> bool override { return count(); }
    auto key(string_t&) -> bool override { return true; }
    auto start_object(std::size_t) -> bool override { return open(); }
    auto start_array(std::size_t) -> bool override { return open(); }
    auto end_object() -> bool override { return close(); }
    auto end_array() -> bool override { return close(); }
    auto parse_error(std::size_t, const std::string&, const nlohmann::detail::exception&) -> bool override {
        return false;
    }

  private:
    auto count() -> bool {
        is_past_limit_ = ++extent_.json_nodes > limits_.maximum_json_nodes || level_ > limits_.maximum_nesting_depth;
        return !is_past_limit_;
    }
    auto open() -> bool {
        extent_.levels = std::max(extent_.levels, ++level_);
        return count();
    }
    auto close() -> bool {
        --level_;
        return true;
    }

    native_project_limits_t limits_;
    native_extent_t extent_;
    std::size_t level_{};
    bool is_past_limit_{};
};

struct parsed_json_t {
    // Measuring first bounds the tree before any of it is allocated. The library's own way to do
    // both at once, a parse callback, rescans the parent each time an object in it ends.
    static auto from(std::string_view text, native_project_limits_t limits)
        -> result_t<parsed_json_t, error_t<failure_code_t>> {
        limits.maximum_json_nodes =
            std::min(limits.maximum_json_nodes, native_project_limits_t::maximum_materialized_json_nodes);
        const auto extent = native_extent_t::from(text, limits);
        if (!extent) return std::unexpected(extent.error());
        return parsed_json_t{.value = json::parse(text), .extent = *extent};
    }
    json value;
    native_extent_t extent;
};

// Reads the array at `open` if its key says it is one of the large ones.
auto read_array(std::string_view text, std::size_t open, native_node_budget_t& budget) -> std::optional<native_array_t> {
    std::optional<native_array_t> result;
    const auto read_as = [&]<class Record>(std::type_identity<Record>) {
        constexpr auto key = native_array_place<Record>.key;
        // {"key":[ or ,"key":[ and never a longer key that ends the same way.
        const auto start = key.size() + 4;
        if (open < start || text[open - 1] != ':' || text[open - 2] != '"' || text[open - start + 1] != '"' ||
            text.substr(open - start + 2, key.size()) != key ||
            (text[open - start] != ',' && text[open - start] != '{')) return false;
        if (auto read = native_record_array_t<Record>::from(text.substr(open), budget); read && !read->records.empty())
            result = native_array_t{.records = std::move(read->records), .bytes = read->bytes, .extent = read->extent};
        return true;
    };
    (void)(read_as(std::type_identity<note_t>{}) || read_as(std::type_identity<bgm_event_t>{}) ||
           read_as(std::type_identity<bms_content_item_t>{}));
    return result;
}

// Project text with its large arrays taken out. The rest still parses as JSON, and the position of
// each empty array left behind says where its records belong.
struct lifted_text_t {
    struct array_t {
        std::string_view text; // In the original.
        std::size_t position{}; // Of the empty array that replaces it.
        native_array_t value;
    };
    std::string text;
    std::vector<array_t> arrays;

    static auto from(std::string_view original, std::size_t maximum_nodes) -> lifted_text_t {
        constexpr std::size_t section_bytes = 1024 * 1024;
        std::vector<std::vector<array_t>> sections(original.size() / section_bytes + 1);
        native_node_budget_t budget{maximum_nodes};
        fork_join(sections.size(), [&](std::size_t i) {
            sections[i] = read_section(original, i * section_bytes, (i + 1) * section_bytes, budget);
        }, maximum_codec_workers);
        lifted_text_t result;
        for (auto& section : sections) std::ranges::move(section, std::back_inserter(result.arrays));
        if (!result.arrays.empty()) result.remove_arrays(original);
        return result;
    }

    // The array whose empty replacement starts at `position`.
    auto find(std::size_t position) const -> std::optional<std::size_t> {
        const auto found = std::ranges::lower_bound(arrays, position, {}, &array_t::position);
        if (found == arrays.end() || found->position != position) return {};
        return static_cast<std::size_t>(found - arrays.begin());
    }

  private:
    // Reads the arrays that start in this section, including one that runs past its end.
    static auto read_section(std::string_view original, std::size_t begin, std::size_t end, native_node_budget_t& budget)
        -> std::vector<array_t> {
        std::vector<array_t> arrays;
        const auto section = original.substr(0, std::min(original.size(), end));
        for (auto open = section.find('[', begin); open != std::string_view::npos; open = section.find('[', begin)) {
            begin = open + 1;
            auto value = read_array(original, open, budget);
            if (!value) continue;
            // No accepted array contains another, so sections never overlap.
            begin = open + value->bytes;
            arrays.push_back({.text = original.substr(open, value->bytes), .value = std::move(*value)});
        }
        return arrays;
    }

    void remove_arrays(std::string_view original) {
        std::size_t removed{};
        for (const auto& array : arrays) removed += array.text.size() - 2;
        text.reserve(original.size() - removed);
        const auto* next = original.data();
        for (auto& array : arrays) {
            text.append(next, array.text.data());
            array.position = text.size();
            text += "[]";
            next = array.text.data() + array.text.size();
        }
        text.append(next, original.data() + original.size());
    }
};

// Adds what the arrays held to the extent of the text without them, and checks both limits.
auto is_within_limits(native_extent_t rest, const std::vector<lifted_text_t::array_t>& arrays,
    native_project_limits_t limits) -> bool {
    for (const auto& array : arrays) {
        rest.json_nodes += array.value.extent.json_nodes - 1;
        const auto depth = std::visit([]<class Record>(const std::vector<Record>&) {
            return native_array_place<Record>.depth;
        }, array.value.records);
        rest.levels = std::max(rest.levels, depth - 1 + array.value.extent.levels);
    }
    return rest.json_nodes <= limits.maximum_json_nodes && rest.levels <= limits.maximum_nesting_depth;
}

auto make_marker(std::size_t index) -> json { return json::binary({}, index); }
} // namespace

auto native_extent_t::from(const json& value) -> native_extent_t {
    native_extent_t result{.json_nodes = 1, .levels = value.is_structured() ? 1U : 0U};
    if (!value.is_structured()) return result;
    for (const auto& item : value) {
        const auto inner = from(item);
        result.json_nodes += inner.json_nodes;
        result.levels = std::max(result.levels, inner.levels + 1);
    }
    return result;
}

auto native_extent_t::from(std::string_view text, native_project_limits_t limits)
    -> result_t<native_extent_t, error_t<failure_code_t>> {
    extent_sax_t sax{limits};
    if (json::sax_parse(text, &sax)) return sax.extent();
    if (sax.is_past_limit()) return limit_failure("native project exceeds its JSON node or nesting-depth limit");
    return failure_t{{failure_code_t::invalid_data, "native project JSON is malformed"}};
}

auto native_tree_t::from_json_only(std::string_view text, native_project_limits_t limits)
    -> result_t<native_tree_t, error_t<failure_code_t>> {
    if (text.size() > limits.maximum_source_bytes)
        return limit_failure("native project exceeds the configured byte limit");
    auto parsed = parsed_json_t::from(text, limits);
    if (!parsed) return std::unexpected(parsed.error());
    return native_tree_t{.root = std::move(parsed->value)};
}

auto native_tree_t::from(std::string_view text, native_project_limits_t limits)
    -> result_t<native_tree_t, error_t<failure_code_t>> {
    if (text.size() > limits.maximum_source_bytes) return from_json_only(text, limits);
    auto lifted = lifted_text_t::from(text, limits.maximum_json_nodes);
    if (lifted.arrays.empty()) return from_json_only(text, limits);
    auto parsed = parsed_json_t::from(lifted.text, limits);
    if (!parsed) return std::unexpected(parsed.error());
    if (!is_within_limits(parsed->extent, lifted.arrays, limits))
        return limit_failure("native project exceeds its JSON node or nesting-depth limit");
    native_tree_t result{.root = std::move(parsed->value)};
    if (auto* document = find_native_field(result.root, "document"))
        visit_native_arrays(*document, [&](auto, json& value) {
            const auto index = value.is_array() ? lifted.find(value.start_pos()) : std::nullopt;
            if (!index) return;
            result.arrays.push_back(std::move(lifted.arrays[*index].value));
            value = make_marker(result.arrays.size() - 1);
        });
    // Something else in the project has one of these arrays, or a repeated key hid one.
    if (result.arrays.size() != lifted.arrays.size()) return from_json_only(text, limits);
    return result;
}

auto native_tree_t::has_schema(std::uint32_t version) const -> bool {
    const auto document = root.find("document");
    if (document == root.end() || !document->is_object()) return false;
    const auto schema = document->find("schema_version");
    return schema != document->end() && schema->is_number_unsigned() && *schema == version;
}

auto native_tree_t::find(const json& value) -> native_array_t* {
    return value.is_binary() ? &arrays.at(value.get_binary().subtype()) : nullptr;
}

auto native_tree_t::measure(const json& value) const -> native_tree_size_t {
    if (value.is_binary()) {
        const auto& array = arrays.at(value.get_binary().subtype());
        return {.bytes = array.bytes, .json_nodes = array.extent.json_nodes, .retained_nodes = 1};
    }
    if (!value.is_structured()) return {.bytes = value.dump().size(), .json_nodes = 1, .retained_nodes = 1};
    // Brackets, commas, and for objects each key with its colon.
    native_tree_size_t result{.bytes = 2 + (value.empty() ? 0 : value.size() - 1), .json_nodes = 1, .retained_nodes = 1};
    for (const auto& [key, item] : value.items()) {
        const auto inner = measure(item);
        result.bytes += inner.bytes + (value.is_object() ? json(key).dump().size() + 1 : 0);
        result.json_nodes += inner.json_nodes;
        result.retained_nodes += inner.retained_nodes;
    }
    return result;
}

auto native_tree_t::adopt_arrays() -> std::size_t {
    std::size_t released{};
    auto* document = find_native_field(root, "document");
    if (!document) return released;
    visit_native_arrays(*document, [&]<class Record>(std::type_identity<Record>, json& value) {
        if (!value.is_array() || value.empty()) return;
        std::vector<Record> records;
        records.reserve(value.size());
        try {
            for (const auto& entry : value) records.push_back(decode_native_value<Record>(entry));
        } catch (const json::exception&) {
            return;
        } catch (const std::logic_error&) {
            return;
        }
        const auto size = measure(value);
        arrays.push_back({.records = std::move(records), .bytes = size.bytes, .extent = native_extent_t::from(value)});
        value = make_marker(arrays.size() - 1);
        released += size.json_nodes - 1;
    });
    return released;
}

} // namespace wormedit::native_project_internal
