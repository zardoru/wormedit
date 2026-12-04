#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace wormedit::audio {

[[nodiscard]] inline auto checked_frame_end(std::uint64_t begin, std::uint64_t count)
    -> std::optional<std::uint64_t> {
    if (count > std::numeric_limits<std::uint64_t>::max() - begin)
        return std::nullopt;
    return begin + count;
}

} // namespace wormedit::audio
