#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace jamt {

// ============================================================================
// ChronoRing-style Lock-Free SPSC Ring Buffer
// Cache-line isolated producer/consumer indices (alignas(64)) to prevent false
// sharing across pinned CPU cores. Power-of-two capacity for branchless masking.
// ============================================================================
template <typename T, std::size_t Capacity>
class SpscRingBuffer {
    static_assert((Capacity >= 2) && ((Capacity & (Capacity - 1)) == 0),
                  "SpscRingBuffer Capacity must be a power of two >= 2");
    static_assert(std::is_trivially_copyable_v<T>,
                  "SpscRingBuffer elements must be trivially copyable for wait-free copies");

public:
    static constexpr std::size_t kMask = Capacity - 1;

    SpscRingBuffer() noexcept = default;
    SpscRingBuffer(const SpscRingBuffer&) = delete;
    SpscRingBuffer& operator=(const SpscRingBuffer&) = delete;

    // Producer-only: push one element; returns false if full
    bool try_push(const T& item) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        const std::size_t next = (head + 1U) & kMask;
        if (next == cached_tail_) {
            cached_tail_ = tail_.load(std::memory_order_acquire);
            if (next == cached_tail_) {
                return false;
            }
        }
        buffer_[head] = item;
        head_.store(next, std::memory_order_release);
        return true;
    }

    // Consumer-only: pop one element; returns false if empty
    bool try_pop(T& out) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == cached_head_) {
            cached_head_ = head_.load(std::memory_order_acquire);
            if (tail == cached_head_) {
                return false;
            }
        }
        out = buffer_[tail];
        tail_.store((tail + 1U) & kMask, std::memory_order_release);
        return true;
    }

    // Approximate current occupancy (safe for telemetry monitoring)
    [[nodiscard]] std::size_t size_approx() const noexcept {
        const std::size_t h = head_.load(std::memory_order_acquire);
        const std::size_t t = tail_.load(std::memory_order_acquire);
        return (h - t) & kMask;
    }

    [[nodiscard]] static constexpr std::size_t capacity() noexcept {
        return Capacity - 1U;
    }

    [[nodiscard]] bool empty_approx() const noexcept {
        return size_approx() == 0U;
    }

private:
    alignas(64) std::atomic<std::size_t> head_{0};
    std::size_t cached_tail_{0};

    alignas(64) std::atomic<std::size_t> tail_{0};
    std::size_t cached_head_{0};

    alignas(64) std::array<T, Capacity> buffer_{};
};

} // namespace jamt
