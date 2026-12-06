#include "compose.h"
#include "compose_sounds_view.h"

#include <utility>

namespace wormedit::ui {

compose_view_t::compose_view_t() = default;
compose_view_t::compose_view_t(indirect_t<compose_sounds_view_t>&& retained_sounds)
    : sounds(std::move(retained_sounds)) {}
compose_view_t::~compose_view_t() = default;
compose_view_t::compose_view_t(const compose_view_t&) = default;
compose_view_t::compose_view_t(compose_view_t&&) noexcept = default;
auto compose_view_t::operator=(const compose_view_t&) -> compose_view_t& = default;
auto compose_view_t::operator=(compose_view_t&&) noexcept -> compose_view_t& = default;

} // namespace wormedit::ui
