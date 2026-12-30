#include "private_folder.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <system_error>
#include <utility>

namespace wormedit {

auto private_folder_t::from(const std::filesystem::path& parent, std::string_view prefix)
    -> result_t<private_folder_t, std::string> {
    static std::atomic<std::uint64_t> sequence{1};
    std::error_code error;
    for (int attempt = 0; attempt < 32; ++attempt) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        auto folder = parent / (std::string{prefix} + std::to_string(stamp) + "-" + std::to_string(sequence.fetch_add(1)));
        if (std::filesystem::create_directory(folder, error)) {
            std::filesystem::permissions(folder, std::filesystem::perms::owner_all, error);
            return private_folder_t{std::move(folder)};
        }
        if (error) break;
    }
    return std::unexpected("Could not create a temporary folder in " + parent.string() + ".");
}

private_folder_t::private_folder_t(private_folder_t&& other) noexcept : path_(std::exchange(other.path_, {})) {}

private_folder_t::~private_folder_t() {
    if (path_.empty()) return;
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
}

auto private_folder_t::release() -> std::filesystem::path { return std::exchange(path_, {}); }

} // namespace wormedit
