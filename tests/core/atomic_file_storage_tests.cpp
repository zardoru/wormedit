#include <wormedit/core/atomic_file_storage.h>
#include "../support/temporary_directory.h"
#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <iterator>

namespace {
auto read_text(const std::filesystem::path& path) -> std::string {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}
void check_unpublished(const std::filesystem::path& destination, const std::filesystem::path& temporary) {
    CHECK(read_text(temporary) == "new");
    CHECK(read_text(destination) == "old");
}
void check_publication(wormedit::prepared_atomic_file_t& prepared,
    const std::filesystem::path& destination, const std::filesystem::path& temporary) {
    CHECK(read_text(destination) == "old");
    CHECK_FALSE(prepared.publish(false));
    CHECK(read_text(destination) == "old");
    REQUIRE(prepared.publish(true));
    CHECK(read_text(destination) == "new");
    CHECK_FALSE(std::filesystem::exists(temporary));
}
void check_cleanup(const std::filesystem::path& directory, const std::filesystem::path& temporary) {
    CHECK_FALSE(std::filesystem::exists(temporary));
    CHECK(std::filesystem::is_empty(directory));
}
}
TEST_CASE("Prepared atomic files validate privately and publish only on explicit acceptance", "[unit][atomic-file]") {
    auto directory = wormedit::test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto destination = directory->path() / "preview.ogg";
    REQUIRE(wormedit::create_file_atomic(destination, "old", 1024));
    std::filesystem::path temporary;
    auto prepared = wormedit::prepared_atomic_file_t::from(destination, "new", 1024,
        [&](const std::filesystem::path& path) -> wormedit::atomic_file_save_outcome_t {
            temporary = path;
            check_unpublished(destination, path);
            return {};
        });
    REQUIRE(prepared);
    check_publication(*prepared, destination, temporary);
}

TEST_CASE("Prepared atomic files clean up rejection cancellation and abandoned results", "[unit][atomic-file]") {
    auto directory = wormedit::test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto destination = directory->path() / "preview.ogg";
    std::filesystem::path temporary;
    std::stop_source stop;
    bool reject{}, cancel{};
    SECTION("reject") { reject = true; }
    SECTION("cancel") { cancel = true; }
    SECTION("abandon") {}
    {
        auto prepared = wormedit::prepared_atomic_file_t::from(destination, "new", 1024,
            [&](const std::filesystem::path& path) -> wormedit::atomic_file_save_outcome_t {
                temporary = path;
                if (cancel) stop.request_stop();
                if (reject) return std::unexpected(std::string{"Invalid encoded file"});
                return {};
            }, stop.get_token());
        CHECK(prepared.has_value() == (!reject && !cancel));
        CHECK_FALSE(std::filesystem::exists(destination));
    }
    check_cleanup(directory->path(), temporary);
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
namespace {
void publish_buffered_export(const std::filesystem::path& link, const std::filesystem::path& target) {
    auto prepared = wormedit::prepared_atomic_file_t::from(link, "new", 1024);
    REQUIRE(prepared);
    CHECK_FALSE(prepared->publish(false));
    CHECK(read_text(target) == "old");
    REQUIRE(prepared->publish());
}

void publish_streamed_export(const std::filesystem::path& link) {
    auto prepared = wormedit::prepared_atomic_file_t::from_writer(link,
        [](const auto& temporary) -> wormedit::atomic_file_save_outcome_t {
            std::ofstream{temporary} << "new";
            return {};
        });
    REQUIRE(prepared);
    REQUIRE(prepared->publish());
}

void check_export_link(const std::filesystem::path& link, const std::filesystem::path& target,
                       std::filesystem::perms mode) {
    CHECK(std::filesystem::is_symlink(link));
    CHECK(read_text(target) == "new");
    CHECK(std::filesystem::status(target).permissions() == mode);
}

void check_automatic_write(const std::filesystem::path& link, const std::filesystem::path& target) {
    REQUIRE(wormedit::create_file_atomic(link, "private", 1024));
    CHECK(read_text(target) == "new");
    CHECK(read_text(link) == "private");
}
} // namespace

TEST_CASE("Prepared exports preserve a relative link and its target mode", "[unit][atomic-file]") {
    namespace fs = std::filesystem;
    using namespace wormedit;
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto folder = directory->path() / "exports";
    fs::create_directory(folder);
    const auto target = folder / "song.ogg";
    const auto link = directory->path() / "alias.ogg";
    REQUIRE(create_file_atomic(target, "old", 1024));
    const auto mode = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read;
    fs::permissions(target, mode);
    fs::create_symlink("exports/song.ogg", link);
    SECTION("buffered") { publish_buffered_export(link, target); }
    SECTION("streaming") { publish_streamed_export(link); }
    check_export_link(link, target, mode);
    check_automatic_write(link, target);
}
#endif
