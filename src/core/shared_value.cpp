#include <wormedit/core/shared_value.h>

#include <array>
#include <functional>

namespace wormedit {

auto shared_text_t::from(std::string_view text) -> shared_text_t {
    // Longer texts are mostly whole source lines, which seldom repeat and would stay in memory.
    constexpr std::size_t longest_kept = 256;
    // Covers the 1,295 object names a BMS chart can use without many of them sharing a place.
    static thread_local std::array<shared_text_t, 4096> recent;
    if (text.empty()) return {};
    if (text.size() > longest_kept) {
        shared_text_t result;
        result.text_ = std::string{text};
        return result;
    }
    auto& kept = recent[std::hash<std::string_view>{}(text) % recent.size()];
    if (kept != text) kept.text_ = std::string{text};
    return kept;
}

} // namespace wormedit
