#include "workspace.h"
#include "audio_slices_view.h"
#include "metadata_view.h"
#include "options_view.h"
#include "setup_view.h"

#include <utility>

namespace wormedit::ui {

auto workspace_view_t::find_menu_command(std::string_view id) const -> const menu_command_view_t* {
    const auto found = std::ranges::find(menu_commands, id, &menu_command_view_t::id);
    return found == menu_commands.end() ? nullptr : &*found;
}

auto workspace_view_t::is_options_open() const -> bool {
    return options->visible;
}

namespace {
// Hands over a panel box; a view that was itself moved from gets a fresh one.
template<class Panel>
auto take_box(indirect_t<Panel>& box) -> indirect_t<Panel> {
    if (box.valueless_after_move()) box = {};
    return std::move(box);
}
} // namespace

workspace_view_t::workspace_view_t() = default;
workspace_view_t::~workspace_view_t() = default;
workspace_view_t::workspace_view_t(const workspace_view_t&) = default;
workspace_view_t::workspace_view_t(workspace_view_t&&) noexcept = default;
auto workspace_view_t::operator=(const workspace_view_t&) -> workspace_view_t& = default;
auto workspace_view_t::operator=(workspace_view_t&&) noexcept -> workspace_view_t& = default;

workspace_view_t::workspace_view_t(adopt_panels_t, workspace_view_t& previous)
    : options(take_box(previous.options)),
      setup(take_box(previous.setup)),
      metadata(take_box(previous.metadata)),
      compose(std::move(previous.compose)),
      audio_slices(take_box(previous.audio_slices)) {}

auto workspace_view_t::adopting_panels_of(workspace_view_t& previous) -> workspace_view_t {
    return workspace_view_t{adopt_panels_t{}, previous};
}

} // namespace wormedit::ui
