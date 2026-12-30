#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <future>
#include <system_error>
#include <thread>
#include <vector>

namespace wormedit {

#ifdef __EMSCRIPTEN__
// A synchronous codec call cannot wait for browser worker startup.
inline constexpr std::size_t maximum_codec_workers = 1;
#else
inline constexpr std::size_t maximum_codec_workers = 8;
#endif

// Runs task(0) through task(count - 1) on the calling thread and a few helpers, and returns once
// every call has finished, so tasks may borrow the caller's locals. An exception from a task is
// rethrown here. Use it to split one synchronous computation; work that leaves the UI thread
// belongs in async_job_t.
template<class Task>
void fork_join(std::size_t count, const Task& task, std::size_t maximum_workers = 8) {
    std::atomic_size_t next{};
    const auto work = [&] {
        for (auto index = next++; index < count; index = next++) task(index);
    };
    const auto workers = std::min({count, maximum_workers,
        std::max<std::size_t>(1, std::thread::hardware_concurrency())});
    std::vector<std::future<void>> others;
    try {
        for (std::size_t worker = 1; worker < workers; ++worker)
            others.push_back(std::async(std::launch::async, work));
    } catch (const std::system_error&) {
        // No more threads. Those that started share the work with this one.
    }
    work();
    for (auto& other : others) other.get();
}

} // namespace wormedit
