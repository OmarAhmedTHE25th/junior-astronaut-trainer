#include "jamt/donki_chaos.hpp"
#include "jamt/epoll_reactor.hpp"
#include "jamt/flight_recorder.hpp"
#include "jamt/pg_sink.hpp"
#include "jamt/protocol.hpp"
#include "jamt/soa_world.hpp"
#include "jamt/spsc_ring.hpp"
#include "jamt/uart_bridge.hpp"
#include "jamt/wal_ledger.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <pthread.h>
#include <sched.h>
#include <string>
#include <thread>
#include <vector>

namespace {

std::atomic<bool> g_shutdown{false};

void handle_signal(int) noexcept {
    g_shutdown.store(true, std::memory_order_release);
}

void pin_current_thread(int core_id) noexcept {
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

inline uint64_t monotonic_raw_ns() noexcept {
    struct timespec ts {};
#ifdef CLOCK_MONOTONIC_RAW
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL + static_cast<uint64_t>(ts.tv_nsec);
}

uint32_t pct_u32(std::vector<uint64_t>& samples, double p) noexcept {
    if (samples.empty()) return 0;
    std::sort(samples.begin(), samples.end());
    const std::size_t idx = std::min(
        samples.size() - 1U,
        static_cast<std::size_t>(p * static_cast<double>(samples.size() - 1U)));
    return static_cast<uint32_t>(std::min<uint64_t>(samples[idx], 0xFFFFFFFFULL));
}

} // namespace

int main(int argc, char** argv) {
    uint16_t    port           = 8080;
    std::size_t astronauts     = 1000;
    std::size_t br_lobbies     = 16;
    uint32_t    tick_hz        = 20;
    uint8_t     initial_storm  = 3; // Default G3 to showcase SEU CRC32C NACK recovery
    std::string data_dir       = "/tmp/jamt_data";
    std::string donki_fallback = "../src/data/donki-events.json";
    std::string uart_dev       = "/dev/ttyACM0";

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = static_cast<uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--astronauts") == 0 && i + 1 < argc) {
            astronauts = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--hz") == 0 && i + 1 < argc) {
            tick_hz = static_cast<uint32_t>(std::max(1, std::atoi(argv[++i])));
        } else if (std::strcmp(argv[i], "--storm") == 0 && i + 1 < argc) {
            initial_storm = static_cast<uint8_t>(std::clamp(std::atoi(argv[++i]), 0, 5));
        } else if (std::strcmp(argv[i], "--data-dir") == 0 && i + 1 < argc) {
            data_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--donki-fallback") == 0 && i + 1 < argc) {
            donki_fallback = argv[++i];
        } else if (std::strcmp(argv[i], "--uart") == 0 && i + 1 < argc) {
            uart_dev = argv[++i];
        }
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);
    std::signal(SIGPIPE, SIG_IGN);

    // Ensure data directory exists
    std::error_code ec;
    std::filesystem::create_directories(data_dir, ec);

    // 1. Deterministic SoA World
    jamt::SoAWorld world(astronauts, 0x4A414D54U);
    world.init_astronauts(astronauts, br_lobbies);

    // 2. mmap 64 MB Flight Recorder
    jamt::FlightRecorder recorder(data_dir + "/flight_recorder.daq");
    if (!recorder.open()) {
        std::fprintf(stderr, "[jamt-engine] ERROR: failed to open mmap flight recorder\n");
        return 1;
    }

    // 3. Crash-Safe Galactic Marketplace WAL
    jamt::WalLedger wal(data_dir + "/marketplace.wal");
    if (!wal.open_and_recover()) {
        std::fprintf(stderr, "[jamt-engine] ERROR: failed to open/recover marketplace WAL\n");
        return 1;
    }
    if (wal.last_lsn() == 0ULL) {
        wal.credit_wallet(1001, 2500, true);
        wal.seed_inventory(1002, 7, 10, true);
    }

    // 4. Asynchronous Neon PostgreSQL Cold Sink (Core 3)
    const char* env_db = std::getenv("DATABASE_URL");
    jamt::PgColdSink pg_sink(env_db ? env_db : "", data_dir + "/pg_cold_spool.ndjson");
    pg_sink.start(3);

    // 5. NASA DONKI Geomagnetic Chaos Engine
    jamt::DonkiChaosEngine chaos(donki_fallback);
    chaos.set_storm_level(initial_storm);
    chaos.start(world);

    // 6. Optional TM4C123G Tiva-C UART Life-Support Bridge
    jamt::UartBridge uart(uart_dev);
    const bool uart_ok = uart.start(world, 0);

    // 7. Edge-Triggered Linux epoll Binary WebSocket Reactor (Core 0)
    jamt::EpollReactor reactor(
        port,
        world,
        chaos,
        [&recorder](uint64_t target_tick, jamt::AstronautTelemetryFrame& out) {
            return recorder.seek_tick(target_tick, out);
        });

    if (!reactor.start(0)) {
        std::fprintf(stderr, "[jamt-engine] ERROR: failed to bind epoll reactor on port %u\n", port);
        return 1;
    }

    std::printf("[jamt-engine] ONLINE ws://0.0.0.0:%u | astronauts=%zu | hz=%u | storm=G%u | uart=%s\n",
                reactor.bound_port(), astronauts, tick_hz, initial_storm,
                uart_ok ? "CONNECTED" : "OFFLINE");
    std::fflush(stdout);

    // 8. Dedicated Core 2 Storage & WAL Flusher Thread (decoupled via lock-free SPSC ring)
    jamt::SpscRingBuffer<jamt::AstronautTelemetryFrame, 8192> recorder_ring;
    std::atomic<bool> flusher_running{true};
    std::thread storage_flusher([&]() {
        pin_current_thread(2);
        jamt::AstronautTelemetryFrame rec_frame{};
        uint64_t appended = 0;
        while (flusher_running.load(std::memory_order_acquire) || !recorder_ring.empty_approx()) {
            bool did_work = false;
            while (recorder_ring.try_pop(rec_frame)) {
                (void)recorder.append(rec_frame);
                ++appended;
                did_work = true;
                if ((appended % 10ULL) == 0ULL) {
                    recorder.sync(true);
                }
            }
            (void)wal.flush_wal();
            if (!did_work) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        recorder.sync(false);
        (void)wal.flush_wal();
    });

    // 9. Simulation Tick Loop (Explicitly pinned to Core 1)
    pin_current_thread(1);
    const auto tick_period = std::chrono::microseconds(1'000'000U / tick_hz);
    std::vector<uint64_t> latency_window;
    latency_window.reserve(256);
    uint32_t frame_seq = 0;

    while (!g_shutdown.load(std::memory_order_acquire)) {
        const auto loop_start = std::chrono::steady_clock::now();
        const uint64_t t0 = monotonic_raw_ns();

        world.step_tick(t0);
        auto frame = world.snapshot_frame(0, t0, ++frame_seq);
        (void)recorder_ring.try_push(frame);
        reactor.broadcast_telemetry(frame);

        if (uart.is_connected()) {
            const uint8_t o2_pct = static_cast<uint8_t>(std::clamp(jamt::q32_to_int_round(world.oxygen[0]), 0, 100));
            (void)uart.push_vitals(o2_pct, chaos.storm_level());
        }

        const uint64_t t1 = monotonic_raw_ns();
        latency_window.push_back(t1 - t0);

        // Broadcast live EngineMetrics every 10 ticks (0.5s at 20 Hz)
        if ((frame_seq % 10U) == 0U) {
            auto copy_win = latency_window;
            jamt::EngineMetricsPayload metrics{};
            metrics.tick                = world.tick();
            metrics.p50_tick_ns         = pct_u32(copy_win, 0.50);
            metrics.p99_tick_ns         = pct_u32(copy_win, 0.99);
            metrics.p999_tick_ns        = pct_u32(copy_win, 0.999);
            metrics.cmd_ring_depth      = static_cast<uint32_t>(world.cmd_ring.size_approx());
            metrics.cmd_ring_capacity   = static_cast<uint32_t>(world.cmd_ring.capacity());
            metrics.active_astronauts   = static_cast<uint32_t>(world.size());
            metrics.mmap_write_offset   = recorder.write_offset_bytes();
            metrics.wal_fdatasync_us    = wal.last_fdatasync_us();
            metrics.seu_flips_injected  = chaos.seu_flips_injected();
            metrics.seu_nacks_recovered = reactor.seu_nacks_recovered();
            metrics.pg_queue_depth      = pg_sink.queue_depth();
            metrics.donki_storm_level   = chaos.storm_level();
            metrics.uart_connected      = uart.is_connected() ? 1U : 0U;
            metrics.connected_clients   = reactor.connected_clients();
            jamt::seal_metrics(metrics);
            reactor.broadcast_metrics(metrics);

            if (latency_window.size() >= 256U) {
                latency_window.clear();
            }
        }

        const auto elapsed = std::chrono::steady_clock::now() - loop_start;
        if (elapsed < tick_period) {
            std::this_thread::sleep_for(tick_period - elapsed);
        }
    }

    std::printf("[jamt-engine] Shutting down cleanly...\n");
    flusher_running.store(false, std::memory_order_release);
    if (storage_flusher.joinable()) {
        storage_flusher.join();
    }
    reactor.stop();
    uart.stop();
    chaos.stop();
    pg_sink.stop();
    wal.close();
    recorder.close();
    return 0;
}
