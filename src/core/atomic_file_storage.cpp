#include <wormedit/core/atomic_file_storage.h>
#include "browser_file_publication.h"
#include "posix_save_destination.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string_view>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace wormedit {
namespace {
#ifdef _WIN32
using native_file_t = HANDLE;
const auto invalid_file = INVALID_HANDLE_VALUE;
#else
using native_file_t = int;
constexpr auto invalid_file = -1;
#endif

struct temporary_file_t {
    std::filesystem::path path;
    native_file_t handle{invalid_file};
    bool owned{};

    ~temporary_file_t() {
        close_ignoring_errors();
        if (owned && !path.empty()) {
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    }

    auto close_ignoring_errors() noexcept -> void {
        if (handle == invalid_file) {
            return;
        }
#ifdef _WIN32
        (void)CloseHandle(handle);
#else
        (void)::close(handle);
#endif
        handle = invalid_file;
    }
};

auto process_id() -> std::uint64_t {
#ifdef _WIN32
    return static_cast<std::uint64_t>(GetCurrentProcessId());
#else
    return static_cast<std::uint64_t>(::getpid());
#endif
}

auto native_error_category() -> const std::error_category& {
#ifdef _WIN32
    return std::system_category();
#else
    return std::generic_category();
#endif
}

auto make_temporary_path(const std::filesystem::path& destination, std::uint64_t sequence)
    -> std::filesystem::path {
    const auto parent =
        destination.has_parent_path() ? destination.parent_path() : std::filesystem::path{"."};
    auto name = destination.filename();
    name += ".wormedit-tmp-" + std::to_string(process_id()) + "-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
            std::to_string(sequence);
    return parent / name;
}

auto create_exclusive_file(const std::filesystem::path& path, native_file_t& handle,
                           int& error_value) -> bool {
#ifdef _WIN32
    handle = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL,
                         nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        error_value = static_cast<int>(GetLastError());
        return false;
    }
#else
    handle = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
    if (handle < 0) {
        error_value = errno;
        return false;
    }
#endif
    return true;
}

auto write_all(native_file_t handle, std::string_view bytes, int& error_value) -> bool {
    std::size_t offset{};
    while (offset < bytes.size()) {
#ifdef _WIN32
        const auto remaining = std::min<std::size_t>(bytes.size() - offset, 1U << 20U);
        DWORD written{};
        if (!WriteFile(handle, bytes.data() + offset, static_cast<DWORD>(remaining), &written,
                       nullptr) ||
            written == 0) {
            error_value = static_cast<int>(GetLastError());
            return false;
        }
        offset += written;
#else
        const auto written = ::write(handle, bytes.data() + offset, bytes.size() - offset);
        if (written < 0 && errno == EINTR) {
            continue;
        }
        if (written <= 0) {
            error_value = errno;
            return false;
        }
        offset += static_cast<std::size_t>(written);
#endif
    }
    return true;
}

auto flush_file(native_file_t handle, int& error_value) -> bool {
#ifdef _WIN32
    if (!FlushFileBuffers(handle)) {
        error_value = static_cast<int>(GetLastError());
        return false;
    }
#else
    while (::fsync(handle) != 0) {
        if (errno == EINTR) {
            continue;
        }
        error_value = errno;
        return false;
    }
#endif
    return true;
}

auto close_file(native_file_t& handle, int& error_value) -> bool {
#ifdef _WIN32
    const auto closed = CloseHandle(handle) != 0;
    if (!closed) {
        error_value = static_cast<int>(GetLastError());
    }
#else
    const auto closed = ::close(handle) == 0;
    if (!closed) {
        error_value = errno;
    }
#endif
    handle = invalid_file;
    return closed;
}

auto atomic_replace(const std::filesystem::path& temporary,
                    const std::filesystem::path& destination, std::string& error,
                    bool replace_existing = true) -> bool {
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), destination.c_str(),
                     (replace_existing ? MOVEFILE_REPLACE_EXISTING : 0) | MOVEFILE_WRITE_THROUGH)) {
        error = "atomic file replacement failed with Windows error " +
                std::to_string(GetLastError());
        return false;
    }
#else
    if (!replace_existing) {
#ifdef __EMSCRIPTEN__
        if (platform::browser_move_no_replace(temporary, destination) == 0) return true;
#else
        if (::link(temporary.c_str(), destination.c_str()) == 0) return true;
#endif
        error = "atomic file publication failed: " + std::error_code(errno, std::generic_category()).message();
        return false;
    }
    if (::rename(temporary.c_str(), destination.c_str()) != 0) {
        error = "atomic file replacement failed: " +
                std::error_code(errno, std::generic_category()).message();
        return false;
    }
#endif
    return true;
}

} // namespace

struct prepared_atomic_file_t::storage_t {
    temporary_file_t temporary;
    std::filesystem::path destination;
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    std::optional<std::filesystem::perms> permissions;
#endif
    auto prepare(const std::filesystem::path& path) -> atomic_file_save_outcome_t;
};
prepared_atomic_file_t::prepared_atomic_file_t(std::unique_ptr<storage_t> storage) : storage_(std::move(storage)) {}
prepared_atomic_file_t::prepared_atomic_file_t(prepared_atomic_file_t&&) noexcept = default;
auto prepared_atomic_file_t::operator=(prepared_atomic_file_t&&) noexcept -> prepared_atomic_file_t& = default;
prepared_atomic_file_t::~prepared_atomic_file_t() = default;

namespace {
auto native_error_message(std::string_view what, int error) -> std::string {
    return std::string{what} + std::error_code(error, native_error_category()).message();
}

auto create_temporary_beside(const std::filesystem::path& path, temporary_file_t& temporary)
    -> atomic_file_save_outcome_t {
    if (path.empty() || path.filename().empty()) return std::unexpected("destination must name a file");
    static std::atomic<std::uint64_t> temporary_sequence{1};
    for (int attempt = 0; attempt < 32; ++attempt) {
        const auto sequence = temporary_sequence.fetch_add(1, std::memory_order_relaxed);
        temporary.path = make_temporary_path(path, sequence);
        int error{};
        if (create_exclusive_file(temporary.path, temporary.handle, error)) {
            temporary.owned = true;
            return {};
        }
#ifdef _WIN32
        const auto collision = error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS;
#else
        const auto collision = error == EEXIST;
#endif
        if (!collision) return std::unexpected(native_error_message("could not create same-directory temporary file: ", error));
    }
    return std::unexpected("could not allocate a unique temporary file path");
}

auto flush_and_close(temporary_file_t& temporary) -> atomic_file_save_outcome_t {
    int error{};
    if (!flush_file(temporary.handle, error))
        return std::unexpected(native_error_message("could not flush temporary file: ", error));
    if (!close_file(temporary.handle, error))
        return std::unexpected(native_error_message("could not close temporary file: ", error));
    return {};
}

// Reopens a temporary that another writer filled by path, so it is flushed like ours.
auto reopen_for_flush(temporary_file_t& temporary) -> atomic_file_save_outcome_t {
#ifdef _WIN32
    temporary.handle = CreateFileW(temporary.path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
    if (temporary.handle == INVALID_HANDLE_VALUE)
        return std::unexpected(native_error_message("could not reopen temporary file: ", static_cast<int>(GetLastError())));
#else
    temporary.handle = ::open(temporary.path.c_str(), O_WRONLY);
    if (temporary.handle < 0) return std::unexpected(native_error_message("could not reopen temporary file: ", errno));
#endif
    return {};
}

auto finish_prepared(temporary_file_t& temporary, const prepared_atomic_file_t::validator_t& validate,
                     std::stop_token stop) -> atomic_file_save_outcome_t {
    if (stop.stop_requested()) return std::unexpected("File preparation cancelled.");
    if (validate) {
        if (auto verified = validate(temporary.path); !verified) return verified;
    }
    if (stop.stop_requested()) return std::unexpected("File preparation cancelled.");
    return {};
}
auto write_temporary_bytes(temporary_file_t& temporary, std::string_view bytes) -> atomic_file_save_outcome_t {
    int error{};
    if (!write_all(temporary.handle, bytes, error))
        return std::unexpected(native_error_message("could not write temporary file: ", error));
    return flush_and_close(temporary);
}
} // namespace

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
auto posix_save_destination_t::apply_permissions(const std::filesystem::path& temporary,
                                                 std::filesystem::perms mode) -> atomic_file_save_outcome_t {
    temporary_file_t file{.path = temporary, .handle = ::open(temporary.c_str(), O_WRONLY | O_NOFOLLOW | O_NONBLOCK)};
    if (file.handle == invalid_file || ::fchmod(file.handle, static_cast<mode_t>(mode)) != 0)
        return std::unexpected(native_error_message("could not preserve destination permissions: ", errno));
    return flush_and_close(file);
}
#endif

auto prepared_atomic_file_t::storage_t::prepare(const std::filesystem::path& path) -> atomic_file_save_outcome_t {
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    auto target = posix_save_destination_t::from(path);
    if (!target) return std::unexpected("could not resolve destination: " + target.error().message());
    destination = std::move(target->path);
    permissions = target->permissions;
#else
    destination = path;
#endif
    return create_temporary_beside(destination, temporary);
}

auto prepared_atomic_file_t::from(const std::filesystem::path& path, std::string_view bytes,
    std::size_t maximum_bytes, validator_t validate, std::stop_token stop)
    -> result_t<prepared_atomic_file_t, std::string> {
    if (path.empty() || path.filename().empty()) return std::unexpected("destination must name a file");
    if (bytes.size() > maximum_bytes) return std::unexpected("file exceeds its byte limit");
    if (stop.stop_requested()) return std::unexpected("File preparation cancelled.");
    auto storage = std::make_unique<storage_t>();
    if (auto created = storage->prepare(path); !created) return std::unexpected(std::move(created.error()));
    auto& temporary = storage->temporary;
    if (auto written = write_temporary_bytes(temporary, bytes); !written) return std::unexpected(std::move(written.error()));
    if (auto finished = finish_prepared(temporary, validate, stop); !finished)
        return std::unexpected(std::move(finished.error()));
    return prepared_atomic_file_t{std::move(storage)};
}

auto prepared_atomic_file_t::from_writer(const std::filesystem::path& path, const writer_t& write,
    validator_t validate, std::stop_token stop) -> result_t<prepared_atomic_file_t, std::string> {
    if (!write) return std::unexpected("a file writer is required");
    if (stop.stop_requested()) return std::unexpected("File preparation cancelled.");
    auto storage = std::make_unique<storage_t>();
    if (auto created = storage->prepare(path); !created) return std::unexpected(std::move(created.error()));
    auto& temporary = storage->temporary;
    temporary.close_ignoring_errors();
    if (auto written = write(temporary.path); !written) return std::unexpected(std::move(written.error()));
    if (auto reopened = reopen_for_flush(temporary); !reopened) return std::unexpected(std::move(reopened.error()));
    if (auto closed = flush_and_close(temporary); !closed) return std::unexpected(std::move(closed.error()));
    if (auto finished = finish_prepared(temporary, validate, stop); !finished)
        return std::unexpected(std::move(finished.error()));
    return prepared_atomic_file_t{std::move(storage)};
}

auto prepared_atomic_file_t::publish(bool replace_existing) -> atomic_file_save_outcome_t {
    if (!storage_) return std::unexpected("Prepared file is no longer available.");
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    if (replace_existing && storage_->permissions) {
        auto applied = posix_save_destination_t::apply_permissions(storage_->temporary.path, *storage_->permissions);
        if (!applied) return applied;
    }
#endif
    std::string message;
    if (!atomic_replace(storage_->temporary.path, storage_->destination, message, replace_existing)) {
        return std::unexpected(std::move(message));
    }
    storage_.reset();
    return {};
}

auto create_file_atomic(const std::filesystem::path& path, std::string_view bytes,
                        std::size_t maximum_bytes) -> atomic_file_save_outcome_t {
    // Automatic writes (preferences, cache files) replace the entry itself, even if it is a link.
    if (bytes.size() > maximum_bytes) return std::unexpected("file exceeds its byte limit");
    temporary_file_t temporary;
    if (auto created = create_temporary_beside(path, temporary); !created) return created;
    if (auto written = write_temporary_bytes(temporary, bytes); !written) return written;
    std::string message;
    if (!atomic_replace(temporary.path, path, message)) return std::unexpected(std::move(message));
    temporary.owned = false;
    return {};
}
auto open_exclusive_file(const std::filesystem::path& path) -> unique_file_t {
#ifdef _WIN32
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wbx") != 0) file = nullptr;
    return unique_file_t{file};
#else
    return unique_file_t{std::fopen(path.c_str(), "wbx")};
#endif
}
} // namespace wormedit
