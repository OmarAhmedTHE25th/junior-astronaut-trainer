#include "jamt/protocol.hpp"
#include "jamt/soa_world.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>
#include <vector>

namespace {

inline uint64_t monotonic_raw_ns() noexcept {
    struct timespec ts {};
#ifdef CLOCK_MONOTONIC_RAW
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL + static_cast<uint64_t>(ts.tv_nsec);
}

uint64_t percentile_ns(const std::vector<uint64_t>& sorted, double p) noexcept {
    if (sorted.empty()) return 0;
    const std::size_t idx = std::min(
        sorted.size() - 1,
        static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1)));
    return sorted[idx];
}

} // namespace

int main(int argc, char** argv) {
    std::size_t num_astronauts = 10000;
    std::size_t num_ticks      = 2000;
    std::size_t br_lobbies     = 250; // 250 x 16 = 4,000 Battle Royale players + 6,000 Mars survival

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--astronauts") == 0 && i + 1 < argc) {
            num_astronauts = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--ticks") == 0 && i + 1 < argc) {
            num_ticks = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (std::strcmp(argv[i], "--lobbies") == 0 && i + 1 < argc) {
            br_lobbies = static_cast<std::size_t>(std::strtoull(argv[++i], nullptr, 10));
        }
    }

    jamt::SoAWorld world(num_astronauts, 0x4A414D54U);
    world.init_astronauts(num_astronauts, br_lobbies);

    std::atomic<bool> stop_producers{false};
    std::atomic<uint64_t> cmds_pushed{0};

    // Synthetic command producer thread feeding lock-free cmd_ring
    std::thread cmd_producer([&]() {
        jamt::Mulberry32 prng(0xC0FFEE42U);
        uint32_t seq = 0;
        while (!stop_producers.load(std::memory_order_relaxed)) {
            for (int b = 0; b < 64; ++b) {
                jamt::PlayerCommand cmd{};
                cmd.astronaut_id = prng.next_u32() % static_cast<uint32_t>(num_astronauts);
                const uint32_t r = prng.next_u32() % 10U;
                if (r < 7U) {
                    cmd.kind = jamt::PlayerCmdKind::PlayOpCard;
                    cmd.arg0 = static_cast<uint8_t>(prng.next_u32() % jamt::kOpCardCount);
                    cmd.arg1 = static_cast<uint8_t>(prng.next_u32() % 4U);
                    cmd.arg2 = static_cast<uint8_t>(prng.next_u32() & 0x07U);
                } else {
                    cmd.kind = jamt::PlayerCmdKind::MoveBRSector;
                    cmd.arg0 = static_cast<uint8_t>(prng.next_u32() % jamt::kBRGridSize);
                    cmd.arg1 = static_cast<uint8_t>(prng.next_u32() % jamt::kBRGridSize);
                }
                cmd.seq = ++seq;
                if (world.cmd_ring.try_push(cmd)) {
                    cmds_pushed.fetch_add(1, std::memory_order_relaxed);
                }
            }
            std::this_thread::yield();
        }
    });

    // Synthetic DONKI hazard thread feeding lock-free hazard_ring
    std::thread hazard_producer([&]() {
        uint8_t level = 0;
        while (!stop_producers.load(std::memory_order_relaxed)) {
            jamt::DonkiHazardUpdate hz{};
            hz.timestamp_ns   = monotonic_raw_ns();
            hz.storm_level    = level;
            hz.flare_intensity = static_cast<uint8_t>(level * 2U);
            hz.rad_damage_q16 = static_cast<uint32_t>((1U << 16U) + (level << 14U));
            world.hazard_ring.try_push(hz);
            level = static_cast<uint8_t>((level + 1U) % 6U);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    });

    // Warm-up 100 ticks
    for (std::size_t t = 0; t < 100; ++t) {
        world.step_tick(monotonic_raw_ns());
    }

    std::vector<uint64_t> latencies_ns;
    latencies_ns.reserve(num_ticks);

    const uint64_t bench_start = monotonic_raw_ns();
    for (std::size_t t = 0; t < num_ticks; ++t) {
        const uint64_t t0 = monotonic_raw_ns();
        world.step_tick(t0);
        // Also seal a representative telemetry frame to exercise hardware CRC32C on the hot path
        auto frame = world.snapshot_frame(static_cast<uint32_t>(t % num_astronauts), t0, static_cast<uint32_t>(t));
        volatile uint32_t crc_sink = frame.crc32c;
        (void)crc_sink;
        const uint64_t t1 = monotonic_raw_ns();
        latencies_ns.push_back(t1 - t0);
    }
    const uint64_t bench_end = monotonic_raw_ns();

    stop_producers.store(true, std::memory_order_relaxed);
    cmd_producer.join();
    hazard_producer.join();

    std::sort(latencies_ns.begin(), latencies_ns.end());
    const uint64_t p50  = percentile_ns(latencies_ns, 0.50);
    const uint64_t p99  = percentile_ns(latencies_ns, 0.99);
    const uint64_t p999 = percentile_ns(latencies_ns, 0.999);
    const uint64_t max_ns = latencies_ns.back();
    const double total_sec = static_cast<double>(bench_end - bench_start) / 1e9;
    const double ticks_per_sec = static_cast<double>(num_ticks) / total_sec;

    std::printf("================================================================\n");
    std::printf("  JAMT-BENCH | Deterministic C++20 SoA Load Generator\n");
    std::printf("================================================================\n");
    std::printf("  Astronauts      : %zu (%zu BR lobbies x 16 + %zu Mars runs)\n",
                num_astronauts, br_lobbies,
                num_astronauts > br_lobbies * 16 ? num_astronauts - br_lobbies * 16 : 0);
    std::printf("  Measured Ticks  : %zu\n", num_ticks);
    std::printf("  Commands Pushed : %llu (lock-free SPSC cmd_ring)\n",
                static_cast<unsigned long long>(cmds_pushed.load()));
    std::printf("  Throughput      : %.1f ticks/sec (%.2f M astronaut-ticks/sec)\n",
                ticks_per_sec, (ticks_per_sec * static_cast<double>(num_astronauts)) / 1e6);
    std::printf("----------------------------------------------------------------\n");
    std::printf("  p50   tick latency : %7.2f us (%llu ns)\n", static_cast<double>(p50) / 1e3, static_cast<unsigned long long>(p50));
    std::printf("  p99   tick latency : %7.2f us (%llu ns)\n", static_cast<double>(p99) / 1e3, static_cast<unsigned long long>(p99));
    std::printf("  p99.9 tick latency : %7.2f us (%llu ns)\n", static_cast<double>(p999) / 1e3, static_cast<unsigned long long>(p999));
    std::printf("  max   tick latency : %7.2f us (%llu ns)\n", static_cast<double>(max_ns) / 1e3, static_cast<unsigned long long>(max_ns));
    std::printf("  M1 Gate (<1000 us) : %s\n", (p99 < 1'000'000ULL) ? "PASS" : "FAIL");
    std::printf("================================================================\n");

    return (p99 < 1'000'000ULL) ? 0 : 1;
}
