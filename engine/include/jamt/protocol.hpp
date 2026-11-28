#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <type_traits>

#if defined(__SSE4_2__) || defined(_MSC_VER)
  #include <nmmintrin.h>
  #define JAMT_HAS_HW_CRC32C 1
#else
  #define JAMT_HAS_HW_CRC32C 0
#endif

namespace jamt {

// 'JAMT' in ASCII (0x4A 0x41 0x4D 0x54)
inline constexpr uint32_t kProtocolMagic = 0x4A414D54U;
inline constexpr uint8_t  kProtocolVersion = 1U;

enum class Opcode : uint16_t {
    TelemetryFrame   = 0x0001, // Server -> Client: 64-byte AstronautTelemetryFrame
    BRSectorDelta    = 0x0002, // Server -> Client: 32-byte BRSectorDelta
    WalTradeRecord   = 0x0003, // Client <-> Server: 48-byte WalTradeRecord
    CommandOpCard    = 0x0004, // Client -> Server: execute operations deck card
    SeekTick         = 0x0005, // Client -> Server: O(log N) mmap flight recorder seek
    SeekTickReply    = 0x0006, // Server -> Client: 64-byte historical AstronautTelemetryFrame
    NackRetransmit   = 0x0007, // Client -> Server: CRC32C mismatch NACK requesting seq retransmit
    EngineMetrics    = 0x0008, // Server -> Client: 64-byte live engine kernel/latency metrics
    DonkiHazardEvent = 0x0009, // Server -> Client: NASA DONKI geomagnetic storm level update
    Ping             = 0x000A,
    Pong             = 0x000B,
    UartOverride     = 0x000C, // Tiva-C SW1/SW2 hardware interrupt override
    AuthTicket       = 0x000D, // Client -> Server: 28-byte HMAC-SHA256 signed astronaut ticket
};

// Bitmask flags for changed vitals in delta-compressed telemetry frames
enum VitalDeltaBits : uint16_t {
    kDeltaPower     = 1U << 0,
    kDeltaOxygen    = 1U << 1,
    kDeltaShielding = 1U << 2,
    kDeltaMorale    = 1U << 3,
    kDeltaDebuffs   = 1U << 4,
    kDeltaSector    = 1U << 5,
    kDeltaScore     = 1U << 6,
    kDeltaSol       = 1U << 7,
    kDeltaFullSync  = 0x00FFU,
};

// Debuff bitfield packed into 16 bits
enum DebuffBits : uint16_t {
    kDebuffNone          = 0U,
    kDebuffEmpJammed     = 1U << 0,
    kDebuffSolarBlinded  = 1U << 1,
    kDebuffSolarFlare    = 1U << 2,
    kDebuffStormZone     = 1U << 3,
    kDebuffRadiationHigh = 1U << 4,
    kDebuffScrubberOver  = 1U << 5, // Tiva-C SW1 emergency scrubber active
    kDebuffShieldOver    = 1U << 6, // Tiva-C SW2 emergency shield active
};

// ============================================================================
// 1. PacketHeader — exactly 16 bytes
// ============================================================================
struct alignas(8) PacketHeader {
    uint32_t magic;        // 0x4A414D54 ("JAMT")
    uint16_t opcode;       // Opcode enum value
    uint16_t payload_len;  // Length in bytes of following payload
    uint32_t seq;          // Monotonic packet sequence number
    uint32_t crc32c;       // Castagnoli CRC32C over payload (or header+payload where specified)
};
static_assert(sizeof(PacketHeader) == 16, "PacketHeader must be exactly 16 bytes");
static_assert(std::is_trivially_copyable_v<PacketHeader>, "PacketHeader must be trivially copyable");

// ============================================================================
// 2. AstronautTelemetryFrame — exactly 64 bytes (1 x86_64 cache line)
// ============================================================================
struct alignas(64) AstronautTelemetryFrame {
    uint64_t tick;              //  8 B: monotonic simulation tick
    uint64_t timestamp_ns;      // 16 B: CLOCK_MONOTONIC_RAW timestamp
    uint32_t astronaut_id;      // 20 B: unique astronaut slot ID
    uint32_t score;             // 24 B: composite score
    int32_t  power_q16;         // 28 B: Q16.16 fixed-point [0..100] (derived from Q32.32 sim)
    int32_t  oxygen_q16;        // 32 B: Q16.16 fixed-point [0..100]
    int32_t  shielding_q16;     // 36 B: Q16.16 fixed-point [0..100]
    int32_t  morale_q16;        // 40 B: Q16.16 fixed-point [0..100]
    uint16_t sol;               // 42 B: current Sol (1..65535)
    uint16_t debuff_flags;      // 44 B: DebuffBits bitfield
    uint16_t delta_mask;        // 46 B: VitalDeltaBits bitmask of fields changed since prev tick
    uint8_t  sector_x;          // 47 B: 0..5 Olympus BR grid X
    uint8_t  sector_y;          // 48 B: 0..5 Olympus BR grid Y
    uint8_t  storm_level;       // 49 B: 0 (calm) .. 5 (G5 extreme DONKI storm)
    uint8_t  alive;             // 50 B: 1 = alive, 0 = flatlined
    uint8_t  planet_id;         // 51 B: 0 = Mars, 1 = Earth, ... 8 = Planet X
    uint8_t  flags;             // 52 B: bit 0 = SEU-injected flag (diagnostics only)
    uint32_t seq;               // 56 B: frame sequence number for NACK tracking
    uint32_t crc32c;            // 60 B: CRC32C of bytes [0..56)
    uint32_t reserved;          // 64 B: padding to exact 64-byte cache line
};
static_assert(sizeof(AstronautTelemetryFrame) == 64, "AstronautTelemetryFrame must be exactly 64 bytes");
static_assert(alignof(AstronautTelemetryFrame) == 64, "AstronautTelemetryFrame must be 64-byte cache-line aligned");
static_assert(std::is_trivially_copyable_v<AstronautTelemetryFrame>, "AstronautTelemetryFrame must be trivially copyable");

// ============================================================================
// 3. BRSectorDelta — exactly 32 bytes (6x6 Olympus Mons Battle Royale grid)
// ============================================================================
struct alignas(8) BRSectorDelta {
    uint64_t match_id;          //  8 B: match identifier hash
    uint64_t storm_sector_mask; // 16 B: 36-bit bitmask of sectors currently in storm zone
    uint32_t tick;              // 20 B: tick number
    uint32_t storm_radius_q16;  // 24 B: Q16.16 storm radius
    uint8_t  storm_center_x;    // 25 B: 0..5
    uint8_t  storm_center_y;    // 26 B: 0..5
    uint8_t  shrink_stage;      // 27 B: 0..6
    uint8_t  alive_count;       // 28 B: 0..16
    uint32_t crc32c;            // 32 B: CRC32C over bytes [0..28)
};
static_assert(sizeof(BRSectorDelta) == 32, "BRSectorDelta must be exactly 32 bytes");
static_assert(std::is_trivially_copyable_v<BRSectorDelta>, "BRSectorDelta must be trivially copyable");

// ============================================================================
// 4. WalTradeRecord — exactly 48 bytes (Crash-Safe Galactic Marketplace WAL)
// ============================================================================
enum class WalOpType : uint8_t {
    CreateListing = 1,
    ExecuteBuy    = 2,
    CancelListing = 3,
    CreditWallet  = 4,
    SeedInventory = 5,
};

struct alignas(8) WalTradeRecord {
    uint64_t lsn;               //  8 B: monotonic Log Sequence Number
    uint64_t timestamp_ns;      // 16 B: commit timestamp
    uint32_t listing_id;        // 20 B: order book listing ID
    uint32_t buyer_id;          // 24 B: buyer player ID hash
    uint32_t seller_id;         // 28 B: seller player ID hash
    uint32_t item_id;           // 32 B: catalog item numeric ID
    uint32_t quantity;          // 36 B: item quantity
    uint32_t unit_price;        // 40 B: Galaxy Coins per unit
    uint16_t tax_paid;          // 42 B: 5% Colony Trade Tax
    uint8_t  op_type;           // 43 B: WalOpType
    uint8_t  flags;             // 44 B: reserved
    uint32_t crc32c;            // 48 B: CRC32C over bytes [0..44)
};
static_assert(sizeof(WalTradeRecord) == 48, "WalTradeRecord must be exactly 48 bytes");
static_assert(std::is_trivially_copyable_v<WalTradeRecord>, "WalTradeRecord must be trivially copyable");

// ============================================================================
// 5. EngineMetricsPayload — exactly 64 bytes (Live Systems Telemetry Drawer)
// ============================================================================
struct alignas(8) EngineMetricsPayload {
    uint64_t tick;                  //  8 B
    uint32_t p50_tick_ns;           // 12 B
    uint32_t p99_tick_ns;           // 16 B
    uint32_t p999_tick_ns;          // 20 B
    uint32_t cmd_ring_depth;        // 24 B
    uint32_t cmd_ring_capacity;     // 28 B
    uint32_t active_astronauts;     // 32 B
    uint64_t mmap_write_offset;     // 40 B
    uint32_t wal_fdatasync_us;      // 44 B
    uint32_t seu_flips_injected;    // 48 B
    uint32_t seu_nacks_recovered;   // 52 B
    uint32_t pg_queue_depth;        // 56 B
    uint8_t  donki_storm_level;     // 57 B: 0..5 (G0..G5)
    uint8_t  uart_connected;        // 58 B: 0/1 Tiva-C LaunchPad status
    uint16_t connected_clients;     // 60 B
    uint32_t crc32c;                // 64 B: CRC32C over bytes [0..60)
};
static_assert(sizeof(EngineMetricsPayload) == 64, "EngineMetricsPayload must be exactly 64 bytes");
static_assert(std::is_trivially_copyable_v<EngineMetricsPayload>, "EngineMetricsPayload must be trivially copyable");

// ============================================================================
// 6. Control Requests (SeekTick & NackRetransmit)
// ============================================================================
struct alignas(8) SeekTickRequest {
    uint64_t target_tick;
    uint32_t astronaut_id;
    uint32_t reserved;
};
static_assert(sizeof(SeekTickRequest) == 16, "SeekTickRequest must be 16 bytes");

struct alignas(4) NackRequest {
    uint32_t bad_seq;
    uint32_t computed_crc;
};
static_assert(sizeof(NackRequest) == 8, "NackRequest must be 8 bytes");

struct alignas(4) OpCardCommand {
    uint32_t astronaut_id;
    uint16_t card_index;    // 0..23
    uint8_t  specialty_id;  // 0=commander, 1=engineer, 2=biologist, 3=physicist
    uint8_t  boost_mask;    // bit 0=nanogel, bit 1=repair_paste, bit 2=overclock
};
static_assert(sizeof(OpCardCommand) == 8, "OpCardCommand must be 8 bytes");

// Short-lived (60s) signed ticket issued by Next.js /api/auth/engine-ticket
// Wire layout (28 bytes packed): astronaut_id(4B LE) | expires_unix(8B LE) | hmac_sha256_trunc16(16B)
inline constexpr std::size_t kAuthTicketWireSize = 28U;

// ============================================================================
// Hardware-Accelerated CRC32C (Castagnoli, poly 0x82F63B78) + Software Fallback
// ============================================================================
namespace detail {

constexpr std::array<uint32_t, 256> make_crc32c_table() noexcept {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t crc = i;
        for (int j = 0; j < 8; ++j) {
            crc = (crc & 1U) ? ((crc >> 1U) ^ 0x82F63B78U) : (crc >> 1U);
        }
        table[i] = crc;
    }
    return table;
}

inline constexpr auto kCrc32cTable = make_crc32c_table();

} // namespace detail

inline uint32_t crc32c_sw(std::span<const std::byte> data, uint32_t init = 0U) noexcept {
    uint32_t crc = ~init;
    for (std::byte b : data) {
        const uint8_t idx = static_cast<uint8_t>((crc ^ static_cast<uint8_t>(b)) & 0xFFU);
        crc = (crc >> 8U) ^ detail::kCrc32cTable[idx];
    }
    return ~crc;
}

inline uint32_t crc32c(std::span<const std::byte> data, uint32_t init = 0U) noexcept {
#if JAMT_HAS_HW_CRC32C
    uint64_t crc = static_cast<uint64_t>(~init);
    const auto* ptr = reinterpret_cast<const uint8_t*>(data.data());
    std::size_t len = data.size();

    while (len >= 8) {
        uint64_t chunk = 0;
        std::memcpy(&chunk, ptr, sizeof(chunk));
        crc = _mm_crc32_u64(crc, chunk);
        ptr += 8;
        len -= 8;
    }
    uint32_t crc32 = static_cast<uint32_t>(crc);
    while (len >= 4) {
        uint32_t chunk = 0;
        std::memcpy(&chunk, ptr, sizeof(chunk));
        crc32 = _mm_crc32_u32(crc32, chunk);
        ptr += 4;
        len -= 4;
    }
    while (len > 0) {
        crc32 = _mm_crc32_u8(crc32, *ptr++);
        --len;
    }
    return ~crc32;
#else
    return crc32c_sw(data, init);
#endif
}

template <typename T>
inline uint32_t crc32c_struct(const T& obj, std::size_t bytes_to_hash) noexcept {
    static_assert(std::is_trivially_copyable_v<T>);
    return crc32c(std::span<const std::byte>(reinterpret_cast<const std::byte*>(&obj), bytes_to_hash));
}

// Compute bitmask of changed vitals between two AstronautTelemetryFrame snapshots
inline uint16_t compute_vital_delta_mask(const AstronautTelemetryFrame& prev,
                                         const AstronautTelemetryFrame& curr) noexcept {
    uint16_t mask = 0U;
    if (prev.power_q16 != curr.power_q16)         mask |= kDeltaPower;
    if (prev.oxygen_q16 != curr.oxygen_q16)       mask |= kDeltaOxygen;
    if (prev.shielding_q16 != curr.shielding_q16) mask |= kDeltaShielding;
    if (prev.morale_q16 != curr.morale_q16)       mask |= kDeltaMorale;
    if (prev.debuff_flags != curr.debuff_flags)   mask |= kDeltaDebuffs;
    if (prev.sector_x != curr.sector_x || prev.sector_y != curr.sector_y) mask |= kDeltaSector;
    if (prev.score != curr.score)                 mask |= kDeltaScore;
    if (prev.sol != curr.sol)                     mask |= kDeltaSol;
    return mask;
}

inline void seal_telemetry_frame(AstronautTelemetryFrame& f) noexcept {
    f.reserved = 0U;
    f.crc32c = crc32c_struct(f, offsetof(AstronautTelemetryFrame, crc32c));
}

inline bool verify_telemetry_frame(const AstronautTelemetryFrame& f) noexcept {
    return f.crc32c == crc32c_struct(f, offsetof(AstronautTelemetryFrame, crc32c));
}

inline void seal_wal_record(WalTradeRecord& r) noexcept {
    r.crc32c = crc32c_struct(r, offsetof(WalTradeRecord, crc32c));
}

inline bool verify_wal_record(const WalTradeRecord& r) noexcept {
    return r.crc32c == crc32c_struct(r, offsetof(WalTradeRecord, crc32c));
}

inline void seal_br_delta(BRSectorDelta& d) noexcept {
    d.crc32c = crc32c_struct(d, offsetof(BRSectorDelta, crc32c));
}

inline void seal_metrics(EngineMetricsPayload& m) noexcept {
    m.crc32c = crc32c_struct(m, offsetof(EngineMetricsPayload, crc32c));
}

} // namespace jamt
