#pragma once

#include <type_traits>
#include <utility>

namespace wormedit {

// A value held on the heap so the owner's header can name it with only a forward declaration.
// It behaves like a T member: copying copies the value, const owners give const access, and ==
// compares values. It is never empty; only a moved-from box is valueless, and it may only be
// assigned to or destroyed.
//
// Mirrors C++26 std::indirect (P3019). Replace this class with
// `template <class T> using indirect_t = std::indirect<T>;` once every toolchain we ship with
// defines __cpp_lib_indirect (libstdc++ 16 does; libc++, used by Emscripten and Apple, does not yet).
//
// Usage: see "Box a churning slice" in docs/chart-editor-plan/decisions/code-style.md. The owner
// declares its special members in the header and defaults them in a .cpp that includes T.
template <class T>
class indirect_t {
  public:
    using value_type = T;

    indirect_t() : value_(new T()) {}
    template <class... Args>
    explicit indirect_t(std::in_place_t, Args&&... args) : value_(new T(std::forward<Args>(args)...)) {}
    template <class U = T>
        requires(!std::is_same_v<std::remove_cvref_t<U>, indirect_t> &&
                 !std::is_same_v<std::remove_cvref_t<U>, std::in_place_t> && std::is_constructible_v<T, U>)
    explicit indirect_t(U&& value) : value_(new T(std::forward<U>(value))) {}

    indirect_t(const indirect_t& other) : value_(other.value_ ? new T(*other.value_) : nullptr) {}
    indirect_t(indirect_t&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
    ~indirect_t() { delete value_; }

    auto operator=(const indirect_t& other) -> indirect_t& {
        if (this == &other) return *this;
        if (value_ && other.value_) *value_ = *other.value_;
        else indirect_t(other).swap(*this);
        return *this;
    }
    auto operator=(indirect_t&& other) noexcept -> indirect_t& {
        indirect_t(std::move(other)).swap(*this);
        return *this;
    }

    void swap(indirect_t& other) noexcept { std::swap(value_, other.value_); }
    friend void swap(indirect_t& left, indirect_t& right) noexcept { left.swap(right); }

    [[nodiscard]] auto valueless_after_move() const noexcept -> bool { return value_ == nullptr; }

    [[nodiscard]] auto operator*() & noexcept -> T& { return *value_; }
    [[nodiscard]] auto operator*() const& noexcept -> const T& { return *value_; }
    [[nodiscard]] auto operator->() noexcept -> T* { return value_; }
    [[nodiscard]] auto operator->() const noexcept -> const T* { return value_; }

    [[nodiscard]] friend auto operator==(const indirect_t& left, const indirect_t& right) -> bool {
        if (left.valueless_after_move() || right.valueless_after_move())
            return left.valueless_after_move() == right.valueless_after_move();
        return *left == *right;
    }

  private:
    T* value_;
};

} // namespace wormedit
