#pragma once

#include <mutex>

namespace wormedit::audio {

// The caller serializes control operations separately. While a replacement
// transport is being prepared, render returns priming without using the old token.
class session_preparation_t {
  public:
    session_preparation_t(std::mutex& mutex, bool& preparing) : mutex_(mutex), preparing_(preparing) {
        const std::scoped_lock lock(mutex_);
        preparing_ = true;
    }
    ~session_preparation_t() {
        const std::scoped_lock lock(mutex_);
        preparing_ = false;
    }
    session_preparation_t(const session_preparation_t&) = delete;
    auto operator=(const session_preparation_t&) -> session_preparation_t& = delete;

  private:
    std::mutex& mutex_;
    bool& preparing_;
};

} // namespace wormedit::audio
