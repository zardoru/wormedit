#include "native_note_text.h"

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
#include <utility>

namespace wormedit::native_project_internal {
namespace {
using json = nlohmann::json;

// Characters a JSON string holds as themselves without a UTF-8 check.
auto is_plain(char character) -> bool {
    const auto byte = static_cast<unsigned char>(character);
    return byte >= 0x20 && byte < 0x80 && byte != '"' && byte != '\\';
}

class note_writer_t {
  public:
    explicit note_writer_t(std::string& output) : output_(output) {}

    // Appends what was written and returns how many JSON values it holds.
    auto finish() -> std::size_t {
        flush();
        return json_nodes_;
    }

    void write(bool value) { literal(value ? "true" : "false"); }
    template<std::integral Value> void write(Value value) {
        ++json_nodes_;
        std::array<char, std::numeric_limits<Value>::digits10 + 3> text;
        const auto end = std::to_chars(text.data(), text.data() + text.size(), value).ptr;
        put({text.data(), end});
    }
    template<class Value> requires std::is_enum_v<Value> void write(Value value) { write(std::to_underlying(value)); }
    template<class Tag> void write(stable_id_t<Tag> value) { write(value.value); }
    void write(const std::string& value) {
        ++json_nodes_;
        if (!std::ranges::all_of(value, is_plain)) return put(json(value).dump());
        put('"');
        put(value);
        put('"');
    }
    template<class Value> void write(const std::optional<Value>& value) {
        if (value) write(*value);
        else literal("null");
    }
    template<class Value> void write(const std::vector<Value>& values) {
        ++json_nodes_;
        put('[');
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (i) put(',');
            write(values[i]);
        }
        put(']');
    }
    template<native_record Value> void write(const Value& value) {
        ++json_nodes_;
        char before = '{';
        visit_native_fields(value, [&](const auto& key, const auto& member, bool is_optional) {
            if (is_optional && is_empty_field(member)) return;
            put_key(std::exchange(before, ','), key);
            write(member);
        });
        put('}');
    }

  private:
    void literal(std::string_view text) {
        ++json_nodes_;
        put(text);
    }
    // A note is a few dozen short pieces. Fixed-size copies into a small buffer avoid checking
    // and growing the project string for each one.
    template<std::size_t Size> void put_key(char before, const char (&key)[Size]) {
        // before + quote + key + quote + colon
        static_assert(Size + 3 <= buffer_bytes);
        if (Size + 3 > pending_.size() - pending_bytes_) flush();
        auto* next = pending_.data() + pending_bytes_;
        next[0] = before;
        next[1] = '"';
        std::memcpy(next + 2, key, Size - 1);
        next[Size + 1] = '"';
        next[Size + 2] = ':';
        pending_bytes_ += Size + 3;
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
    std::size_t json_nodes_{};
};

// Every read returns false at the first byte the writer would not have produced there.
class note_reader_t {
  public:
    explicit note_reader_t(std::string_view text) : next_(text.data()), end_(text.data() + text.size()) {}
    auto json_nodes() const -> std::size_t { return json_nodes_; }
    auto position() const -> const char* { return next_; }

    auto take(char expected) -> bool {
        if (next_ == end_ || *next_ != expected) return false;
        ++next_;
        return true;
    }

    auto read(bool& value) -> bool {
        ++json_nodes_;
        value = take_text("true");
        return value || take_text("false");
    }
    template<std::integral Value> auto read(Value& value) -> bool {
        ++json_nodes_;
        // No saved note number is negative, and JSON forbids a leading zero.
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
        ++json_nodes_;
        const auto* start = next_;
        if (!take('"')) return false;
        next_ = std::find_if_not(next_, end_, is_plain);
        if (take('"')) {
            value.assign(start + 1, next_ - 1);
            return true;
        }
        return read_escaped(start, value);
    }
    template<class Value> auto read(std::optional<Value>& value) -> bool {
        if (!take_text("null")) return read(value.emplace());
        ++json_nodes_;
        return true;
    }
    template<class Value> auto read(std::vector<Value>& values) -> bool {
        ++json_nodes_;
        if (!take('[')) return false;
        if (take(']')) return true;
        do {
            if (json_nodes_ > native_project_limits_t::maximum_materialized_json_nodes) return false;
            if (!read(values.emplace_back())) return false;
        } while (take(','));
        return take(']');
    }
    template<native_record Value> auto read(Value& value) -> bool {
        ++json_nodes_;
        char before = '{';
        bool matches = true;
        visit_native_fields(value, [&](const auto& key, auto& member, bool is_optional) {
            if (!matches) return;
            if (!take_key(before, key)) {
                matches = is_optional;
                return;
            }
            before = ',';
            // An empty optional field is left out, so finding one is another spelling.
            matches = read(member) && !(is_optional && is_empty_field(member));
        });
        return matches && take('}');
    }

  private:
    auto take_text(std::string_view expected) -> bool {
        if (static_cast<std::size_t>(end_ - next_) < expected.size() ||
            std::memcmp(next_, expected.data(), expected.size()) != 0) return false;
        next_ += expected.size();
        return true;
    }
    template<std::size_t Size> auto take_key(char before, const char (&key)[Size]) -> bool {
        // before + quote + key + quote + colon
        if (static_cast<std::size_t>(end_ - next_) < Size + 3 || next_[0] != before || next_[1] != '"' ||
            std::memcmp(next_ + 2, key, Size - 1) != 0 || next_[Size + 1] != '"' || next_[Size + 2] != ':')
            return false;
        next_ += Size + 3;
        return true;
    }
    // Escapes and other languages are rare enough here to use the JSON library.
    auto read_escaped(const char* start, std::string& value) -> bool {
        while (next_ != end_ && *next_ != '"') next_ += *next_ == '\\' && end_ - next_ > 1 ? 2 : 1;
        if (!take('"')) return false;
        const auto text = json::parse(start, next_, nullptr, false);
        if (!text.is_string()) return false;
        value = text.get_ref<const std::string&>();
        return true;
    }

    const char* next_;
    const char* end_;
    std::size_t json_nodes_{};
};
} // namespace

auto append_native_note(std::string& output, const note_t& note) -> std::size_t {
    note_writer_t writer(output);
    writer.write(note);
    return writer.finish();
}

auto native_note_array_t::from(std::string_view text) -> std::optional<native_note_array_t> {
    note_reader_t reader(text);
    std::vector<note_t> notes;
    if (!reader.read(notes)) return {};
    native_note_array_t result{.bytes = static_cast<std::size_t>(reader.position() - text.data()),
                               .json_nodes = reader.json_nodes()};
    // Leave out the spare capacity of a growing vector: a project keeps every one of these.
    result.notes.reserve(notes.size());
    for (const auto& note : notes) result.notes.push_back(note);
    return result;
}

} // namespace wormedit::native_project_internal
