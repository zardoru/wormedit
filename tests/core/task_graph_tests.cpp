#include <wormedit/core/task_graph.h>

#include <catch2/catch_test_macros.hpp>
#include <source_location>

#include <atomic>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>

using namespace wormedit;

namespace {

void check_task_graph(bool value, std::source_location where = std::source_location::current()) {
    INFO("check at line " << where.line()); CHECK(value);
}
void require_task_graph(bool value, std::source_location where = std::source_location::current()) {
    INFO("check at line " << where.line()); REQUIRE(value);
}

auto was_cancelled(const task_graph_handle_t& handle, task_id_t task) -> bool {
    const auto outcome = handle.outcome(task);
    return outcome && !*outcome && outcome->error().cause.code == failure_code_t::cancelled;
}

} // namespace

TEST_CASE("task cancellation completes running and queued siblings",
          "[unit][core][task-graph]") {
    task_scheduler_t scheduler(1, 8);
    task_graph_t cancellable_graph(2);
    std::atomic_bool started{};
    const auto running =
        cancellable_graph.create_task([&](std::stop_token stop) {
            started.store(true, std::memory_order_release);
            while (!stop.stop_requested()) {
                std::this_thread::yield();
            }
            return task_outcome_t{};
        });
    require_task_graph(running.has_value());
    std::atomic_bool waiting_ran{};
    const auto waiting = cancellable_graph.create_task(
        [&](std::stop_token) {
            waiting_ran = true;
            return task_outcome_t{};
        });
    require_task_graph(waiting.has_value());
    auto cancelled = scheduler.begin(std::move(cancellable_graph));
    require_task_graph(cancelled.has_value());
    while (!started.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    cancelled.value().cancel();
    require_task_graph(cancelled->wait());
    CHECK(was_cancelled(*cancelled, *running));
    CHECK(was_cancelled(*cancelled, *waiting));
    CHECK_FALSE(waiting_ran.load());
}

TEST_CASE("task scheduler rejects graphs beyond its outstanding capacity",
          "[unit][core][task-graph]") {
    task_scheduler_t scheduler(2, 1);
    task_graph_t oversized(2);
    REQUIRE(oversized.create_task([](std::stop_token) {
        return task_outcome_t{};
    }));
    REQUIRE(oversized.create_task([](std::stop_token) {
        return task_outcome_t{};
    }));

    const auto rejected = scheduler.begin(std::move(oversized));
    CHECK_FALSE(rejected);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().code == failure_code_t::capacity_exceeded);
    CHECK(scheduler.outstanding_tasks() == 0);

    task_scheduler_t one_slot_scheduler(1, 1);
    task_graph_t active_graph(1);
    std::atomic_bool started{};
    const auto active_task =
        active_graph.create_task([&](std::stop_token stop) {
            started.store(true, std::memory_order_release);
            while (!stop.stop_requested()) {
                std::this_thread::yield();
            }
            return task_outcome_t{};
        });
    REQUIRE(active_task);
    auto active = one_slot_scheduler.begin(std::move(active_graph));
    REQUIRE(active);
    while (!started.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }
    task_graph_t second_graph(1);
    REQUIRE(second_graph.create_task([](std::stop_token) {
        return task_outcome_t{};
    }));
    const auto second = one_slot_scheduler.begin(std::move(second_graph));
    CHECK_FALSE(second);
    REQUIRE_FALSE(second);
    CHECK(second.error().code == failure_code_t::capacity_exceeded);
    active.value().cancel();
    REQUIRE(active.value().wait());
}

TEST_CASE("task callback exceptions become typed task errors", "[unit][core][task-graph]") {
    task_scheduler_t scheduler(1, 2);
    task_graph_t graph(1);
    const auto task =
        graph.create_task([](std::stop_token) -> task_outcome_t {
            throw std::runtime_error("unexpected decode error");
        });
    REQUIRE(task);
    const auto submitted = scheduler.begin(std::move(graph));
    REQUIRE(submitted);
    REQUIRE(submitted.value().wait());
    const auto result = submitted.value().outcome(*task);
    REQUIRE(result.has_value());
    REQUIRE_FALSE(result->has_value());
    CHECK(result->error().cause.code == failure_code_t::task_threw);
    CHECK(result->error().cause.message == "unexpected decode error");
}

TEST_CASE("scheduler shutdown requests cancellation and completes waiting graph handles",
          "[unit][core][task-graph]") {
    task_scheduler_t scheduler(1, 4);
    task_graph_t graph(2);
    std::atomic_bool started{};
    const auto active =
        graph.create_task([&](std::stop_token stop) {
            started.store(true, std::memory_order_release);
            while (!stop.stop_requested()) {
                std::this_thread::yield();
            }
            return task_outcome_t{};
        });
    REQUIRE(active);
    const auto blocked =
        graph.create_task([](std::stop_token) {
            return task_outcome_t{};
        });
    REQUIRE(blocked);
    auto submitted = scheduler.begin(std::move(graph));
    REQUIRE(submitted);
    while (!started.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    scheduler.shutdown();
    REQUIRE(submitted.value().wait());
    CHECK(submitted.value().outcome(*active)->error().cause.code == failure_code_t::scheduler_stopped);
    CHECK(submitted.value().outcome(*blocked)->error().cause.code == failure_code_t::scheduler_stopped);
    CHECK(scheduler.outstanding_tasks() == 0);
}

TEST_CASE("task scheduler worker count is clamped to leave two hardware threads free",
          "[core][task-graph]") {
    CHECK(clamp_worker_count(8, 8) == 6);
    CHECK(clamp_worker_count(2, 8) == 2);
    CHECK(clamp_worker_count(4, 2) == 1);
    CHECK(clamp_worker_count(4, 1) == 1);
    CHECK(clamp_worker_count(0, 8) == 1);
    CHECK(clamp_worker_count(3, 0) == 3);
}

TEST_CASE("task scheduler runs the worker start hook once per worker and survives a throwing hook",
          "[core][task-graph]") {
    std::atomic<int> started{0};
    {
        task_scheduler_t scheduler(1, 2, {.on_worker_start = [&] { ++started; }});
        CHECK(scheduler.worker_count() == 1);
    }
    CHECK(started.load() == 1);

    task_scheduler_t throwing(1, 2,
                              {.on_worker_start = [] { throw std::runtime_error("denied"); }});
    task_graph_t graph(1);
    const auto added = graph.create_task([](std::stop_token) {
        return task_value_t::from(std::make_shared<const int>(7));
    });
    REQUIRE(added);
    auto submitted = throwing.begin(std::move(graph));
    REQUIRE(submitted);
    REQUIRE(submitted.value().wait());
    CHECK(*task_value_cast<int>(*submitted.value().outcome(*added)) == 7);
}

TEST_CASE("task scheduler signals every terminal task and survives a throwing signal",
          "[core][task-graph]") {
    std::atomic<int> terminal{0};
    task_scheduler_t scheduler(1, 4, {.on_task_terminal = [&] { ++terminal; }});
    task_graph_t graph(2);
    const auto first = graph.create_task([](std::stop_token) {
        return task_value_t::from(std::make_shared<const int>(1));
    });
    require_task_graph(static_cast<bool>(first));
    const auto second = graph.create_task([](std::stop_token) {
        return task_value_t::from(std::make_shared<const int>(2));
    });
    require_task_graph(static_cast<bool>(second));
    auto submitted = scheduler.begin(std::move(graph));
    require_task_graph(static_cast<bool>(submitted));
    require_task_graph(submitted.value().wait());
    check_task_graph(terminal.load() == 2);

    task_scheduler_t throwing(1, 2, {.on_task_terminal = [] { throw std::runtime_error("denied"); }});
    task_graph_t other(1);
    const auto added = other.create_task([](std::stop_token) {
        return task_value_t::from(std::make_shared<const int>(9));
    });
    require_task_graph(static_cast<bool>(added));
    auto handle = throwing.begin(std::move(other));
    require_task_graph(static_cast<bool>(handle));
    require_task_graph(handle.value().wait());
    check_task_graph(*task_value_cast<int>(*handle.value().outcome(*added)) == 9);
}

TEST_CASE("task outcomes retain failure payloads through callbacks",
          "[unit][core][task-graph][result]") {
    const auto value = std::make_shared<const int>(91);
    task_graph_t graph{1};
    const auto task = graph.create_task([value](std::stop_token) {
        return task_outcome_t{std::unexpect, task_failure_t::from(
            failure_code_t::task_failed, "failed with payload", task_value_t::from(value))};
    });
    REQUIRE(task.has_value());
    task_scheduler_t scheduler{1, 1};
    const auto submitted = scheduler.begin(std::move(graph));
    REQUIRE(submitted.has_value());
    REQUIRE(submitted->wait());
    const auto result = submitted->outcome(*task);
    REQUIRE(result.has_value());
    REQUIRE_FALSE(result->has_value());
    CHECK(result->error().payload.as<int>() == value);
}

TEST_CASE("task casts check payload types and reject failed outcomes",
          "[unit][core][task-graph][result]") {
    const auto value = std::make_shared<const int>(42);
    task_outcome_t result = task_value_t::from(value);
    CHECK(task_value_cast<int>(result) == value);
    CHECK_FALSE(task_value_cast<double>(result));
    const task_outcome_t failed = std::unexpected(task_failure_t::from(
        failure_code_t::task_failed, "failed with payload", task_value_t::from(value)));
    CHECK_FALSE(task_value_cast<int>(failed));
    CHECK(failed.error().payload.as<int>() == value);
}
