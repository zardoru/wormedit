#include "native_record_text.h"

#include "native_record_fields.h"
#include <wormedit/formats/native_project.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <type_traits>
#include <utility>

namespace wormedit::native_project_internal {
namespace {
using json = nlohmann::json;

// Characters a JSON string holds as themselves without a UTF-8 check.
auto is_plain(char character) -> bool {
    const auto byte = static_cast<unsigned char>(character);
    return byte >= 0x20 && byte < 0x80 && byte != '"' && byte != '\\';
}

class record_writer_t {
  public:
    explicit record_writer_t(std::string& output) : output_(output) {}

    // Appends what was written and returns the JSON it amounts to.
    auto finish() -> native_extent_t {
        flush();
        return extent_;
    }

    void write(bool value) { literal(value ? "true" : "false"); }
    template<std::integral Value> void write(Value value) {
        ++extent_.json_nodes;
        std::array<char, std::numeric_limits<Value>::digits10 + 3> text;
        const auto end = std::to_chars(text.data(), text.data() + text.size(), value).ptr;
        put({text.data(), end});
    }
    template<class Value> requires std::is_enum_v<Value> void write(Value value) { write(std::to_underlying(value)); }
    template<class Tag> void write(stable_id_t<Tag> value) { write(value.value); }
    void write(const std::string& value) {
        ++extent_.json_nodes;
        if (!std::ranges::all_of(value, is_plain)) return put(json(value).dump());
        put('"');
        put(value);
        put('"');
    }
    void write(const shared_text_t& value) { write(value.read()); }
    template<class Value> void write(const std::optional<Value>& value) { write_optional(value); }
    template<class Value> void write(const shared_optional_t<Value>& value) { write_optional(value); }
    template<class Value> void write(const std::vector<Value>& values) {
        open('[');
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (i) put(',');
            write(values[i]);
        }
        close(']');
    }
    template<native_record Value> void write(const Value& value) {
        open('{');
        bool is_first = true;
        visit_native_fields(value, [&](const auto& key, const auto& member, bool is_optional) {
            if (is_optional && is_empty_field(member)) return;
            if (!std::exchange(is_first, false)) put(',');
            put_key(key);
            write(member);
        });
        close('}');
    }
    void write(const bms_content_value_t& value) {
        std::visit([&](const auto& data) {
            using data_t = std::remove_cvref_t<decltype(data)>;
            if constexpr (native_record<data_t>) {
                open('{');
                put_key("data");
                write(data);
                put(',');
                put_key("type");
                literal("\"");
                put(bms_codec_tag_t<data_t>::name);
                put('"');
                close('}');
            } else write(encode_native_value(value));
        }, value);
    }

  private:
    template<class Optional> void write_optional(const Optional& value) {
        if (value) write(*value);
        else literal("null");
    }
    // The kinds of BMS content a chart holds few of.
    void write(const json& value) {
        const auto extent = native_extent_t::from(value);
        extent_.json_nodes += extent.json_nodes;
        extent_.levels = std::max(extent_.levels, level_ + extent.levels);
        put(value.dump());
    }
    void open(char bracket) {
        ++extent_.json_nodes;
        extent_.levels = std::max(extent_.levels, ++level_);
        put(bracket);
    }
    void close(char bracket) {
        --level_;
        put(bracket);
    }
    void literal(std::string_view text) {
        ++extent_.json_nodes;
        put(text);
    }
    // A record is a few dozen short pieces. Fixed-size copies into a small buffer avoid checking
    // and growing the project string for each one.
    template<std::size_t Size> void put_key(const char (&key)[Size]) {
        // quote + key + quote + colon
        static_assert(Size + 2 <= buffer_bytes);
        if (Size + 2 > pending_.size() - pending_bytes_) flush();
        auto* next = pending_.data() + pending_bytes_;
        next[0] = '"';
        std::memcpy(next + 1, key, Size - 1);
        next[Size] = '"';
        next[Size + 1] = ':';
        pending_bytes_ += Size + 2;
    }
    void put(char character) {
        if (pending_bytes_ == pending_.size()) flush();
        pending_[pending_bytes_++] = character;
    }
    void put(std::string_view text) {
        if (text.size() > pending_.size() - pending_bytes_) flush();
        if (text.size() > pending_.size()) {
            output_ += text;
            return;
        }
        std::memcpy(pending_.data() + pending_bytes_, text.data(), text.size());
        pending_bytes_ += text.size();
    }
    void flush() { output_.append(pending_.data(), std::exchange(pending_bytes_, 0)); }

    std::string& output_;
    static constexpr std::size_t buffer_bytes = 512;
    std::array<char, buffer_bytes> pending_;
    std::size_t pending_bytes_{};
    std::size_t level_{};
    native_extent_t extent_;
};

// Every read returns false at the first byte the writer would not have produced there.
class record_reader_t {
  public:
    record_reader_t(std::string_view text, native_node_budget_t& budget)
        : next_(text.data()), end_(text.data() + text.size()), budget_(budget) {}
    auto extent() const -> native_extent_t { return extent_; }
    auto position() const -> const char* { return next_; }

    // Keeps the budget for what was read, or returns all of it when the text did not match.
    auto finish(bool matches) -> bool {
        matches = matches && hold(extent_.json_nodes);
        budget_.give_back(taken_ - (matches ? extent_.json_nodes : 0));
        return matches;
    }

    auto take(char expected) -> bool {
        if (next_ == end_ || *next_ != expected) return false;
        ++next_;
        return true;
    }

    auto read(bool& value) -> bool {
        ++extent_.json_nodes;
        value = take_text("true");
        return value || take_text("false");
    }
    template<std::integral Value> auto read(Value& value) -> bool {
        ++extent_.json_nodes;
        // No number in these records is negative, and JSON forbids a leading zero.
        if (next_ == end_ || *next_ == '-') return false;
        const auto parsed = std::from_chars(next_, end_, value);
        if (parsed.ec != std::errc{} || (*next_ == '0' && parsed.ptr != next_ + 1)) return false;
        next_ = parsed.ptr;
        return true;
    }
    template<class Value> requires std::is_enum_v<Value> auto read(Value& value) -> bool {
        std::underlying_type_t<Value> number{};
        if (!read(number)) return false;
        value = static_cast<Value>(number);
        return true;
    }
    template<class Tag> auto read(stable_id_t<Tag>& value) -> bool { return read(value.value); }
    auto read(std::string& value) -> bool {
        const auto* start = next_;
        if (const auto text = take_plain_string()) {
            value = *text;
            return true;
        }
        return read_escaped(start, value);
    }
    template<class Value> auto read(std::optional<Value>& value) -> bool {
        if (!take_text("null")) return read(value.emplace());
        ++extent_.json_nodes;
        return true;
    }
    auto read(shared_text_t& value) -> bool {
        const auto* start = next_;
        if (const auto text = take_plain_string()) {
            value = *text;
            return true;
        }
        std::string text;
        if (!read_escaped(start, text)) return false;
        value = text;
        return true;
    }
    template<class Value> auto read(shared_optional_t<Value>& value) -> bool {
        std::optional<Value> read_value;
        if (!read(read_value)) return false;
        value = read_value;
        return true;
    }
    template<class Value> auto read(std::vector<Value>& values) -> bool {
        if (!open('[')) return false;
        if (close(']')) return true;
        do {
            if (!hold(extent_.json_nodes + 1)) return false;
            if (!read(values.emplace_back())) return false;
        } while (take(','));
        return close(']');
    }
    template<native_record Value> auto read(Value& value) -> bool {
        if (!open('{')) return false;
        bool is_first = true;
        bool matches = true;
        visit_native_fields(value, [&](const auto& key, auto& member, bool is_optional) {
            if (!matches) return;
            if (!take_key(is_first, key)) {
                matches = is_optional;
                return;
            }
            is_first = false;
            // An empty optional field is left out, so finding one is another spelling.
            matches = read(member) && !(is_optional && is_empty_field(member));
        });
        return matches && close('}');
    }
    auto read(bms_content_value_t& value) -> bool {
        return read_any_of<bms_note_content_t, bms_hold_endpoint_t, bms_bgm_content_t>(value) || read_json(value);
    }

  private:
    // The type follows the data in saved text, so try each kind in turn.
    template<class... Data> auto read_any_of(bms_content_value_t& value) -> bool {
        const auto read_one = [&]<class One>(std::type_identity<One>) {
            const auto before = std::tuple(next_, level_, extent_);
            if (open('{') && take_key(true, "data") && read(value.emplace<One>()) && take_key(false, "type") &&
                take_text("\"") && take_text(bms_codec_tag_t<One>::name) && take_text("\"") && close('}')) {
                ++extent_.json_nodes;
                return true;
            }
            std::tie(next_, level_, extent_) = before;
            return false;
        };
        return (read_one(std::type_identity<Data>{}) || ...);
    }
    // The kinds of BMS content a chart holds few of. The library decides whether they are valid.
    auto read_json(bms_content_value_t& value) -> bool {
        const auto text = take_value();
        const auto extent = native_extent_t::from(
            text, {.maximum_json_nodes = native_project_limits_t::maximum_materialized_json_nodes});
        if (!extent || !hold(extent_.json_nodes + extent->json_nodes)) return false;
        extent_.json_nodes += extent->json_nodes;
        extent_.levels = std::max(extent_.levels, level_ + extent->levels);
        try {
            value = decode_native_value<bms_content_value_t>(json::parse(text));
            return true;
        } catch (const json::exception&) {
            return false;
        } catch (const std::logic_error&) {
            return false;
        }
    }
    // Text through the bracket that closes the object here. Empty when none does.
    auto take_value() -> std::string_view {
        const auto* start = next_;
        std::size_t open_brackets{};
        for (; next_ != end_; ++next_) {
            if (*next_ == '"') {
                skip_string();
                if (next_ == end_) return {};
            } else if (*next_ == '{' || *next_ == '[') ++open_brackets;
            else if ((*next_ == '}' || *next_ == ']') && --open_brackets == 0) return {start, ++next_};
            if (open_brackets == 0) return {};
        }
        return {};
    }
    // Leaves next_ on the closing quote, or at the end when there is none.
    void skip_string() {
        ++next_;
        while (next_ != end_ && *next_ != '"') next_ += *next_ == '\\' && end_ - next_ > 1 ? 2 : 1;
    }
    // Takes from the shared budget in large steps, so concurrent readers rarely meet there.
    auto hold(std::size_t json_nodes) -> bool {
        constexpr std::size_t step = 64 * 1024;
        while (taken_ < json_nodes) {
            const auto more = budget_.take(step);
            if (!more) return false;
            taken_ += more;
        }
        return true;
    }
    auto open(char bracket) -> bool {
        ++extent_.json_nodes;
        extent_.levels = std::max(extent_.levels, ++level_);
        return take(bracket);
    }
    auto close(char bracket) -> bool {
        if (!take(bracket)) return false;
        --level_;
        return true;
    }
    auto take_text(std::string_view expected) -> bool {
        if (static_cast<std::size_t>(end_ - next_) < expected.size() ||
            std::memcmp(next_, expected.data(), expected.size()) != 0) return false;
        next_ += expected.size();
        return true;
    }
    template<std::size_t Size> auto take_key(bool is_first, const char (&key)[Size]) -> bool {
        // quote + key + quote + colon, after a comma unless it is the first
        const auto* start = next_ + (is_first ? 0 : 1);
        if (static_cast<std::size_t>(end_ - next_) < Size + 3 || (!is_first && *next_ != ',') || start[0] != '"' ||
            std::memcmp(start + 1, key, Size - 1) != 0 || start[Size] != '"' || start[Size + 1] != ':')
            return false;
        next_ = start + Size + 2;
        return true;
    }
    // Empty when the next value is not a string, or needs decoding.
    auto take_plain_string() -> std::optional<std::string_view> {
        ++extent_.json_nodes;
        const auto* start = next_;
        if (!take('"')) return std::nullopt;
        next_ = std::find_if_not(next_, end_, is_plain);
        if (!take('"')) return std::nullopt;
        return std::string_view{start + 1, next_ - 1};
    }
    // Escapes and other languages are rare enough here to use the JSON library.
    auto read_escaped(const char* start, std::string& value) -> bool {
        next_ = start;
        if (next_ == end_ || *next_ != '"') return false;
        skip_string();
        if (!take('"')) return false;
        const auto text = json::parse(start, next_, nullptr, false);
        if (!text.is_string()) return false;
        value = text.get_ref<const std::string&>();
        return true;
    }

    const char* next_;
    const char* end_;
    std::size_t level_{};
    native_extent_t extent_;
    native_node_budget_t& budget_;
    std::size_t taken_{};
};
} // namespace

template<class Record> auto append_native_record(std::string& output, const Record& record) -> native_extent_t {
    record_writer_t writer(output);
    writer.write(record);
    return writer.finish();
}
template auto append_native_record(std::string&, const note_t&) -> native_extent_t;
template auto append_native_record(std::string&, const bgm_event_t&) -> native_extent_t;
template auto append_native_record(std::string&, const bms_content_item_t&) -> native_extent_t;

template<class Record>
auto native_record_array_t<Record>::from(std::string_view text, native_node_budget_t& budget)
    -> std::optional<native_record_array_t> {
    record_reader_t reader(text, budget);
    native_record_array_t result;
    if (!reader.finish(reader.read(result.records))) return {};
    // Drop the spare capacity of a growing vector: a project keeps every one of these.
    result.records.shrink_to_fit();
    result.bytes = static_cast<std::size_t>(reader.position() - text.data());
    result.extent = reader.extent();
    return result;
}
template struct native_record_array_t<note_t>;
template struct native_record_array_t<bgm_event_t>;
template struct native_record_array_t<bms_content_item_t>;

} // namespace wormedit::native_project_internal
