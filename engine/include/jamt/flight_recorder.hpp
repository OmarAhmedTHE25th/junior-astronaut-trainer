#pragma once

#include "jamt/protocol.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace jamt {

// ============================================================================
// TriggerDAQ-style mmap Binary Flight Recorder (64 MB sparse slab)
// Pre-allocates 64 MB segment via fallocate + mmap(MAP_SHARED).
// Appends 64-byte AstronautTelemetryFrame records and supports O(log N)
// binary-search SEEK_TICK replay directly over the mapped virtual address space.
// ============================================================================
class FlightRecorder {
public:
    static constexpr std::size_t kDefaultSlabBytes = 64ULL * 1024ULL * 1024ULL; // 64 MB

    explicit FlightRecorder(std::string path, std::size_t slab_bytes = kDefaultSlabBytes);
    ~FlightRecorder();

    FlightRecorder(const FlightRecorder&) = delete;
    FlightRecorder& operator=(const FlightRecorder&) = delete;

    bool open();
    void close();

    // Append a 64-byte cache-line frame to the mmap slab (lock-free single-writer)
    bool append(const AstronautTelemetryFrame& frame) noexcept;

    // O(log N) binary search over monotonic tick values in the mapped region
    bool seek_tick(uint64_t target_tick, AstronautTelemetryFrame& out) const noexcept;

    // Flush dirty pages asynchronously or synchronously
    void sync(bool async = true) noexcept;

    [[nodiscard]] std::size_t record_count() const noexcept {
        return record_count_.load(std::memory_order_acquire);
    }

    [[nodiscard]] uint64_t write_offset_bytes() const noexcept {
        return static_cast<uint64_t>(record_count_.load(std::memory_order_acquire)) *
               sizeof(AstronautTelemetryFrame);
    }

    [[nodiscard]] std::size_t max_records() const noexcept {
        return slab_bytes_ / sizeof(AstronautTelemetryFrame);
    }

    [[nodiscard]] bool is_open() const noexcept { return mapped_ != nullptr; }

private:
    std::string path_;
    std::size_t slab_bytes_;
    int         fd_ = -1;
    AstronautTelemetryFrame* mapped_ = nullptr;
    std::atomic<std::size_t> record_count_{0};
};

} // namespace jamt
