#include "sys/updates/update_checker.h"
#include "../support/temporary_directory.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <filesystem>

using namespace wormedit;
using namespace wormedit::sys;

namespace {
constexpr auto manifest = R"({"schema":1,"channels":{"stable":{"version":"1.0.0-rc5","url":"https://x.test/rc5"}}})";

struct fixture_t {
    task_scheduler_t scheduler{1, 1};
    notification_center_t center{[] { return notification_time_t{}; }};
    std::atomic<int> fetches{};
    std::string body{manifest};
    bool network_up{true};
    std::filesystem::path state_path;
    auto make(std::string current = "1.0.0-rc4") {
        return update_checker_t{scheduler, {.current_version = std::move(current),
            .manifest_url = "https://x.test/latest.json", .state_path = state_path,
            .fetch = [this](std::string_view, std::stop_token) -> result_t<std::string, std::string> {
                ++fetches;
                if (!network_up) return std::unexpected{"offline"};
                return body;
            },
            .notifications = notification_sink_t{center}}};
    }
    void check_fetch_count(int expected) const { CHECK(fetches == expected); }
};

void finish_attempt(update_checker_t& checker, bool manual, std::int64_t now) {
    REQUIRE(checker.start(manual, now));
    checker.wait();
}
} // namespace

TEST_CASE("an automatic check reports a newer version once", "[sys][updates]") {
    fixture_t fixture;
    auto checker = fixture.make();
    finish_attempt(checker, false, 1000);
    const auto status = checker.status();
    CHECK(status.phase == update_status_t::phase_t::available);
    CHECK(status.latest.version == "1.0.0-rc5");
    fixture.center.drain_inbox(notification_time_t{});
    CHECK(fixture.center.size() == 1);
}

TEST_CASE("an automatic check stays silent when offline or current; a manual one speaks", "[sys][updates]") {
    fixture_t fixture;
    fixture.network_up = false;
    auto checker = fixture.make();
    finish_attempt(checker, false, 1000);
    CHECK(checker.status().phase == update_status_t::phase_t::failed);
    fixture.center.drain_inbox(notification_time_t{});
    CHECK(fixture.center.size() == 0);
    finish_attempt(checker, true, 1001);
    fixture.center.drain_inbox(notification_time_t{});
    CHECK(fixture.center.size() == 1);
}

TEST_CASE("a nightly build is never offered an update", "[sys][updates]") {
    fixture_t fixture;
    auto checker = fixture.make("1.0.0-nightly.20261122.abcd1234");
    finish_attempt(checker, false, 1000);
    CHECK(checker.status().phase == update_status_t::phase_t::up_to_date);
    fixture.center.drain_inbox(notification_time_t{});
    CHECK(fixture.center.size() == 0);
}

TEST_CASE("a hostile manifest is rejected", "[sys][updates]") {
    fixture_t fixture;
    fixture.body = R"j({"schema":1,"channels":{"stable":{"version":"9.0.0","url":"javascript:alert(1)"}}})j";
    auto checker = fixture.make();
    finish_attempt(checker, false, 1000);
    CHECK(checker.status().phase == update_status_t::phase_t::failed);
}

TEST_CASE("a failed automatic attempt still counts against the daily limit", "[sys][updates]") {
    auto directory = wormedit::test::temporary_directory_t::from();
    REQUIRE(directory.has_value());
    fixture_t fixture;
    fixture.state_path = directory->path() / "update-check.txt";
    fixture.network_up = false;
    {
        auto first = fixture.make();
        finish_attempt(first, false, 1000);
        CHECK(first.status().phase == update_status_t::phase_t::failed);
    }
    fixture.check_fetch_count(1);
    {
        auto next_launch = fixture.make();
        finish_attempt(next_launch, false, 1000 + 3600);
        CHECK(next_launch.status().phase == update_status_t::phase_t::idle);
        fixture.check_fetch_count(1); // Same day: no new fetch.
        finish_attempt(next_launch, true, 1000 + 3600);
        fixture.check_fetch_count(2);
        finish_attempt(next_launch, false, 1000 + 24 * 3600 + 1);
        fixture.check_fetch_count(3);
    }
}

TEST_CASE("An update check holds its single flight until the application collects it", "[sys][updates]") {
    fixture_t fixture;
    auto checker = fixture.make();
    REQUIRE(checker.start(false, 1000));
    CHECK(checker.is_busy());
    CHECK_FALSE(checker.start(true, 1001));
    checker.wait();
    CHECK_FALSE(checker.is_busy());
    fixture.check_fetch_count(1);
    finish_attempt(checker, true, 1002);
    fixture.check_fetch_count(2);
}
