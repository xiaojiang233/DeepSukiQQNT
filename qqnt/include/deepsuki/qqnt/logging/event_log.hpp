#pragma once

#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string_view>

namespace deepsuki::qqnt::logging {

// In-memory, bounded event history. Callers must supply sanitized messages.
class EventLog {
public:
    explicit EventLog(std::size_t capacity = 1000) : capacity_(capacity) {}

    void append(std::string_view level, std::string_view message, std::string_view category = "session") {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        std::lock_guard lock(mutex_);
        ++sequence_;
        if (capacity_ == 0) { ++dropped_; return; }
        if (items_.size() >= capacity_) { items_.pop_front(); ++dropped_; }
        items_.push_back({{"time", ms / 1000}, {"time_ms", ms}, {"sequence", sequence_},
                          {"level", level}, {"source", "qqnt"}, {"category", category}, {"message", message}});
    }

    nlohmann::json snapshot() const {
        std::lock_guard lock(mutex_);
        return {{"items", items_}, {"capacity", capacity_}, {"dropped", dropped_}};
    }

private:
    std::size_t capacity_;
    mutable std::mutex mutex_;
    std::deque<nlohmann::json> items_;
    std::uint64_t sequence_{0};
    std::uint64_t dropped_{0};
};

}  // namespace deepsuki::qqnt::logging
