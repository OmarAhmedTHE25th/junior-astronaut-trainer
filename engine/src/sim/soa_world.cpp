#include "jamt/soa_world.hpp"

#include <algorithm>
#include <cstring>

namespace jamt {

namespace {

// Exact 24-card operations deck ported from src/lib/operationsDeck.ts
inline constexpr std::array<OpCardDef, kOpCardCount> kCatalog = {{
    // ── 1. LIFE SUPPORT & CRYO (0..5) ──
    { 0, OpCategory::LifeSupport,     12,  0,  0,  0,   0, 22,  0,  0, 20, 25, 3, 0,  -8,  0,  -5,  -4,   0}, // sabatier-overclock
    { 1, OpCategory::LifeSupport,      6,  0,  0,  0,   0, 14,  0,  6, 15, 10, 2, 0,   0, -5,   0,  -5,   0}, // algae-biofilter-flush
    { 2, OpCategory::LifeSupport,     10,  0,  0,  0,   0, 14,  8,  0, 25, 15, 3, 0,  -6,  0,  -4,   0,   0}, // subsurface-ice-extraction
    { 3, OpCategory::LifeSupport,     16,  0,  0,  0,   0, 30,  0,  0, 10, 30, 4, 0,   0, -8, -10,  -8,   0}, // emergency-o2-bleed
    { 4, OpCategory::LifeSupport,      5,  0,  0,  0,   0, 10,  0,  2, 10,  0, 2, 0,   0,  0,   0,   0,   0}, // atmospheric-scrubber-surge
    { 5, OpCategory::LifeSupport,      4,  0,  0,  0,   8, 12,  0, -4, 20, 15, 3, 0,   0, -4,   0,  -8,   0}, // cryo-stasis-cycle

    // ── 2. POWER & THERMAL (6..11) ──
    { 6, OpCategory::PowerThermal,     0,  0,  6,  0,  22,  0,  0,  0, 20, 20, 2, 0,  -4,  0,  -8,   0,   0}, // dust-off-solar-sweep
    { 7, OpCategory::PowerThermal,     0,  0, 10,  0,  28,  0,  0,  0, 25, 30, 3, 1,   0,  0, -12,  -6,   0}, // rtg-core-diversion
    { 8, OpCategory::PowerThermal,     0,  6,  0,  0,  18,  0,  0,  0, 15, 10, 2, 0,  -6,  0,  -4,   0,   0}, // capacitor-dump
    { 9, OpCategory::PowerThermal,     0,  0,  0,  4,  12,  4,  0,  0, 10,  0, 2, 0,   0,  0,   0,   0,   0}, // heater-grid-throttle
    {10, OpCategory::PowerThermal,     6,  0,  0,  0,  20,  0,  6,  0, 30, 20, 3, 0,  -8,  0,  -6,   0,   0}, // geothermal-heat-sink
    {11, OpCategory::PowerThermal,     0,  8,  0,  0,  16,  0, 14,  0, 35, 25, 3, 0, -10,  0,  -6,   0,   0}, // superconducting-mag-pulse

    // ── 3. STRUCTURAL & RECON (12..17) ──
    {12, OpCategory::StructuralRecon, 12,  0,  0,  0,   0,  0, 24,  0, 25, 15, 3, 0,  -4,  0,  -6,   0,   0}, // regolith-sintering-patch
    {13, OpCategory::StructuralRecon,  0,  6,  0,  0,  12,  0, 12,  0, 45, 20, 2, 0,  -6,  0,   0,   0, -20}, // rover-telemetry-salvage
    {14, OpCategory::StructuralRecon,  8,  0,  0,  0,   0,  0,  0, 10, 60,  0, 3, 0,   0,  0,   0,   0,   0}, // orbital-beacon-ping
    {15, OpCategory::StructuralRecon,  5,  4,  0,  0,   0,  0, 16,  5, 20, 10, 2, 0,   0, -6,  -4,   0,   0}, // airlock-seal-pressure-test
    {16, OpCategory::StructuralRecon,  0,  0,  4,  0,   8,  8,  0,  0, 40, 15, 2, 0,  -6,  0,   0,   0, -15}, // drone-survey-sortie
    {17, OpCategory::StructuralRecon,  8,  4,  0,  0,   0,  0, 20,  0, 25, 10, 3, 0,  -4,  0,  -5,   0,   0}, // whipple-shield-reinforce

    // ── 4. HIGH-RISK GAMBITS (18..23) ──
    {18, OpCategory::HighRiskGambit,   0,  0, 18,  0,  34,  0,  0,  0, 60, 40, 4, 1,   0,  0, -16, -10,   0}, // unshielded-isotope-strip
    {19, OpCategory::HighRiskGambit,   0,  0, 14,  8,  14, 32,  0,  0, 70, 45, 4, 0,   0,-14, -10, -12,   0}, // deep-core-vent-tap
    {20, OpCategory::HighRiskGambit,   0,  0,  0, 10,  16, 16, 16,  0, 50, 35, 4, 0,  -8,  0, -12,   0,   0}, // orbital-supply-beacon
    {21, OpCategory::HighRiskGambit,   0, 12,  0,  0,  36,  0,  0,  0, 65, 50, 4, 0, -18,  0, -15, -10,   0}, // reactor-coolant-bypass
    {22, OpCategory::HighRiskGambit,   0,  0, 20,  0,  40,  0,  0,  0, 85, 50, 4, 1, -14,  0, -20, -10,   0}, // solar-flare-harvesting
    {23, OpCategory::HighRiskGambit,   0, 16,  0,  0,  20,  0, 28,  0, 90, 45, 4, 0, -10,  0, -14,  -8,   0}, // experimental-ion-burn
}};

} // namespace

const std::array<OpCardDef, kOpCardCount>& operations_catalog() noexcept {
    return kCatalog;
}

Q32 endless_depletion_q32(uint16_t sol) noexcept {
    if (sol <= 30U) {
        return kQ32One;
    }
    if (sol <= 50U) {
        // 1.0 + (sol - 30) * 0.04
        return kQ32One + q32_from_ratio(static_cast<int64_t>(sol - 30U) * 4, 100);
    }
    if (sol <= 80U) {
        // 1.8 + (sol - 50) * 0.08
        return q32_from_ratio(180 + static_cast<int64_t>(sol - 50U) * 8, 100);
    }
    // 4.2 + (sol - 80) * 0.15
    return q32_from_ratio(420 + static_cast<int64_t>(sol - 80U) * 15, 100);
}

Q32 compounding_wear_q32(uint16_t sol) noexcept {
    if (sol <= 30U) {
        return kQ32One;
    }
    const Q32 drop = q32_from_ratio(static_cast<int64_t>(sol - 30U), 100);
    const Q32 min_wear = q32_from_ratio(35, 100);
    return std::max(min_wear, kQ32One - drop);
}

uint64_t compute_br_storm_mask(uint8_t center_x, uint8_t center_y, Q32 radius) noexcept {
    uint64_t mask = 0ULL;
    const Q32 r_sq = q32_mul(radius, radius);
    for (uint8_t x = 0; x < kBRGridSize; ++x) {
        for (uint8_t y = 0; y < kBRGridSize; ++y) {
            const int32_t dx = static_cast<int32_t>(x) - static_cast<int32_t>(center_x);
            const int32_t dy = static_cast<int32_t>(y) - static_cast<int32_t>(center_y);
            const Q32 dist_sq = q32_from_int(dx * dx + dy * dy);
            if (dist_sq > r_sq) {
                const uint32_t bit = static_cast<uint32_t>(x) * kBRGridSize + y;
                mask |= (1ULL << bit);
            }
        }
    }
    return mask;
}

SoAWorld::SoAWorld(std::size_t capacity, uint32_t master_seed)
    : master_seed_(master_seed) {
    power.reserve(capacity);
    oxygen.reserve(capacity);
    shielding.reserve(capacity);
    morale.reserve(capacity);
    debuff_flags.reserve(capacity);
    sector_xy.reserve(capacity);
    sol.reserve(capacity);
    score.reserve(capacity);
    alive.reserve(capacity);
    planet_id.reserve(capacity);
    rng_state.reserve(capacity);
    prev_frames_.reserve(capacity);
}

void SoAWorld::init_astronauts(std::size_t count, std::size_t br_lobby_count) {
    count_ = count;
    tick_ = 0;

    power.assign(count, q32_from_int(85));
    oxygen.assign(count, q32_from_int(85));
    shielding.assign(count, q32_from_int(80));
    morale.assign(count, q32_from_int(80));
    debuff_flags.assign(count, kDebuffNone);
    sector_xy.assign(count, 0U);
    sol.assign(count, 1U);
    score.assign(count, 0U);
    alive.assign(count, 1U);
    planet_id.assign(count, 0U);
    rng_state.resize(count);
    prev_frames_.assign(count, AstronautTelemetryFrame{});

    for (std::size_t i = 0; i < count; ++i) {
        Mulberry32 prng(master_seed_ + static_cast<uint32_t>(i * 2654435761U));
        const uint8_t sx = static_cast<uint8_t>(prng.next_u32() % kBRGridSize);
        const uint8_t sy = static_cast<uint8_t>(prng.next_u32() % kBRGridSize);
        sector_xy[i] = static_cast<uint8_t>((sx << 4U) | sy);
        rng_state[i] = prng.state;
    }

    lobbies_.clear();
    lobbies_.reserve(br_lobby_count);
    std::size_t cursor = 0;
    for (std::size_t l = 0; l < br_lobby_count && cursor < count; ++l) {
        const std::size_t lobby_players = std::min<std::size_t>(16, count - cursor);
        BRLobby lobby{};
        lobby.match_id = 0xB800000000000000ULL | static_cast<uint64_t>(l + 1);
        lobby.start_astronaut_idx = static_cast<uint32_t>(cursor);
        lobby.player_count = static_cast<uint32_t>(lobby_players);
        lobby.storm_radius = kBRInitialRadiusQ32;
        lobby.storm_center_x = static_cast<uint8_t>((l * 5 + 2) % kBRGridSize);
        lobby.storm_center_y = static_cast<uint8_t>((l * 3 + 2) % kBRGridSize);
        lobby.shrink_stage = 0;
        lobby.alive_count = static_cast<uint8_t>(lobby_players);
        lobby.storm_sector_mask = compute_br_storm_mask(
            lobby.storm_center_x, lobby.storm_center_y, lobby.storm_radius);
        lobbies_.push_back(lobby);
        cursor += lobby_players;
    }
}

bool SoAWorld::apply_op_card(uint32_t idx, uint16_t card_index, uint8_t specialty_id, uint8_t boost_mask) {
    if (idx >= count_ || alive[idx] == 0U || card_index >= kOpCardCount) {
        return false;
    }

    const OpCardDef& card = kCatalog[card_index];
    int32_t effective_risk = card.risk_chance;

    // Specialty risk reduction (matches operationsDeck.ts)
    if (specialty_id == 1 && card.category == OpCategory::PowerThermal) {
        effective_risk = std::max(0, effective_risk - 10);
    } else if (specialty_id == 2 && card.category == OpCategory::LifeSupport) {
        effective_risk = std::max(0, effective_risk - 10);
    } else if (specialty_id == 3 &&
               (card.category == OpCategory::StructuralRecon || card.category == OpCategory::HighRiskGambit)) {
        effective_risk = std::max(0, effective_risk - 10);
    } else if (specialty_id == 0) {
        effective_risk = std::max(0, effective_risk - 5);
    }

    // Boost negations: bit 0 = nanogel, bit 1 = repair paste, bit 2 = overclock
    if ((boost_mask & 0x01U) && card.is_rad_or_emp) {
        effective_risk = 0;
    }
    if ((boost_mask & 0x02U) && card.category == OpCategory::StructuralRecon) {
        effective_risk = 0;
    }

    // Deterministic Mulberry32 roll
    Mulberry32 prng(rng_state[idx] ^ (static_cast<uint32_t>(sol[idx]) * 3889U) ^ (card_index * 719U));
    const uint32_t roll_val = prng.next_percent();
    rng_state[idx] = prng.state;

    const bool failed = (effective_risk > 0) && (roll_val < static_cast<uint32_t>(effective_risk));
    const bool crit   = (!failed) && (roll_val >= 92U);

    int32_t dp = static_cast<int32_t>(card.gain_power) - static_cast<int32_t>(card.cost_power);
    int32_t do2 = static_cast<int32_t>(card.gain_oxygen) - static_cast<int32_t>(card.cost_oxygen);
    int32_t ds = static_cast<int32_t>(card.gain_shielding) - static_cast<int32_t>(card.cost_shielding);
    int32_t dm = static_cast<int32_t>(card.gain_morale) - static_cast<int32_t>(card.cost_morale);
    int32_t dscore = static_cast<int32_t>(card.gain_score);

    if (failed) {
        dp += card.fail_power;
        do2 += card.fail_oxygen;
        ds += card.fail_shielding;
        dm += card.fail_morale;
        dscore = std::max(0, dscore + card.fail_score);
    } else if (crit) {
        if (dp > 0) dp = (dp * 13 + 5) / 10;
        if (do2 > 0) do2 = (do2 * 13 + 5) / 10;
        if (ds > 0) ds = (ds * 13 + 5) / 10;
        dscore = (dscore * 15 + 5) / 10 + 25;
        dm += 4;
    }

    if (boost_mask & 0x04U) {
        if (dp > 0) dp *= 2;
        if (do2 > 0) do2 *= 2;
        if (ds > 0) ds *= 2;
    }

    // Apply compounding equipment wear on positive yields beyond Sol 30
    const Q32 wear = compounding_wear_q32(sol[idx]);
    auto apply_delta = [wear](Q32 cur, int32_t d) noexcept -> Q32 {
        Q32 dq = q32_from_int(d);
        if (dq > 0 && wear < kQ32One) {
            dq = q32_mul(dq, wear);
        }
        return q32_clamp(cur + dq, kQ32Zero, kQ32Hundred);
    };

    power[idx]     = apply_delta(power[idx], dp);
    oxygen[idx]    = apply_delta(oxygen[idx], do2);
    shielding[idx] = apply_delta(shielding[idx], ds);
    morale[idx]    = apply_delta(morale[idx], dm);
    if (dscore > 0) {
        score[idx] += static_cast<uint32_t>(dscore);
    }

    return !failed;
}

void SoAWorld::step_tick(uint64_t /*now_ns*/) {
    ++tick_;

    // 1. Drain NASA DONKI hazard updates from lock-free ring
    DonkiHazardUpdate hz{};
    while (hazard_ring.try_pop(hz)) {
        current_storm_level_ = hz.storm_level;
        current_rad_mod_ = static_cast<Q32>(hz.rad_damage_q16) << 16;
        if (current_rad_mod_ < kQ32One) {
            current_rad_mod_ = kQ32One;
        }
    }

    // 2. Drain incoming player commands from lock-free cmd_ring
    PlayerCommand cmd{};
    while (cmd_ring.try_pop(cmd)) {
        if (cmd.astronaut_id >= count_) continue;
        switch (cmd.kind) {
            case PlayerCmdKind::PlayOpCard:
                apply_op_card(cmd.astronaut_id, cmd.arg0, cmd.arg1, cmd.arg2);
                break;
            case PlayerCmdKind::MoveBRSector: {
                const uint8_t nx = std::min<uint8_t>(cmd.arg0, kBRGridSize - 1U);
                const uint8_t ny = std::min<uint8_t>(cmd.arg1, kBRGridSize - 1U);
                sector_xy[cmd.astronaut_id] = static_cast<uint8_t>((nx << 4U) | ny);
                break;
            }
            case PlayerCmdKind::SabotageAttack:
                if (cmd.target_id < count_ && alive[cmd.target_id]) {
                    debuff_flags[cmd.target_id] |= kDebuffEmpJammed;
                    shielding[cmd.target_id] = q32_clamp(
                        shielding[cmd.target_id] - q32_from_int(4), kQ32Zero, kQ32Hundred);
                }
                break;
            case PlayerCmdKind::UartScrubber:
                // TM4C123G SW1 hardware interrupt: emergency O2 scrubber burst
                debuff_flags[cmd.astronaut_id] |= kDebuffScrubberOver;
                oxygen[cmd.astronaut_id] = q32_clamp(
                    oxygen[cmd.astronaut_id] + q32_from_int(15), kQ32Zero, kQ32Hundred);
                break;
            case PlayerCmdKind::UartShield:
                // TM4C123G SW2 hardware interrupt: emergency shield overdrive
                debuff_flags[cmd.astronaut_id] |= kDebuffShieldOver;
                shielding[cmd.astronaut_id] = q32_clamp(
                    shielding[cmd.astronaut_id] + q32_from_int(15), kQ32Zero, kQ32Hundred);
                break;
        }
    }

    // 3. Advance 6x6 Battle Royale storm shrink every 20 ticks
    const bool shrink_now = (tick_ % 20ULL == 0ULL);
    for (auto& lobby : lobbies_) {
        if (shrink_now && lobby.shrink_stage < 6U) {
            ++lobby.shrink_stage;
            const Q32 shrink_step = q32_from_ratio(6, 10); // -0.6 radius per stage
            lobby.storm_radius = std::max(q32_from_ratio(8, 10), lobby.storm_radius - shrink_step);
            lobby.storm_sector_mask = compute_br_storm_mask(
                lobby.storm_center_x, lobby.storm_center_y, lobby.storm_radius);
        }
    }

    // 4. Contiguous SoA tick loop — auto-vectorization friendly across 10k+ astronauts
    const Q32 base_power_drain  = q32_from_ratio(18, 100); // 0.18 / tick
    const Q32 base_o2_drain     = q32_from_ratio(15, 100); // 0.15 / tick
    const Q32 base_shield_drain = q32_mul(q32_from_ratio(12, 100), current_rad_mod_);
    const bool advance_sol      = (tick_ % 10ULL == 0ULL);

    Q32* __restrict p_arr      = power.data();
    Q32* __restrict o_arr      = oxygen.data();
    Q32* __restrict s_arr      = shielding.data();
    Q32* __restrict m_arr      = morale.data();
    uint16_t* __restrict d_arr = debuff_flags.data();
    uint16_t* __restrict sol_a = sol.data();
    uint32_t* __restrict sc_a  = score.data();
    uint8_t* __restrict al_a   = alive.data();

    for (std::size_t i = 0; i < count_; ++i) {
        if (!al_a[i]) continue;

        const Q32 mult = (sol_a[i] <= 30U) ? kQ32One : endless_depletion_q32(sol_a[i]);

        Q32 np = p_arr[i] - q32_mul(base_power_drain, mult);
        Q32 no = o_arr[i] - q32_mul(base_o2_drain, mult);
        Q32 ns = s_arr[i] - q32_mul(base_shield_drain, mult);

        // Storm-zone penalty flag
        if (d_arr[i] & kDebuffStormZone) {
            ns -= q32_from_ratio(35, 100);
        }

        // Clamp vitals
        np = np < kQ32Zero ? kQ32Zero : (np > kQ32Hundred ? kQ32Hundred : np);
        no = no < kQ32Zero ? kQ32Zero : (no > kQ32Hundred ? kQ32Hundred : no);
        ns = ns < kQ32Zero ? kQ32Zero : (ns > kQ32Hundred ? kQ32Hundred : ns);

        p_arr[i] = np;
        o_arr[i] = no;
        s_arr[i] = ns;

        if (current_storm_level_ >= 3U) {
            d_arr[i] |= kDebuffSolarFlare;
        } else {
            d_arr[i] &= static_cast<uint16_t>(~kDebuffSolarFlare);
        }

        if (np == kQ32Zero || no == kQ32Zero || ns == kQ32Zero) {
            al_a[i] = 0U;
            m_arr[i] = kQ32Zero;
        } else {
            if (advance_sol) {
                ++sol_a[i];
                sc_a[i] += 25U;
            }
        }
    }

    // 5. Update Battle Royale storm-zone membership & alive counts
    for (auto& lobby : lobbies_) {
        uint8_t alive_in_lobby = 0;
        const uint32_t end_idx = lobby.start_astronaut_idx + lobby.player_count;
        for (uint32_t i = lobby.start_astronaut_idx; i < end_idx; ++i) {
            const uint8_t sx = static_cast<uint8_t>((sector_xy[i] >> 4U) & 0x0FU);
            const uint8_t sy = static_cast<uint8_t>(sector_xy[i] & 0x0FU);
            const uint32_t bit = static_cast<uint32_t>(sx) * kBRGridSize + sy;
            if ((lobby.storm_sector_mask >> bit) & 1ULL) {
                debuff_flags[i] |= kDebuffStormZone;
            } else {
                debuff_flags[i] &= static_cast<uint16_t>(~kDebuffStormZone);
            }
            if (alive[i]) {
                ++alive_in_lobby;
            }
        }
        lobby.alive_count = alive_in_lobby;
    }
}

AstronautTelemetryFrame SoAWorld::snapshot_frame(uint32_t idx, uint64_t now_ns, uint32_t seq) noexcept {
    AstronautTelemetryFrame f{};
    if (idx >= count_) return f;

    f.tick          = tick_;
    f.timestamp_ns  = now_ns;
    f.astronaut_id  = idx;
    f.score         = score[idx];
    f.power_q16     = q32_to_q16(power[idx]);
    f.oxygen_q16    = q32_to_q16(oxygen[idx]);
    f.shielding_q16 = q32_to_q16(shielding[idx]);
    f.morale_q16    = q32_to_q16(morale[idx]);
    f.sol           = sol[idx];
    f.debuff_flags  = debuff_flags[idx];
    f.sector_x      = static_cast<uint8_t>((sector_xy[idx] >> 4U) & 0x0FU);
    f.sector_y      = static_cast<uint8_t>(sector_xy[idx] & 0x0FU);
    f.storm_level   = current_storm_level_;
    f.alive         = alive[idx];
    f.planet_id     = planet_id[idx];
    f.flags         = 0U;
    f.seq           = seq;

    f.delta_mask = (prev_frames_[idx].tick == 0ULL)
        ? static_cast<uint16_t>(kDeltaFullSync)
        : compute_vital_delta_mask(prev_frames_[idx], f);

    seal_telemetry_frame(f);
    prev_frames_[idx] = f;
    return f;
}

BRSectorDelta SoAWorld::snapshot_br_delta(std::size_t lobby_idx) const noexcept {
    BRSectorDelta d{};
    if (lobby_idx >= lobbies_.size()) return d;
    const auto& l = lobbies_[lobby_idx];
    d.match_id          = l.match_id;
    d.tick              = static_cast<uint32_t>(tick_);
    d.storm_radius_q16  = static_cast<uint32_t>(q32_to_q16(l.storm_radius));
    d.storm_center_x    = l.storm_center_x;
    d.storm_center_y    = l.storm_center_y;
    d.shrink_stage      = l.shrink_stage;
    d.alive_count       = l.alive_count;
    d.storm_sector_mask = l.storm_sector_mask;
    seal_br_delta(d);
    return d;
}

} // namespace jamt
