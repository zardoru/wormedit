#pragma once

#include <wormedit/core/indirect.h>

#include <string>

// An owner that names its boxed slice with only a forward declaration, as a frequently included
// view does. Its special members are defaulted in indirect_owner_fixture.cpp.
struct indirect_slice_t;

struct indirect_owner_t {
    indirect_owner_t();
    ~indirect_owner_t();
    indirect_owner_t(const indirect_owner_t&);
    indirect_owner_t(indirect_owner_t&&) noexcept;
    auto operator=(const indirect_owner_t&) -> indirect_owner_t&;
    auto operator=(indirect_owner_t&&) noexcept -> indirect_owner_t&;
    auto operator==(const indirect_owner_t&) const -> bool;

    int revision{};
    wormedit::indirect_t<indirect_slice_t> slice;
};

// The slice owner's operations; only indirect_owner_fixture.cpp sees the slice's fields.
void set_slice_label(indirect_owner_t& owner, std::string label);
[[nodiscard]] auto slice_label(const indirect_owner_t& owner) -> const std::string&;
