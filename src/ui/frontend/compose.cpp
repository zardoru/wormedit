#include "compose.h"
#include "compose_bga_catalog_view.h"
#include "compose_bga_event_view.h"
#include "compose_recipe_form_view.h"
#include "compose_semantic_layers_view.h"
#include "compose_sounds_view.h"

#include <utility>

namespace wormedit::ui {

compose_view_t::compose_view_t() = default;
compose_view_t::compose_view_t(indirect_t<compose_sounds_view_t>&& retained_sounds,
                               indirect_t<compose_semantic_layers_view_t>&& retained_semantic_layers,
                               indirect_t<compose_bga_catalog_view_t>&& retained_bga_catalog,
                               indirect_t<compose_recipe_form_view_t>&& retained_recipe_form)
    : semantic_layers(std::move(retained_semantic_layers)),
      bga_catalog(std::move(retained_bga_catalog)),
      recipe_form(std::move(retained_recipe_form)),
      sounds(std::move(retained_sounds)) {}
compose_view_t::~compose_view_t() = default;
compose_view_t::compose_view_t(const compose_view_t&) = default;
compose_view_t::compose_view_t(compose_view_t&&) noexcept = default;
auto compose_view_t::operator=(const compose_view_t&) -> compose_view_t& = default;
auto compose_view_t::operator=(compose_view_t&&) noexcept -> compose_view_t& = default;

} // namespace wormedit::ui
