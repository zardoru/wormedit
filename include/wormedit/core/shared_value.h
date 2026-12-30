#pragma once

#include <atomic>
#include <concepts>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// Small fields for records a chart holds by the thousand. Each is one pointer: null while the
// field is empty, and otherwise to a value that every copy of the record shares.
namespace wormedit {

// Use this like a std::optional, except that the value is read-only in place. Assign to change it.
template<class Value>
class shared_optional_t {
    struct box_t {
        Value value;
        std::atomic<std::size_t> owners{1};
    };

  public:
    using value_type = Value;

    shared_optional_t() noexcept = default;
    shared_optional_t(std::nullopt_t) noexcept {}
    template<class Source>
        requires(std::convertible_to<Source, Value> &&
                 !std::derived_from<std::remove_cvref_t<Source>, shared_optional_t>)
    shared_optional_t(Source&& value) : box_(new box_t{Value(std::forward<Source>(value))}) {}
    shared_optional_t(const std::optional<Value>& value) : box_(value ? new box_t{*value} : nullptr) {}
    shared_optional_t(const shared_optional_t& other) noexcept : box_(other.box_) {
        if (box_) box_->owners.fetch_add(1, std::memory_order_relaxed);
    }
    shared_optional_t(shared_optional_t&& other) noexcept : box_(std::exchange(other.box_, nullptr)) {}
    ~shared_optional_t() {
        // The last owner must see what the others read before it frees the value.
        if (box_ && box_->owners.fetch_sub(1, std::memory_order_acq_rel) == 1) delete box_;
    }
    auto operator=(const shared_optional_t& other) noexcept -> shared_optional_t& {
        shared_optional_t(other).swap(*this);
        return *this;
    }
    auto operator=(shared_optional_t&& other) noexcept -> shared_optional_t& {
        shared_optional_t(std::move(other)).swap(*this);
        return *this;
    }
    void swap(shared_optional_t& other) noexcept { std::swap(box_, other.box_); }
    void reset() noexcept { shared_optional_t().swap(*this); }

    [[nodiscard]] auto has_value() const noexcept -> bool { return box_ != nullptr; }
    [[nodiscard]] explicit operator bool() const noexcept { return has_value(); }
    [[nodiscard]] auto operator*() const noexcept -> const Value& { return box_->value; }
    [[nodiscard]] auto operator->() const noexcept -> const Value* { return &box_->value; }
    [[nodiscard]] auto value_or(Value fallback) const -> Value { return box_ ? box_->value : std::move(fallback); }
    [[nodiscard]] operator std::optional<Value>() const { return box_ ? std::optional{box_->value} : std::nullopt; }

    [[nodiscard]] friend auto operator==(const shared_optional_t& left, const shared_optional_t& right) -> bool {
        return left.box_ == right.box_ || (left && right && *left == *right);
    }
    // Without this, std::optional's own comparison would call two empty ones different.
    [[nodiscard]] friend auto operator==(const shared_optional_t& left, const std::optional<Value>& right) -> bool {
        return left.has_value() == right.has_value() && (!left || *left == *right);
    }
    template<class Other>
        requires(std::convertible_to<const Other&, Value>)
    [[nodiscard]] friend auto operator==(const shared_optional_t& left, const Other& right) -> bool {
        return left && *left == right;
    }

  private:
    box_t* box_{};
};

// Read-only text that repeats across records, such as the BMS channel a note came from. Equal
// texts made on one thread usually share their characters, so a repeated one costs a pointer.
class shared_text_t {
  public:
    shared_text_t() noexcept = default;
    template<class Text>
        requires(std::convertible_to<const Text&, std::string_view> && !std::same_as<Text, shared_text_t>)
    shared_text_t(const Text& text) : shared_text_t(from(text)) {}
    [[nodiscard]] static auto from(std::string_view text) -> shared_text_t;

    [[nodiscard]] auto read() const noexcept -> const std::string& {
        static const std::string empty;
        return text_ ? *text_ : empty;
    }
    [[nodiscard]] operator std::string_view() const noexcept { return read(); }
    [[nodiscard]] auto empty() const noexcept -> bool { return !text_; }
    [[nodiscard]] auto operator==(const shared_text_t&) const -> bool = default;
    template<class Text>
        requires(std::convertible_to<const Text&, std::string_view> && !std::same_as<Text, shared_text_t>)
    [[nodiscard]] auto operator==(const Text& other) const -> bool { return read() == std::string_view{other}; }

  private:
    shared_optional_t<std::string> text_; // Never holds an empty string.
};

} // namespace wormedit
