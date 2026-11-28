#pragma once

#include "jamt/fixed_point.hpp"
#include "jamt/protocol.hpp"
#include "jamt/spsc_ring.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace jamt {

// ============================================================================
// Bit-Identical Mulberry32 PRNG (ported from src/lib/survivalEngine.ts)
// ============================================================================
struct Mulberry32 {
    uint32_t state;

    explicit constexpr Mulberry32(uint32_t seed) noexcept
        : state((seed ^ 0x12345678U)) {}

    constexpr uint32_t next_u32() noexcept {
        state += 0x6D2B79F5U;
        uint32_t t = state;
        t = (t ^ (t >> 15U)) * (t | 1U);
        t ^= t + ((t ^ (t >> 7U)) * (t | 61U));
        return t ^ (t >> 14U);
    }

    // Returns Q32.32 value in [0, 1)
    constexpr Q32 next_q32_unit() noexcept {
        return static_cast<Q32>(next_u32());
    }

    // Returns integer in [0, 100] matching Math.round(rng() * 100)
    constexpr uint32_t next_percent() noexcept {
        const uint64_t scaled = static_cast<uint64_t>(next_u32()) * 100ULL;
        return static_cast<uint32_t>((scaled + (1ULL << 31U)) >> 32U);
    }
};

// ============================================================================
// 24-Card Operations Deck Definition (ported from src/lib/operationsDeck.ts)
// ============================================================================
enum class OpCategory : uint8_t {
    LifeSupport     = 0,
    PowerThermal    = 1,
    StructuralRecon = 2,
    HighRiskGambit  = 3,
};

struct OpCardDef {
    uint16_t   id;
    OpCategory category;
    int8_t     cost_power;
    int8_t     cost_oxygen;
    int8_t     cost_shielding;
    int8_t     cost_morale;
    int8_t     gain_power;
    int8_t     gain_oxygen;
    int8_t     gain_shielding;
    int8_t     gain_morale;
    int16_t    gain_score;
    uint8_t    risk_chance;      // 0..100
    uint8_t    cooldown_sols;
    uint8_t    is_rad_or_emp;    // 1 if risk involves radiation/EMP (negated by nanogel)
    int8_t     fail_power;
    int8_t     fail_oxygen;
    int8_t     fail_shielding;
    int8_t     fail_morale;
    int16_t    fail_score;
};

inline constexpr std::size_t kOpCardCount = 24;
const std::array<OpCardDef, kOpCardCount>& operations_catalog() noexcept;

// ============================================================================
// Queued Player Command & DONKI Hazard Events (for Lock-Free SPSC Rings)
// ============================================================================
enum class PlayerCmdKind : uint8_t {
    PlayOpCard     = 1,
    MoveBRSector   = 2,
    SabotageAttack = 3,
    UartScrubber   = 4, // Tiva-C SW1 emergency O2 scrubber
    UartShield     = 5, // Tiva-C SW2 emergency shield overdrive
};

struct alignas(8) PlayerCommand {
    uint32_t      astronaut_id;
    PlayerCmdKind kind;
    uint8_t       arg0; // card_index or sector_x or sabotage_slug
    uint8_t       arg1; // specialty_id or sector_y
    uint8_t       arg2; // boost_mask
    uint32_t      target_id;
    uint32_t      seq;
};
static_assert(std::is_trivially_copyable_v<PlayerCommand>);

struct alignas(8) DonkiHazardUpdate {
    uint64_t timestamp_ns;
    uint8_t  storm_level;    // 0 (calm) .. 5 (G5 extreme)
    uint8_t  flare_intensity;// 0..10
    uint16_t reserved;
    uint32_t rad_damage_q16; // Q16.16 radiation multiplier
};
static_assert(std::is_trivially_copyable_v<DonkiHazardUpdate>);

// ============================================================================
// 6x6 Olympus Mons Battle Royale Lobby (16 players per lobby)
// ============================================================================
inline constexpr uint8_t kBRGridSize = 6;
inline constexpr Q32     kBRInitialRadiusQ32 = q32_from_ratio(42, 10); // 4.2

struct BRLobby {
    uint64_t match_id = 0;
    uint32_t start_astronaut_idx = 0;
    uint32_t player_count = 0;
    Q32      storm_radius = kBRInitialRadiusQ32;
    uint8_t  storm_center_x = 2;
    uint8_t  storm_center_y = 2;
    uint8_t  shrink_stage = 0;
    uint8_t  alive_count = 0;
    uint64_t storm_sector_mask = 0;
};

// Deterministic Q32.32 endless depletion & wear multipliers (from survivalEngine.ts)
Q32 endless_depletion_q32(uint16_t sol) noexcept;
Q32 compounding_wear_q32(uint16_t sol) noexcept;

// Compute 36-bit storm mask for a 6x6 grid using deterministic Q32.32 sqrt
uint64_t compute_br_storm_mask(uint8_t center_x, uint8_t center_y, Q32 radius) noexcept;

// ============================================================================
// Contiguous Structure-of-Arrays (SoA) Simulation World
// ============================================================================
class SoAWorld {
public:
    explicit SoAWorld(std::size_t capacity = 10000, uint32_t master_seed = 0x4A414D54U);

    // Populate N astronauts + optional 16-player Battle Royale lobbies
    void init_astronauts(std::size_t count, std::size_t br_lobby_count = 0);

    // Lock-free SPSC rings decoupling I/O & DONKI threads from the simulation tick thread
    SpscRingBuffer<PlayerCommand, 65536>    cmd_ring;
    SpscRingBuffer<DonkiHazardUpdate, 1024> hazard_ring;

    // Drain cmd_ring & hazard_ring and advance one deterministic simulation tick
    void step_tick(uint64_t now_ns);

    // Execute a single operations card deterministically for astronaut idx
    bool apply_op_card(uint32_t idx, uint16_t card_index, uint8_t specialty_id, uint8_t boost_mask);

    // Build a sealed 64-byte AstronautTelemetryFrame (with vital delta bitmask)
    AstronautTelemetryFrame snapshot_frame(uint32_t idx, uint64_t now_ns, uint32_t seq) noexcept;

    // Build a sealed 32-byte BRSectorDelta for lobby index
    BRSectorDelta snapshot_br_delta(std::size_t lobby_idx) const noexcept;

    [[nodiscard]] std::size_t size() const noexcept { return count_; }
    [[nodiscard]] uint64_t    tick() const noexcept { return tick_; }
    [[nodiscard]] uint8_t     storm_level() const noexcept { return current_storm_level_; }
    [[nodiscard]] std::size_t lobby_count() const noexcept { return lobbies_.size(); }

    // Contiguous SoA storage (public for zero-overhead SIMD/benchmark inspection)
    std::vector<Q32>      power;
    std::vector<Q32>      oxygen;
    std::vector<Q32>      shielding;
    std::vector<Q32>      morale;
    std::vector<uint16_t> debuff_flags;
    std::vector<uint8_t>  sector_xy;     // packed (x << 4) | y for 6x6 grid
    std::vector<uint16_t> sol;
    std::vector<uint32_t> score;
    std::vector<uint8_t>  alive;
    std::vector<uint8_t>  planet_id;
    std::vector<uint32_t> rng_state;

private:
    std::size_t count_ = 0;
    uint64_t    tick_  = 0;
    uint32_t    master_seed_ = 0x4A414D54U;
    uint8_t     current_storm_level_ = 0;
    Q32         current_rad_mod_ = kQ32One;

    std::vector<BRLobby>                 lobbies_;
    std::vector<AstronautTelemetryFrame> prev_frames_;
};

} // namespace jamt
