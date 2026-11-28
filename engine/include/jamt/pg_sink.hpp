#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace jamt {

// ============================================================================
// Asynchronous Neon PostgreSQL Cold-Storage Sink (Core 3)
// Bounded MPSC queue draining settled match scores, compacted wallet balances,
// and marketplace trades into Neon PostgreSQL via libpq pipelined queries
// (or a local cold-spool file when built without libpq / DATABASE_URL).
// ============================================================================
enum class ColdSyncKind : uint8_t {
    LeaderboardEntry  = 1,
    WalletCompaction  = 2,
    MarketTransaction = 3,
};

struct ColdSyncEvent {
    ColdSyncKind kind = ColdSyncKind::LeaderboardEntry;
    std::string  player_id;
    std::string  callsign;
    std::string  item_slug;
    int64_t      value_a = 0; // score or credits_balance or total_price
    int64_t      value_b = 0; // sols_survived or quantity
    int64_t      value_c = 0; // tax_paid
};

class PgColdSink {
public:
    explicit PgColdSink(std::string conn_str = "",
                        std::string fallback_spool_path = "/tmp/jamt_cold_spool.ndjson",
                        std::size_t max_queue_size = 4096);
    ~PgColdSink();

    void start(int pin_core = 3);
    void stop();

    // Thread-safe bounded MPSC enqueue (returns false if queue is full)
    bool enqueue(ColdSyncEvent ev);

    [[nodiscard]] uint32_t queue_depth() const noexcept {
        return queue_depth_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] uint64_t flushed_count() const noexcept {
        return flushed_count_.load(std::memory_order_relaxed);
    }

private:
    void worker_loop(int pin_core);
    void flush_batch(const std::vector<ColdSyncEvent>& batch);

    std::string conn_str_;
    std::string fallback_spool_path_;
    std::size_t max_queue_size_;

    std::atomic<bool>     running_{false};
    std::atomic<uint32_t> queue_depth_{0};
    std::atomic<uint64_t> flushed_count_{0};

    std::mutex                mu_;
    std::condition_variable   cv_;
    std::deque<ColdSyncEvent> queue_;
    std::thread               worker_;
};

} // namespace jamt
