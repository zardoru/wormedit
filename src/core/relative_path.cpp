#include <wormedit/core/relative_path.h>

#include "text_util.h"

#include <algorithm>
#include <cstddef>
#include <string>

namespace wormedit {
namespace {

constexpr std::size_t maximum_plain_filename_bytes = 240;

auto has_control_byte(std::u8string_view bytes) -> bool {
    return std::ranges::any_of(bytes, [](char8_t byte) {
        return byte < 0x20 || byte == 0x7f;
    });
}

auto has_drive_prefix(std::string_view text) -> bool {
    return text.size() >= 2 && text[1] == ':' &&
           ((text[0] >= 'A' && text[0] <= 'Z') || (text[0] >= 'a' && text[0] <= 'z'));
}

} // namespace

auto is_safe_relative_path(const std::filesystem::path& path) -> bool {
    if (path.empty() || path.is_absolute() || path.has_root_name() || path.has_root_directory())
        return false;
    // Match lexically_normal's separator style while retaining repeated separators for comparison.
    auto preferred = path;
    preferred.make_preferred();
    if (preferred.native() != path.lexically_normal().native())
        return false;
    return std::ranges::none_of(path, [](const std::filesystem::path& part) {
        return part.empty() || part == "." || part == ".." || has_control_byte(part.u8string());
    });
}

auto is_safe_plain_filename(std::string_view name) -> bool {
    if (name.size() > maximum_plain_filename_bytes || name.find('\\') != std::string_view::npos)
        return false;
    const std::filesystem::path path = text_util::path_from_utf8(name);
    return is_safe_relative_path(path) && path.filename() == path;
}

auto safe_relative_path_from_text(std::string_view text)
    -> std::optional<std::filesystem::path> {
    if (text.empty()) return std::nullopt;
    std::string normalized(text);
    std::ranges::replace(normalized, '\\', '/');
    if (normalized.front() == '/' || has_drive_prefix(normalized)) return std::nullopt;
    auto path = text_util::path_from_utf8(normalized);
    if (path.filename().empty() || !is_safe_relative_path(path))
        return std::nullopt;
    return path;
}

auto relative_path_from_chart_text(std::string_view text)
    -> std::optional<std::filesystem::path> {
    if (text.empty() || text.find('\0') != std::string_view::npos) return std::nullopt;
    std::string normalized(text);
    std::ranges::replace(normalized, '\\', '/');
    if (normalized.front() == '/' || has_drive_prefix(normalized)) return std::nullopt;
    const auto path = text_util::path_from_utf8(normalized);
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory() ||
        std::ranges::any_of(path, [](const auto& component) { return component == ".."; }))
        return std::nullopt;
    auto result = path.lexically_normal();
    if (result.filename().empty() || result.filename() == ".") return std::nullopt;
    return result;
}

} // namespace wormedit
