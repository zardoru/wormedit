#pragma once

// Reads and writes the one spelling a native save gives the records a chart holds by the thousand,
// without building a JSON tree. This is not a JSON parser. It recognizes only text this writer can
// produce, so whatever it accepts already has the saved shape, and every other spelling is left to
// nlohmann::json.
#include "native_project_value_codec.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::native_project_internal {

// Each function here exists for note_t, bgm_event_t and bms_content_item_t.

// Appends one record and returns the JSON it amounts to, counting the record itself.
template<class Record> auto append_native_record(std::string& output, const Record& record) -> native_extent_t;

// JSON values that concurrent readers may still accept between them.
class native_node_budget_t {
  public:
    explicit native_node_budget_t(std::size_t nodes) : remaining_(nodes) {}
    // Returns how many it granted: all of them, or what was left.
    [[nodiscard]] auto take(std::size_t nodes) -> std::size_t {
        auto remaining = remaining_.load(std::memory_order_relaxed);
        while (!remaining_.compare_exchange_weak(remaining, remaining - std::min(remaining, nodes),
                                                 std::memory_order_relaxed)) {}
        return std::min(remaining, nodes);
    }
    void give_back(std::size_t nodes) { remaining_.fetch_add(nodes, std::memory_order_relaxed); }

  private:
    std::atomic_size_t remaining_;
};

template<class Record> struct native_record_array_t {
    // Reads the array at the start of `text`. Empty when it is spelled any other way, or holds
    // more values than the budget has left.
    [[nodiscard]] static auto from(std::string_view text, native_node_budget_t& budget)
        -> std::optional<native_record_array_t>;

    std::size_t bytes{};
    native_extent_t extent;
    std::vector<Record> records;
};

} // namespace wormedit::native_project_internal
