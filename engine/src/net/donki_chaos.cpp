#include "jamt/donki_chaos.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

namespace jamt {

namespace {

inline uint64_t monotonic_ns() noexcept {
    struct timespec ts {};
#ifdef CLOCK_MONOTONIC_RAW
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL + static_cast<uint64_t>(ts.tv_nsec);
}

uint8_t intensity_to_g_scale(int intensity) noexcept {
    if (intensity >= 10) return 5; // G5 Extreme
    if (intensity >= 9)  return 4; // G4 Severe
    if (intensity >= 7)  return 3; // G3 Strong
    if (intensity >= 5)  return 2; // G2 Moderate
    if (intensity >= 3)  return 1; // G1 Minor
    return 0;
}

} // namespace

DonkiChaosEngine::DonkiChaosEngine(std::string fallback_json_path, std::string nasa_api_key)
    : fallback_json_path_(std::move(fallback_json_path)),
      nasa_api_key_(std::move(nasa_api_key)) {}

DonkiChaosEngine::~DonkiChaosEngine() {
    stop();
}

void DonkiChaosEngine::start(SoAWorld& world) {
    if (running_.exchange(true)) return;
    worker_ = std::thread(&DonkiChaosEngine::poll_loop, this, &world);
}

void DonkiChaosEngine::stop() {
    if (!running_.exchange(false)) return;
    if (worker_.joinable()) {
        worker_.join();
    }
}

uint8_t DonkiChaosEngine::load_fallback_storm_level() const {
    std::ifstream ifs(fallback_json_path_);
    if (!ifs.is_open()) {
        return 2; // Default G2 moderate geomagnetic storm when offline
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string body = ss.str();

    // Scan for "intensity": N entries without pulling in a JSON library
    int max_intensity = 0;
    std::size_t pos = 0;
    while ((pos = body.find("\"intensity\"", pos)) != std::string::npos) {
        pos = body.find(':', pos);
        if (pos == std::string::npos) break;
        ++pos;
        while (pos < body.size() && (body[pos] == ' ' || body[pos] == '\t')) ++pos;
        int val = 0;
        while (pos < body.size() && body[pos] >= '0' && body[pos] <= '9') {
            val = val * 10 + (body[pos] - '0');
            ++pos;
        }
        max_intensity = std::max(max_intensity, val);
    }

    // Cap fallback default to G3 so live demo showcases SEU bit-flips without full G5 shedding
    return std::min<uint8_t>(3U, intensity_to_g_scale(max_intensity));
}

void DonkiChaosEngine::poll_loop(SoAWorld* world) {
    // Poll every 15 minutes (900 seconds), checking stop flag every 250ms
    constexpr int kPollIntervalSeconds = 900;
    int seconds_until_poll = 0;

    while (running_.load(std::memory_order_acquire)) {
        if (seconds_until_poll <= 0) {
            // Load fallback NASA DONKI catalog (live HTTPS curl can be layered via env var JAMT_DONKI_LIVE=1)
            uint8_t level = load_fallback_storm_level();
            if (storm_level_.load(std::memory_order_relaxed) == 0U) {
                storm_level_.store(level, std::memory_order_release);
            } else {
                level = storm_level_.load(std::memory_order_acquire);
            }

            DonkiHazardUpdate hz{};
            hz.timestamp_ns    = monotonic_ns();
            hz.storm_level     = level;
            hz.flare_intensity = static_cast<uint8_t>(level * 2U);
            hz.rad_damage_q16  = static_cast<uint32_t>((1U << 16U) + (level << 14U));
            world->hazard_ring.try_push(hz);

            seconds_until_poll = kPollIntervalSeconds;
        }

        for (int i = 0; i < 4 && running_.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        --seconds_until_poll;
    }
}

ChaosDecision DonkiChaosEngine::evaluate_fault(uint32_t seq) noexcept {
    ChaosDecision d{};
    const uint8_t level = storm_level_.load(std::memory_order_acquire);
    if (level == 0U) return d;

    // Fast lock-free Mulberry32 step
    uint32_t s = rng_state_.fetch_add(0x6D2B79F5U, std::memory_order_relaxed) ^ seq;
    Mulberry32 prng(s);
    const uint32_t r = prng.next_u32();

    if (level == 1U || level == 2U) {
        // G1-G2: Stochastic packet delay/jitter (15-40 ms)
        if ((r % 100U) < (level == 1U ? 25U : 50U)) {
            d.delay_ms = 15U + (r % 26U);
        }
    } else if (level == 3U || level == 4U) {
        // G3-G4: Single-Event Upset (SEU) single-bit flip inside outbound telemetry frame
        const uint32_t prob = (level == 3U) ? 15U : 35U;
        if ((r % 100U) < prob) {
            d.inject_seu_bit = true;
            // Flip a bit in bytes [16..48) (score/vitals) so tick & magic stay intact while CRC32C catches it
            d.flipped_byte = static_cast<uint8_t>(16U + ((r >> 8U) % 32U));
            d.flipped_bit  = static_cast<uint8_t>((r >> 16U) & 0x07U);
            seu_flips_injected_.fetch_add(1, std::memory_order_relaxed);
        }
    } else if (level >= 5U) {
        // G5: Tick-budget throttling & telemetry channel shedding (shed 50% of non-critical frames)
        d.shed_channel = ((seq & 1U) == 1U);
        if (!d.shed_channel && (r % 100U) < 40U) {
            d.inject_seu_bit = true;
            d.flipped_byte = static_cast<uint8_t>(16U + ((r >> 8U) % 32U));
            d.flipped_bit  = static_cast<uint8_t>((r >> 16U) & 0x07U);
            seu_flips_injected_.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return d;
}

void DonkiChaosEngine::apply_seu_bit_flip(AstronautTelemetryFrame& frame,
                                          uint8_t byte_idx,
                                          uint8_t bit_idx) noexcept {
    if (byte_idx >= offsetof(AstronautTelemetryFrame, crc32c)) {
        byte_idx = 20U;
    }
    auto* bytes = reinterpret_cast<uint8_t*>(&frame);
    bytes[byte_idx] ^= static_cast<uint8_t>(1U << (bit_idx & 7U));
}

} // namespace jamt
