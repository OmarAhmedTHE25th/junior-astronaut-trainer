#include "jamt/pg_sink.hpp"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <pthread.h>
#include <sched.h>
#include <vector>

#if JAMT_HAS_LIBPQ
  #include <libpq-fe.h>
#endif

namespace jamt {

namespace {

void pin_core_linux(int core_id) noexcept {
#ifdef __linux__
    if (core_id < 0) return;
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(static_cast<std::size_t>(core_id), &cpuset);
    (void)::pthread_setaffinity_np(::pthread_self(), sizeof(cpu_set_t), &cpuset);
#else
    (void)core_id;
#endif
}

} // namespace

PgColdSink::PgColdSink(std::string conn_str,
                       std::string fallback_spool_path,
                       std::size_t max_queue_size)
    : conn_str_(std::move(conn_str)),
      fallback_spool_path_(std::move(fallback_spool_path)),
      max_queue_size_(max_queue_size) {}

PgColdSink::~PgColdSink() {
    stop();
}

void PgColdSink::start(int pin_core) {
    if (running_.exchange(true)) return;
    worker_ = std::thread(&PgColdSink::worker_loop, this, pin_core);
}

void PgColdSink::stop() {
    if (!running_.exchange(false)) return;
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool PgColdSink::enqueue(ColdSyncEvent ev) {
    std::lock_guard<std::mutex> lk(mu_);
    if (queue_.size() >= max_queue_size_) {
        return false;
    }
    queue_.push_back(std::move(ev));
    queue_depth_.store(static_cast<uint32_t>(queue_.size()), std::memory_order_relaxed);
    cv_.notify_one();
    return true;
}

void PgColdSink::worker_loop(int pin_core) {
    pin_core_linux(pin_core);

    std::vector<ColdSyncEvent> batch;
    batch.reserve(64);

    while (running_.load(std::memory_order_acquire) || !queue_.empty()) {
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait_for(lk, std::chrono::milliseconds(200), [&]() {
                return !queue_.empty() || !running_.load(std::memory_order_acquire);
            });
            while (!queue_.empty() && batch.size() < 64U) {
                batch.push_back(std::move(queue_.front()));
                queue_.pop_front();
            }
            queue_depth_.store(static_cast<uint32_t>(queue_.size()), std::memory_order_relaxed);
        }

        if (!batch.empty()) {
            flush_batch(batch);
            flushed_count_.fetch_add(batch.size(), std::memory_order_relaxed);
            batch.clear();
        }
    }
}

void PgColdSink::flush_batch(const std::vector<ColdSyncEvent>& batch) {
#if JAMT_HAS_LIBPQ
    if (!conn_str_.empty()) {
        PGconn* conn = ::PQconnectdb(conn_str_.c_str());
        if (conn && ::PQstatus(conn) == CONNECTION_OK) {
            if (::PQenterPipelineMode(conn) == 1) {
                for (const auto& ev : batch) {
                    if (ev.kind == ColdSyncKind::WalletCompaction) {
                        const std::string bal = std::to_string(ev.value_a);
                        const char* params[2] = {ev.player_id.c_str(), bal.c_str()};
                        (void)::PQsendQueryParams(
                            conn,
                            "INSERT INTO player_wallets (player_id, credits_balance, updated_at) "
                            "VALUES ($1, $2::int, NOW()) "
                            "ON CONFLICT (player_id) DO UPDATE SET credits_balance = EXCLUDED.credits_balance, updated_at = NOW()",
                            2, nullptr, params, nullptr, nullptr, 0);
                    } else if (ev.kind == ColdSyncKind::LeaderboardEntry) {
                        const std::string sc  = std::to_string(ev.value_a);
                        const std::string sol = std::to_string(ev.value_b);
                        const char* params[3] = {ev.callsign.c_str(), sc.c_str(), sol.c_str()};
                        (void)::PQsendQueryParams(
                            conn,
                            "INSERT INTO leaderboard_entries (callsign, score, sols_survived) "
                            "VALUES ($1, $2::int, $3::int)",
                            3, nullptr, params, nullptr, nullptr, 0);
                    }
                }
                (void)::PQpipelineSync(conn);
                while (PGresult* res = ::PQgetResult(conn)) {
                    ::PQclear(res);
                }
                (void)::PQexitPipelineMode(conn);
            }
            ::PQfinish(conn);
            return;
        }
        if (conn) ::PQfinish(conn);
    }
#endif

    // Local NDJSON cold-storage spool fallback when libpq or DATABASE_URL is absent
    std::ofstream ofs(fallback_spool_path_, std::ios::app);
    if (!ofs.is_open()) return;
    for (const auto& ev : batch) {
        ofs << "{\"kind\":" << static_cast<int>(ev.kind)
            << ",\"playerId\":\"" << ev.player_id
            << "\",\"callsign\":\"" << ev.callsign
            << "\",\"a\":" << ev.value_a
            << ",\"b\":" << ev.value_b
            << ",\"c\":" << ev.value_c << "}\n";
    }
}

} // namespace jamt
