#include <wormedit/formats/native_project_delta.h>
#include <wormedit/core/bms_program_edit.h>
#include "native_project_tree.h"
#include "native_project_value_codec.h"
#include "native_record_text.h"
#include "../core/bms_native_content_internal.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace wormedit {
namespace {
using json = nlohmann::json;
using namespace native_project_internal;
constexpr std::array<std::string_view, 5> collection_keys{"id", "difficulty", "stable_id", "value/id", "chart"};

auto collection_identity(const json& value, std::string_view key) -> const json& {
    return value.at(json::json_pointer{"/" + std::string{key}});
}

struct value_delta_t {
    json patch = json::object();
    std::size_t removed_bytes{};
    auto operator==(const value_delta_t&) const -> bool = default;
};

auto identity(const json& value) -> std::uint64_t {
    if (!value.is_number_unsigned() || !value.get<std::uint64_t>())
        throw std::invalid_argument("Delta identity must be a nonzero unsigned integer.");
    return value.get<std::uint64_t>();
}
auto document_number(const json& value) -> std::uint64_t {
    if (!value.is_number_unsigned()) throw std::invalid_argument("Native document identity must be unsigned.");
    return value.get<std::uint64_t>();
}
auto array_key(const json& before, const json& after) -> std::string_view {
    for (const auto key : collection_keys) {
        const auto has_key = [key](const json& entry) {
            return entry.is_object() && entry.contains(json::json_pointer{"/" + std::string{key}});
        };
        if ((!before.empty() || !after.empty()) && std::ranges::all_of(before, has_key) && std::ranges::all_of(after, has_key))
            return key;
    }
    return {};
}
auto build_dom_delta(const json& before, const json& after) -> value_delta_t;
auto build_value_delta(const chart_document_t&, const chart_document_t&) -> value_delta_t;
auto build_value_delta(const measure_chunk_t&, const measure_chunk_t&) -> value_delta_t;
auto build_value_delta(const bms_program_node_t&, const bms_program_node_t&) -> value_delta_t;

// JSON numeric equality merges signed zero. Native saves retain its spelling,
// including inside otherwise equal arrays/objects, so compare encoded leaves.
auto is_encoded_equal(const json& before, const json& after) -> bool {
    if (before.type() != after.type() || before.size() != after.size()) return false;
    if (before.is_object()) {
        for (const auto& [key, value] : before.items())
            if (!after.contains(key) || !is_encoded_equal(value, after.at(key))) return false;
        return true;
    }
    if (before.is_array()) {
        for (std::size_t i = 0; i < before.size(); ++i)
            if (!is_encoded_equal(before[i], after[i])) return false;
        return true;
    }
    if (before.is_number_float()) return before.dump() == after.dump();
    return before == after;
}

auto build_object_delta(const json& before, const json& after) -> value_delta_t {
    value_delta_t result;
    json fields = json::object(), removed = json::array();
    for (const auto& [key, value] : before.items()) {
        if (after.contains(key)) continue;
        removed.push_back(key);
        result.removed_bytes += value.dump().size() + json(key).dump().size() + 2;
    }
    for (const auto& [key, value] : after.items()) {
        auto change = before.contains(key) ? build_dom_delta(before.at(key), value)
            : value_delta_t{.patch = {{"set", value}}};
        if (change.patch.empty()) continue;
        fields[key] = std::move(change.patch);
        result.removed_bytes += change.removed_bytes;
    }
    if (!fields.empty()) result.patch["fields"] = std::move(fields);
    if (!removed.empty()) result.patch["erase"] = std::move(removed);
    return result;
}

template<class Value> auto build_value_delta(const Value& before, const Value& after) -> value_delta_t {
    if constexpr (requires { before == after; }) {
        if (before == after) return {};
    }
    return build_dom_delta(encode_native_value(before), encode_native_value(after));
}

// Both typed and encoded collections use the same ID/order algebra. Typed values
// skip equality before encoding; encoded scoped owners retain the native pool form.
class collection_delta_t {
  public:
    explicit collection_delta_t(std::string_view key) { result_.patch["key"] = key; }
    void insert(std::uint64_t id, json value) { result_.patch["upsert"].push_back({{"id", id}, {"value", std::move(value)}}); }
    void update(std::uint64_t id, value_delta_t change) {
        if (change.patch.empty()) return;
        result_.patch["update"].push_back({{"id", id}, {"patch", std::move(change.patch)}});
        result_.removed_bytes += change.removed_bytes;
    }
    void remove(std::uint64_t id, const json& value) {
        result_.patch["remove"].push_back(id);
        result_.removed_bytes += value.dump().size() + 1;
    }
    auto finish(const std::vector<std::uint64_t>& before, const std::vector<std::uint64_t>& after) -> value_delta_t {
        if (before != after) result_.patch["order"] = after;
        if (result_.patch.size() == 1) result_.patch.clear();
        return std::move(result_);
    }
  private:
    value_delta_t result_;
};

template<class Values> auto build_collection_delta(const Values& before, const Values& after) -> value_delta_t {
    using Value = std::ranges::range_value_t<Values>;
    std::unordered_map<std::uint64_t, const Value*> previous;
    std::unordered_set<std::uint64_t> seen;
    previous.reserve(before.size());
    seen.reserve(after.size());
    std::vector<std::uint64_t> old_order, new_order;
    old_order.reserve(before.size());
    new_order.reserve(after.size());
    collection_delta_t result{"id"};
    for (const auto& value : before) {
        const auto id = value.id.value;
        if (!id || !previous.emplace(id, &value).second) throw std::invalid_argument("Ambiguous delta base identity.");
        old_order.push_back(id);
    }
    for (const auto& value : after) {
        const auto id = value.id.value;
        if (!id || !seen.insert(id).second) throw std::invalid_argument("Ambiguous delta result identity.");
        new_order.push_back(id);
        const auto found = previous.find(id);
        if (found == previous.end()) result.insert(id, encode_native_value(value));
        else result.update(id, build_value_delta(*found->second, value));
    }
    for (const auto id : old_order)
        if (!seen.contains(id)) result.remove(id, encode_native_value(*previous.at(id)));
    return result.finish(old_order, new_order);
}

struct encoded_collection_t {
    std::map<std::uint64_t, json> values;
    std::vector<std::uint64_t> order;
    [[nodiscard]] static auto from(const json& array, std::string_view key) -> encoded_collection_t {
        if (!array.is_array()) throw std::invalid_argument("Delta collection must be an array.");
        encoded_collection_t result;
        for (const auto& value : array) {
            const auto id = identity(collection_identity(value, key));
            if (!result.values.emplace(id, value).second) throw std::invalid_argument("Duplicate delta collection identity.");
            result.order.push_back(id);
        }
        return result;
    }
};
auto build_encoded_collection_delta(const json& before, const json& after, std::string_view key) -> value_delta_t {
    const auto previous = encoded_collection_t::from(before, key);
    const auto next = encoded_collection_t::from(after, key);
    collection_delta_t result{key};
    for (const auto id : next.order) {
        const auto& value = next.values.at(id);
        if (!previous.values.contains(id)) result.insert(id, value);
        else result.update(id, build_dom_delta(previous.values.at(id), value));
    }
    for (const auto id : previous.order)
        if (!next.values.contains(id)) result.remove(id, previous.values.at(id));
    return result.finish(previous.order, next.order);
}
auto build_dom_delta(const json& before, const json& after) -> value_delta_t {
    if (is_encoded_equal(before, after)) return {};
    if (before.is_object() && after.is_object()) return build_object_delta(before, after);
    if (before.is_array() && after.is_array()) {
        const auto key = array_key(before, after);
        if (!key.empty()) return build_encoded_collection_delta(before, after, key);
    }
    return {.patch = {{"set", after}}, .removed_bytes = before.dump().size()};
}

template<class Owner> auto build_owner_delta(const Owner& before, const Owner& after) -> value_delta_t {
    auto result = build_object_delta(encode_native_fields(before), encode_native_fields(after));
    visit_native_collections(before, [&](std::string_view key, auto member, bool optional) {
        const auto& previous = before.*member;
        const auto& next = after.*member;
        auto change = build_collection_delta(previous, next);
        if (change.patch.empty()) return;
        if (optional && next.empty()) {
            result.patch["erase"].push_back(key);
            result.removed_bytes += json(key).dump().size() + 3;
        } else if (optional && previous.empty()) {
            json values = json::array();
            for (const auto& value : next) values.push_back(encode_native_value(value));
            result.patch["fields"][key] = {{"set", std::move(values)}};
        } else result.patch["fields"][key] = std::move(change.patch);
        result.removed_bytes += change.removed_bytes;
    });
    return result;
}
auto build_value_delta(const chart_document_t& before, const chart_document_t& after) -> value_delta_t {
    return build_owner_delta(before, after);
}
auto build_value_delta(const measure_chunk_t& before, const measure_chunk_t& after) -> value_delta_t {
    if (before == after) return {};
    return build_owner_delta(before, after);
}

auto build_value_delta(const bms_program_node_t& before, const bms_program_node_t& after) -> value_delta_t {
    if (before == after) return {};
    const auto* previous = std::get_if<bms_chart_content_t>(&before.value);
    const auto* next = std::get_if<bms_chart_content_t>(&after.value);
    if (!previous || !next) return build_dom_delta(encode_native_value(before), encode_native_value(after));
    auto result = build_object_delta(encode_native_fields(before), encode_native_fields(after));
    auto items = build_collection_delta(previous->items, next->items);
    if (!items.patch.empty()) {
        auto* field = &result.patch;
        for (const auto key : native_bms_content_fields) field = &(*field)["fields"][key];
        *field = std::move(items.patch);
        result.removed_bytes += items.removed_bytes;
    }
    return result;
}
auto build_catalog_dependencies(const bms_program_t& program) -> std::vector<std::pair<bool, std::uint64_t>> {
    std::vector<std::pair<bool, std::uint64_t>> result;
    std::set<std::pair<bool, std::uint64_t>> seen;
    const auto include = [&](bool is_asset, std::uint64_t id) {
        if (id && seen.emplace(is_asset, id).second) result.emplace_back(is_asset, id);
    };
    for (const auto& node : program.nodes()) {
        const auto* chart = std::get_if<bms_chart_content_t>(&node.value);
        if (!chart) continue;
        for (const auto& item : chart->items) {
            if (const auto* declaration = std::get_if<bms_resource_declaration_t>(&item.value))
                include(false, declaration->resource.value);
            const auto* native = std::get_if<bms_native_content_t>(&item.value);
            if (!native) continue;
            if (const auto resource = event_resource(native->payload())) include(false, resource->value);
            if (const auto* channel = std::get_if<sound_channel_t>(&native->payload()))
                include(true, channel->source_clip.source.value);
        }
    }
    return result;
}
auto has_same_catalog_inputs(const bms_prepared_program_t& before, const bms_prepared_program_t& after) -> bool {
    return before.resources == after.resources && before.audio_assets == after.audio_assets &&
        before.visual_assets == after.visual_assets && before.sound_layer_defaults == after.sound_layer_defaults &&
        before.settings.overrides == after.settings.overrides &&
        build_catalog_dependencies(before.program) == build_catalog_dependencies(after.program);
}
auto build_scoped_owner_delta(const bms_program_document_t& before_owner, const song_document_t& before,
    const bms_program_document_t& after_owner, const song_document_t& after) -> value_delta_t {
    // Equal catalog inputs have equal canonical pools even when the immutable
    // owner's local cache is stale. Omit those equal fields without copying the graph.
    const bool same_catalog = before.resources == after.resources && before.audio_assets == after.audio_assets &&
        before.visual_assets == after.visual_assets &&
        has_same_catalog_inputs(before_owner.prepared(), after_owner.prepared());
    auto result = same_catalog ? build_object_delta(encode_native_fields(before_owner), encode_native_fields(after_owner))
        : build_object_delta(encode_native_program_fields(before_owner, before), encode_native_program_fields(after_owner, after));
    auto nodes = build_collection_delta(before_owner.prepared().program.nodes(), after_owner.prepared().program.nodes());
    if (!nodes.patch.empty()) result.patch["fields"]["nodes"] = std::move(nodes.patch);
    result.removed_bytes += nodes.removed_bytes;
    return result;
}

auto build_programs(const song_document_t& song) -> std::map<std::uint64_t, const bms_program_document_t*> {
    std::map<std::uint64_t, const bms_program_document_t*> result;
    for (const auto& owner : song.prepared_bms_programs) {
        if (!owner || !owner->difficulty() || !result.emplace(owner->difficulty().value, owner.get()).second)
            throw std::invalid_argument("Ambiguous scoped BMS owner.");
    }
    return result;
}
auto build_program_delta(const song_document_t& before, const song_document_t& after) -> value_delta_t {
    const auto previous = build_programs(before), next = build_programs(after);
    const bool catalog_changed = before.resources != after.resources || before.audio_assets != after.audio_assets ||
        before.visual_assets != after.visual_assets;
    std::vector<std::uint64_t> old_order, new_order;
    collection_delta_t result{"difficulty"};
    for (const auto& owner : before.prepared_bms_programs) old_order.push_back(owner->difficulty().value);
    for (const auto& owner : after.prepared_bms_programs) {
        const auto id = owner->difficulty().value;
        new_order.push_back(id);
        if (!previous.contains(id)) result.insert(id, encode_native_program(*owner, after));
        else if (previous.at(id) != owner.get() || catalog_changed)
            result.update(id, build_scoped_owner_delta(*previous.at(id), before, *owner, after));
    }
    for (const auto id : old_order)
        if (!next.contains(id)) result.remove(id, encode_native_program(*previous.at(id), before));
    return result.finish(old_order, new_order);
}

// Only codec output enters the differ. The reader accepts the same native JSON
// values, validates patch structure, then lets the full native reader validate the graph.

auto entry_identity(const json& entry, std::string_view key) -> std::uint64_t {
    return identity(collection_identity(entry, key));
}
template<class Record> auto entry_identity(const Record& entry, std::string_view key) -> std::uint64_t {
    if (key != "id") throw std::invalid_argument("Unknown delta collection key.");
    return entry.id.value;
}
template<class Entry> auto decode_entry(const json& value) -> Entry {
    if constexpr (std::same_as<Entry, json>) return value;
    else return decode_native_value<Entry>(value);
}

// Applies each delta completely or not at all. Collection positions are cached by path, not
// address, because array edits can move elements; a replacement forgets those below it.
class native_patch_t {
  public:
    native_patch_t(native_tree_t& tree, native_project_limits_t limits)
        : tree_(tree), limits_(limits), size_(tree.measure(tree.root)) {}
    void apply(const json& change) {
        const auto old_size = size_;
        const auto project = document_number(tree_.root.at("document").at("id"));
        try {
            if (!change.empty()) patch(tree_.root.at("document"), change, "/document");
            if (document_number(tree_.root.at("document").at("id")) != project)
                throw std::invalid_argument("Delta changed project identity.");
            (void)document_number(tree_.root.at("document").at("revision"));
        } catch (...) {
            for (auto step = undo_.rbegin(); step != undo_.rend(); ++step) (*step)();
            undo_.clear();
            indices_.clear();
            has_new_json_ = false;
            size_ = old_size;
            throw;
        }
        undo_.clear();
        // Keep inserted charts and measures as records too, so a long journal stays within the
        // JSON budget that its final state fits.
        if (std::exchange(has_new_json_, false)) size_.retained_nodes -= tree_.adopt_arrays();
    }

  private:
    using positions_t = std::unordered_map<std::uint64_t, std::size_t>;
    native_tree_t& tree_;
    native_project_limits_t limits_;
    native_tree_size_t size_;
    std::vector<std::function<void()>> undo_;
    std::unordered_map<std::string, positions_t> indices_;
    bool has_new_json_{};

    static auto child_path(const std::string& path, const std::string& key) -> std::string {
        return (json::json_pointer{path} / key).to_string();
    }
    void invalidate(const std::string& path) {
        std::erase_if(indices_, [&](const auto& entry) {
            return entry.first == path || entry.first.starts_with(path + "/");
        });
    }
    void resize(native_tree_size_t before, native_tree_size_t after) {
        size_.bytes += after.bytes - before.bytes;
        size_.json_nodes += after.json_nodes - before.json_nodes;
        size_.retained_nodes += after.retained_nodes - before.retained_nodes;
        if (size_.bytes > limits_.maximum_source_bytes || size_.json_nodes > limits_.maximum_json_nodes ||
            size_.retained_nodes > native_project_limits_t::maximum_materialized_json_nodes)
            throw std::length_error("Reconstructed native tree exceeds its codec budget.");
    }
    void check_depth(const json& value, const std::string& path) const {
        const auto depth = static_cast<std::size_t>(std::ranges::count(path, '/'));
        if (depth + native_extent_t::from(value).levels > limits_.maximum_nesting_depth)
            throw std::length_error("Native tree nesting budget exceeded.");
    }
    void replace(json& value, json next, const std::string& path) {
        check_depth(next, path);
        resize(tree_.measure(value), tree_.measure(next));
        undo_.push_back([this, path, previous = std::move(value)] { tree_.root[json::json_pointer{path}] = previous; });
        value = std::move(next);
        has_new_json_ |= value.is_structured();
        invalidate(path);
    }
    void insert(json& value, const std::string& key, const json& next, const std::string& path) {
        check_depth(next, path);
        auto size = tree_.measure(next);
        size.bytes += json(key).dump().size() + 1 + (value.empty() ? 0 : 1);
        resize({}, size);
        undo_.push_back([this, path] {
            const json::json_pointer pointer{path};
            tree_.root.at(pointer.parent_pointer()).erase(pointer.back());
        });
        value[key] = next;
        has_new_json_ |= next.is_structured();
    }
    void erase(json& value, const std::string& key, const std::string& path) {
        if (!value.contains(key)) throw std::invalid_argument("Missing removed delta field.");
        auto size = tree_.measure(value.at(key));
        size.bytes += json(key).dump().size() + 1 + (value.size() > 1 ? 1 : 0);
        resize(size, {});
        const auto child = child_path(path, key);
        undo_.push_back([this, child, previous = std::move(value.at(key))] { tree_.root[json::json_pointer{child}] = previous; });
        value.erase(key);
        invalidate(child);
    }
    void patch_object(json& value, const json& change, const std::string& path) {
        if (!value.is_object() || change.size() > 2 || (!change.contains("fields") && !change.contains("erase")))
            throw std::invalid_argument("Invalid delta object patch.");
        for (const auto& [key, ignored] : change.items()) {
            (void)ignored;
            if (key != "fields" && key != "erase") throw std::invalid_argument("Unknown delta object operation.");
        }
        if (change.contains("erase")) {
            if (!change.at("erase").is_array()) throw std::invalid_argument("Invalid delta field removals.");
            for (const auto& key : change.at("erase")) erase(value, key.get<std::string>(), path);
        }
        if (change.contains("fields")) patch_fields(value, change.at("fields"), path);
    }
    void patch_fields(json& value, const json& fields, const std::string& path) {
        if (!fields.is_object()) throw std::invalid_argument("Invalid delta fields.");
        for (const auto& [key, change] : fields.items()) {
            const auto child = child_path(path, key);
            if (value.contains(key)) {
                patch(value.at(key), change, child);
                continue;
            }
            if (!change.is_object() || change.size() != 1 || !change.contains("set"))
                throw std::invalid_argument("Missing updated delta field.");
            insert(value, key, change.at("set"), child);
        }
    }

    // Collections are arrays of JSON or of records. Entries of either kind change the same way.
    template<class Entry>
    auto index(const std::vector<Entry>& entries, const std::string& path, std::string_view key) -> const positions_t& {
        const auto found = indices_.find(path);
        if (found != indices_.end()) return found->second;
        positions_t positions;
        for (std::size_t i = 0; i < entries.size(); ++i)
            if (!positions.emplace(entry_identity(entries[i], key), i).second)
                throw std::invalid_argument("Duplicate delta collection identity.");
        return indices_.emplace(path, std::move(positions)).first->second;
    }
    void patch_entry(std::vector<json>& entries, std::size_t position, const json& change, const std::string& path) {
        patch(entries[position], change, child_path(path, std::to_string(position)));
    }
    template<class Record>
    void patch_entry(std::vector<Record>& entries, std::size_t position, const json& change, const std::string& path) {
        // Patch what the saved text parses to. Encoding a record gives some numbers another JSON type.
        std::string text;
        const auto before = append_record(text, entries[position]);
        native_tree_t saved{.root = {{"document", json::parse(text)}}};
        native_patch_t(saved, limits_).patch(saved.root["document"], change, "/document");
        auto next = decode_native_value<Record>(saved.root["document"]);
        const auto array = array_index(path);
        text.clear();
        resize_array(array, before, append_record(text, next));
        undo_.push_back([this, array, position, previous = std::move(entries[position])] {
            std::get<std::vector<Record>>(tree_.arrays[array].records)[position] = previous;
        });
        entries[position] = std::move(next);
    }
    template<class Entry>
    auto patch_updates(std::vector<Entry>& entries, const json& updates, std::string_view key, const std::string& path)
        -> std::set<std::uint64_t> {
        std::set<std::uint64_t> seen;
        // A nested replacement may invalidate cached descendant indices. Copy the
        // small set of touched positions before mutating the tree/cache.
        std::vector<std::pair<std::size_t, const json*>> touched;
        const auto& positions = index(entries, path + "/" + std::string{key}, key);
        for (const auto& entry : updates) {
            const auto id = identity(entry.at("id"));
            if (entry.size() != 2 || !seen.insert(id).second || !positions.contains(id))
                throw std::invalid_argument("Invalid updated delta identity.");
            touched.emplace_back(positions.at(id), &entry);
        }
        for (const auto& [position, entry] : touched) {
            patch_entry(entries, position, entry->at("patch"), path);
            if (entry_identity(entries[position], key) != identity(entry->at("id")))
                throw std::invalid_argument("Delta changed collection identity.");
        }
        return seen;
    }
    // Inserts, removes and reorders entries. The updates have already been made, to `touched`.
    template<class Entry>
    static auto rearrange(const std::vector<Entry>& entries, const json& change, std::string_view key,
        std::set<std::uint64_t> touched) -> std::vector<Entry> {
        std::unordered_map<std::uint64_t, const Entry*> known;
        std::vector<std::uint64_t> order;
        for (const auto& entry : entries) {
            order.push_back(entry_identity(entry, key));
            known.emplace(order.back(), &entry);
        }
        const auto touch = [&](const json& id) {
            if (!touched.insert(identity(id)).second) throw std::invalid_argument("Repeated delta operation identity.");
            return identity(id);
        };
        for (const auto& id : change.value("remove", json::array()))
            if (!known.erase(touch(id))) throw std::invalid_argument("Missing removed delta identity.");
        std::vector<Entry> inserted;
        const auto upserts = change.value("upsert", json::array());
        inserted.reserve(upserts.size());
        for (const auto& entry : upserts) {
            const auto id = touch(entry.at("id"));
            inserted.push_back(decode_entry<Entry>(entry.at("value")));
            if (entry.size() != 2 || entry_identity(inserted.back(), key) != id || !known.emplace(id, &inserted.back()).second)
                throw std::invalid_argument("Invalid delta insertion.");
        }
        if (change.contains("order")) {
            order.clear();
            for (const auto& id : change.at("order")) order.push_back(identity(id));
        }
        std::vector<Entry> result;
        result.reserve(order.size());
        // Taking each entry once also rejects an order that repeats or invents one.
        for (const auto id : order) {
            const auto found = known.extract(id);
            if (found.empty()) throw std::invalid_argument("Invalid delta collection order.");
            result.push_back(*found.mapped());
        }
        if (!known.empty()) throw std::invalid_argument("Incomplete delta collection order.");
        return result;
    }
    static void check_collection_patch(const json& change) {
        if (std::ranges::find(collection_keys, change.at("key").get<std::string>()) == collection_keys.end())
            throw std::invalid_argument("Unknown delta collection key.");
        for (const auto& [operation, value] : change.items()) {
            if (operation == "key") continue;
            if (operation != "upsert" && operation != "update" && operation != "remove" && operation != "order")
                throw std::invalid_argument("Unknown delta collection operation.");
            if (!value.is_array()) throw std::invalid_argument("Invalid delta collection operations.");
        }
    }
    // Returns the new contents when entries were inserted, removed or reordered.
    template<class Entry>
    auto patch_collection(std::vector<Entry>& entries, const json& change, const std::string& path)
        -> std::optional<std::vector<Entry>> {
        check_collection_patch(change);
        const auto key = change.at("key").get<std::string>();
        const bool has_updates = change.contains("update");
        auto touched = has_updates ? patch_updates(entries, change.at("update"), key, path) : std::set<std::uint64_t>{};
        if (change.size() == (has_updates ? 2U : 1U)) return {};
        return rearrange(entries, change, key, std::move(touched));
    }

    auto array_index(const std::string& path) const -> std::size_t {
        return tree_.root.at(json::json_pointer{path}).get_binary().subtype();
    }
    template<class Record> static auto append_record(std::string& text, const Record& record) -> native_tree_size_t {
        const auto start = text.size();
        const auto extent = append_native_record(text, record);
        return {.bytes = text.size() - start, .json_nodes = extent.json_nodes};
    }
    void resize_array(std::size_t index, native_tree_size_t before, native_tree_size_t after) {
        resize(before, after);
        auto& array = tree_.arrays[index];
        undo_.push_back([this, index, bytes = array.bytes, extent = array.extent] {
            tree_.arrays[index].bytes = bytes;
            tree_.arrays[index].extent = extent;
        });
        array.bytes += after.bytes - before.bytes;
        array.extent.json_nodes += after.json_nodes - before.json_nodes;
    }
    template<class Record> void replace_records(std::size_t index, std::vector<Record> next, const std::string& path) {
        native_tree_size_t size{.bytes = 2 + (next.empty() ? 0 : next.size() - 1), .json_nodes = 1};
        std::string text;
        for (const auto& record : next) {
            text.clear();
            const auto more = append_record(text, record);
            size.bytes += more.bytes;
            size.json_nodes += more.json_nodes;
        }
        const auto& array = tree_.arrays[index];
        resize_array(index, {.bytes = array.bytes, .json_nodes = array.extent.json_nodes}, size);
        undo_.push_back([this, index, previous = std::move(std::get<std::vector<Record>>(tree_.arrays[index].records))] {
            tree_.arrays[index].records = previous;
        });
        tree_.arrays[index].records = std::move(next);
        invalidate(path);
    }
    void patch(json& value, const json& change, const std::string& path) {
        if (!change.is_object() || change.empty()) throw std::invalid_argument("Invalid delta patch.");
        if (change.contains("set")) {
            if (change.size() != 1) throw std::invalid_argument("Invalid delta replacement.");
            replace(value, change.at("set"), path);
        } else if (!change.contains("key")) patch_object(value, change, path);
        else if (auto* array = tree_.find(value)) {
            const auto index = value.get_binary().subtype();
            std::visit([&](auto& records) {
                if (auto next = patch_collection(records, change, path)) replace_records(index, std::move(*next), path);
            }, array->records);
        } else {
            if (!value.is_array()) throw std::invalid_argument("Delta collection must be an array.");
            auto& entries = value.get_ref<json::array_t&>();
            if (auto next = patch_collection(entries, change, path)) replace(value, std::move(*next), path);
        }
    }
};

auto parse_delta_json(std::string_view bytes, native_project_limits_t limits) -> json {
    if (bytes.size() > limits.maximum_source_bytes) throw std::length_error("Delta exceeds its byte budget.");
    limits.maximum_json_nodes = std::min(limits.maximum_json_nodes, native_project_limits_t::maximum_materialized_json_nodes);
    const auto extent = native_extent_t::from(bytes, limits);
    if (!extent && extent.error().code == failure_code_t::capacity_exceeded)
        throw std::length_error("Delta exceeds its structural budget.");
    if (!extent) throw std::invalid_argument(extent.error().message);
    auto result = json::parse(bytes);
    // The tree keeps one value for a repeated key, so it then holds fewer than the text does.
    if (native_extent_t::from(result).json_nodes != extent->json_nodes) throw std::invalid_argument("Duplicate delta key.");
    return result;
}
} // namespace

auto native_project_delta_t::from(const song_document_t& before, const song_document_t& after)
    -> result_t<native_project_delta_t, error_t<failure_code_t>> {
    try {
        if (before.schema_version != current_document_schema_version || after.schema_version != current_document_schema_version || before.id != after.id)
            throw std::invalid_argument("Delta requires one current-schema project.");
        const auto legacy = [](const chart_document_t& chart) { return chart.source_family == format_family_t::bms; };
        if (std::ranges::any_of(before.charts, legacy) || std::ranges::any_of(after.charts, legacy))
            throw std::invalid_argument("Legacy BMS ownership requires a seed.");
        // No whole-document validation here (owner, 2026-10-27): it dominated the
        // append cost. Seeds validate on write and replay validates its final state.
        auto change = build_owner_delta(before, after);
        auto programs = build_program_delta(before, after);
        if (!programs.patch.empty()) {
            if (after.prepared_bms_programs.empty()) change.patch["erase"].push_back("prepared_bms_programs");
            else if (before.prepared_bms_programs.empty()) {
                json owners = json::array();
                for (const auto& owner : after.prepared_bms_programs) owners.push_back(encode_native_program(*owner, after));
                change.patch["fields"]["prepared_bms_programs"] = {{"set", std::move(owners)}};
            } else change.patch["fields"]["prepared_bms_programs"] = std::move(programs.patch);
            change.removed_bytes += programs.removed_bytes + 32;
        }
        native_project_delta_t result;
        result.is_empty_ = change.patch.empty();
        result.bytes_ = json{{"schema_version", current_document_schema_version}, {"document", std::move(change.patch)}}.dump();
        (void)parse_delta_json(result.bytes_, {});
        result.removed_bytes_ = change.removed_bytes;
        return result;
    } catch (const std::exception& exception) {
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_data, exception.what()});
    }
}
auto native_project_delta_t::parse(std::string_view bytes, native_project_limits_t limits)
    -> result_t<native_project_delta_t, error_t<failure_code_t>> {
    try {
        const auto root = parse_delta_json(bytes, limits);
        if (!root.is_object() || root.size() != 2 || !root.at("schema_version").is_number_unsigned() ||
            root.at("schema_version") != current_document_schema_version || !root.at("document").is_object())
            throw std::invalid_argument("Unsupported native delta envelope.");
        native_project_delta_t result;
        result.bytes_ = bytes;
        result.is_empty_ = root.at("document").empty();
        return result;
    } catch (const std::length_error& exception) {
        return std::unexpected(error_t<failure_code_t>{failure_code_t::capacity_exceeded, exception.what()});
    } catch (const std::exception& exception) {
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_data, exception.what()});
    }
}
auto native_project_delta_t::apply_on(const song_document_t& document, native_project_limits_t limits) const -> native_project_parse_outcome_t {
    const auto failure = [](std::string message) -> native_project_parse_outcome_t {
        return {.diagnostics = {{diagnostic_severity_t::error, native_project_diagnostic_code_t::malformed_json, std::move(message), "$"}}};
    };
    const auto seed = write_native_project(document, limits);
    if (!seed.value) return {.diagnostics = seed.diagnostics};
    auto replay = native_project_replay_t::from(*seed.value, limits);
    if (!replay) return failure(replay.error().message);
    if (const auto applied = replay->apply(*this); !applied) return failure(applied.error().message);
    return std::move(*replay).finish();
}
struct native_project_replay_t::storage_t {
    native_tree_t tree;
    native_project_limits_t limits;
    native_patch_t patch;
    storage_t(native_tree_t value, native_project_limits_t budgets)
        : tree(std::move(value)), limits(budgets), patch(tree, limits) {}
};
native_project_replay_t::native_project_replay_t(std::unique_ptr<storage_t> storage) : storage_(std::move(storage)) {}
native_project_replay_t::native_project_replay_t(native_project_replay_t&&) noexcept = default;
auto native_project_replay_t::operator=(native_project_replay_t&&) noexcept -> native_project_replay_t& = default;
native_project_replay_t::~native_project_replay_t() = default;
auto native_project_replay_t::from(std::string_view seed, native_project_limits_t limits)
    -> result_t<native_project_replay_t, error_t<failure_code_t>> {
    try {
        auto tree = native_tree_t::from(seed, limits);
        if (tree && !tree->has_schema(current_document_schema_version)) tree = native_tree_t::from_json_only(seed, limits);
        if (!tree) return std::unexpected(tree.error());
        const auto& root = tree->root;
        if (!root.is_object() || root.size() != 3 || !root.at("document").is_object())
            throw std::invalid_argument("Invalid native seed envelope.");
        for (const auto* number : {"id", "revision", "schema_version"}) (void)document_number(root.at("document").at(number));
        return native_project_replay_t{std::make_unique<storage_t>(std::move(*tree), limits)};
    } catch (const std::exception& exception) {
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_data, exception.what()});
    }
}
auto native_project_replay_t::apply(const native_project_delta_t& delta) -> result_t<void, error_t<failure_code_t>> {
    try {
        if (!can_apply_delta())
            throw std::invalid_argument("Delta requires a current-schema seed.");
        const auto change = parse_delta_json(delta.bytes(), storage_->limits);
        storage_->patch.apply(change.at("document"));
        return {};
    } catch (const std::length_error& exception) {
        return std::unexpected(error_t<failure_code_t>{failure_code_t::capacity_exceeded, exception.what()});
    } catch (const std::exception& exception) {
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_data, exception.what()});
    }
}
auto native_project_replay_t::finish() const& -> native_project_parse_outcome_t {
    return decode_native_tree(storage_->tree, storage_->limits);
}
auto native_project_replay_t::finish() && -> native_project_parse_outcome_t {
    return decode_native_tree(std::move(storage_->tree), storage_->limits);
}
auto native_project_replay_t::can_apply_delta() const -> bool {
    return storage_->tree.has_schema(current_document_schema_version);
}
auto native_project_replay_t::project() const -> song_id_t {
    return song_id_t{document_number(storage_->tree.root.at("document").at("id"))};
}
auto native_project_replay_t::revision() const -> std::uint64_t {
    return document_number(storage_->tree.root.at("document").at("revision"));
}

auto native_project_delta_t::minimum_result_bytes(std::size_t base_bytes) const -> std::size_t {
    return base_bytes > removed_bytes_ ? base_bytes - removed_bytes_ : 0;
}
} // namespace wormedit
