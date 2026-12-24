#pragma once

#include <filesystem>

// The checkout this test was built from, as an absolute path. Use this instead of __FILE__, which
// ccache rewrites to a path relative to whichever folder the compiler ran in.
[[nodiscard]] auto test_source_root() -> std::filesystem::path;
