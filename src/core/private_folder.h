#pragma once

#include <wormedit/core/result.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace wormedit {

// A new folder that only this user can open. It goes away with this value, unless released.
class private_folder_t {
  public:
    // The folder's name starts with `prefix`.
    [[nodiscard]] static auto from(const std::filesystem::path& parent, std::string_view prefix)
        -> result_t<private_folder_t, std::string>;

    private_folder_t(private_folder_t&&) noexcept;
    auto operator=(private_folder_t&&) -> private_folder_t& = delete;
    ~private_folder_t();

    [[nodiscard]] auto path() const -> const std::filesystem::path& { return path_; }
    // Leaves the folder to the caller.
    [[nodiscard]] auto release() -> std::filesystem::path;

  private:
    explicit private_folder_t(std::filesystem::path path) : path_(std::move(path)) {}

    std::filesystem::path path_;
};

} // namespace wormedit
