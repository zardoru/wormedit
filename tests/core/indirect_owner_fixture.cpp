#include "indirect_owner_fixture.h"

#include <string>
#include <utility>

struct indirect_slice_t {
    std::string label = "default";
    auto operator==(const indirect_slice_t&) const -> bool = default;
};

indirect_owner_t::indirect_owner_t() = default;
indirect_owner_t::~indirect_owner_t() = default;
indirect_owner_t::indirect_owner_t(const indirect_owner_t&) = default;
indirect_owner_t::indirect_owner_t(indirect_owner_t&&) noexcept = default;
auto indirect_owner_t::operator=(const indirect_owner_t&) -> indirect_owner_t& = default;
auto indirect_owner_t::operator=(indirect_owner_t&&) noexcept -> indirect_owner_t& = default;
auto indirect_owner_t::operator==(const indirect_owner_t&) const -> bool = default;

void set_slice_label(indirect_owner_t& owner, std::string label) { owner.slice->label = std::move(label); }
auto slice_label(const indirect_owner_t& owner) -> const std::string& { return owner.slice->label; }
