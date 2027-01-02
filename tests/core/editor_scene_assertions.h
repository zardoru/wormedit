#pragma once

// Shared by the field scene test files; the chart and view fixtures are in editor_scene_fixture.h.

#include <wormedit/core/editor_scene.h>

#include <algorithm>

namespace wormedit::test {

inline auto has_code(const wormedit::diagnostic_list_t& diagnostics, wormedit::diagnostic_code_t code)
    -> bool {
    return std::ranges::any_of(diagnostics, [code](const auto& item) { return item.code == code; });
}

} // namespace wormedit::test
