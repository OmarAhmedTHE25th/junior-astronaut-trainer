#pragma once

#include "jamt/protocol.hpp"
#include "jamt/soa_world.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace jamt {

// ============================================================================
// Live NASA DONKI Ingestion & Geomagnetic SEU Bit-Flip Chaos Engine
// Maps NOAA geomagnetic storm severity (G1..G5) to real fault injection:
//   G1-G2: Stochastic packet delay/jitter (15..40 ms)
//   G3-G4: Single-Event Upset (SEU) 1-bit flip inside outbound telemetry frames
//          (forces frontend CRC32C mismatch detection & NACK retransmission)
//   G5   : Tick-budget throttling & telemetry channel shedding
// ============================================================================
struct ChaosDecision {
    uint32_t delay_ms       = 0;
    bool     inject_seu_bit = false;
    bool     shed_channel   = false;
    uint8_t  flipped_byte   = 0;
    uint8_t  flipped_bit    = 0;
};

class DonkiChaosEngine {
public:
    explicit DonkiChaosEngine(std::string fallback_json_path = "../src/data/donki-events.json",
                              std::string nasa_api_key = "DEMO_KEY");
    ~DonkiChaosEngine();

    void start(SoAWorld& world);
    void stop();

    // Override geomagnetic storm level directly (useful for chaos tests / G4 simulation)
    void set_storm_level(uint8_t level) noexcept { storm_level_.store(level, std::memory_order_release); }
    [[nodiscard]] uint8_t storm_level() const noexcept { return storm_level_.load(std::memory_order_acquire); }

    // Evaluate fault injection for an outbound telemetry frame
    ChaosDecision evaluate_fault(uint32_t seq) noexcept;

    // Apply a deterministic single-bit flip inside the payload region [0..56) so CRC32C fails
    static void apply_seu_bit_flip(AstronautTelemetryFrame& frame, uint8_t byte_idx, uint8_t bit_idx) noexcept;

    [[nodiscard]] uint32_t seu_flips_injected() const noexcept {
        return seu_flips_injected_.load(std::memory_order_relaxed);
    }

    // Parse highest flare intensity from donki-events.json fallback
    uint8_t load_fallback_storm_level() const;

private:
    void poll_loop(SoAWorld* world);

    std::string fallback_json_path_;
    std::string nasa_api_key_;
    std::atomic<bool>     running_{false};
    std::atomic<uint8_t>  storm_level_{0};
    std::atomic<uint32_t> seu_flips_injected_{0};
    std::atomic<uint32_t> rng_state_{0xD04C1337U};
    std::thread           worker_;
};

} // namespace jamt
