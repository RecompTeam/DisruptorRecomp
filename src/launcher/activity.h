#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace disruptor::launcher {

// The window's Activity box, written from any thread.
class Activity {
public:
    void add(std::string text) noexcept;
    std::vector<std::string> lines() const;
    std::uint64_t revision() const { return revision_.load(std::memory_order_relaxed); }

private:
    std::atomic_uint64_t revision_{};
    mutable std::mutex mutex_;
    std::vector<std::string> lines_;
};

} // namespace disruptor::launcher
