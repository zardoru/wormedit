#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <utility>
#include <vector>

namespace wormedit {

// A vector whose copies share one buffer until a writer needs them. A mutable reference
// can outlive the call that returned it, including across a nested snapshot.
// Once exposed, that buffer stays private and subsequent copies clone it.
// Const iterators and views are valid only until the next mutable access.
template <class Value>
class shared_records_t {
    using storage_t = std::vector<Value>;
    // A fresh buffer can be shared OR lend a mutable reference, never both.
    // Const snapshot copies may freeze the same buffer on multiple threads.
    enum class access_t { fresh, shared, exposed };
    struct buffer_t {
        storage_t values;
        std::atomic<access_t> access{access_t::fresh};
    };

  public:
    using value_type = Value;
    using iterator = typename storage_t::iterator;
    using const_iterator = typename storage_t::const_iterator;

    shared_records_t() = default;
    shared_records_t(std::initializer_list<Value> values)
        : buffer_(std::make_shared<buffer_t>(storage_t(values))) {}
    explicit shared_records_t(std::vector<Value>&& values)
        : buffer_(std::make_shared<buffer_t>(std::move(values))) {}
    shared_records_t(const shared_records_t& other) : buffer_(other.snapshot()) {}
    shared_records_t(shared_records_t&&) noexcept = default;
    auto operator=(shared_records_t&&) noexcept -> shared_records_t& = default;
    auto operator=(const shared_records_t& other) -> shared_records_t& {
        if (this != &other) buffer_ = other.snapshot();
        return *this;
    }

    [[nodiscard]] auto read() const noexcept -> const storage_t& {
        static const storage_t empty;
        return buffer_ ? buffer_->values : empty;
    }
    [[nodiscard]] auto edit() -> storage_t& {
        auto& values = writable();
        buffer_->access.store(access_t::exposed, std::memory_order_relaxed);
        return values;
    }
    [[nodiscard]] auto shares_buffer(const shared_records_t& other) const noexcept -> bool {
        return buffer_ == other.buffer_;
    }
    [[nodiscard]] auto operator==(const shared_records_t& other) const -> bool {
        return shares_buffer(other) || read() == other.read();
    }
    [[nodiscard]] auto empty() const noexcept -> bool { return read().empty(); }
    [[nodiscard]] auto size() const noexcept -> std::size_t { return read().size(); }
    auto begin() const noexcept -> const_iterator { return read().begin(); }
    auto end() const noexcept -> const_iterator { return read().end(); }
    auto begin() -> iterator { return edit().begin(); }
    auto end() -> iterator { return edit().end(); }
    auto front() const -> const Value& { return read().front(); }
    auto front() -> Value& { return edit().front(); }
    auto back() const -> const Value& { return read().back(); }
    auto back() -> Value& { return edit().back(); }
    auto operator[](std::size_t i) const -> const Value& { return read()[i]; }
    auto operator[](std::size_t i) -> Value& { return edit()[i]; }
    auto at(std::size_t i) const -> const Value& { return read().at(i); }
    auto at(std::size_t i) -> Value& { return edit().at(i); }
    auto data() const noexcept -> const Value* { return read().data(); }
    auto data() -> Value* { return edit().data(); }

    void reserve(std::size_t count) { writable().reserve(count); }
    void push_back(Value value) { writable().push_back(std::move(value)); }
    // `change` may not keep the reference it gets, so the buffer stays shareable.
    template<class Change> void update(std::size_t i, Change change) { change(writable()[i]); }
    void pop_back() { writable().pop_back(); }
    void resize(std::size_t count) { writable().resize(count); }
    void clear() noexcept {
        if (is_shared()) buffer_.reset();
        else if (buffer_) buffer_->values.clear();
    }
    auto insert(iterator where, const Value& value) -> iterator { return edit().insert(where, value); }
    auto erase(iterator where) -> iterator { return edit().erase(where); }
    auto erase(iterator first, iterator last) -> iterator { return edit().erase(first, last); }

    // Most buffers hold no match when deleting across a chart. Inspect them read-only.
    template<class Predicate> auto erase_if(Predicate matches) -> std::size_t {
        if (std::ranges::none_of(read(), matches)) return 0;
        return std::erase_if(writable(), [&](const Value& value) { return matches(value); });
    }

  private:
    [[nodiscard]] auto snapshot() const -> std::shared_ptr<buffer_t> {
        if (!buffer_) return {};
        const auto access = buffer_->access.load(std::memory_order_relaxed);
        if (access == access_t::exposed) return std::make_shared<buffer_t>(buffer_->values);
        if (access == access_t::fresh)
            buffer_->access.store(access_t::shared, std::memory_order_relaxed);
        return buffer_;
    }
    [[nodiscard]] auto is_shared() const noexcept -> bool {
        return buffer_ && buffer_->access.load(std::memory_order_relaxed) == access_t::shared;
    }
    auto writable() -> storage_t& {
        if (!buffer_) buffer_ = std::make_shared<buffer_t>();
        else if (is_shared()) buffer_ = std::make_shared<buffer_t>(buffer_->values);
        return buffer_->values;
    }
    std::shared_ptr<buffer_t> buffer_;
};

} // namespace wormedit
