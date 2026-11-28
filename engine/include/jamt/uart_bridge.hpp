#pragma once

#include "jamt/protocol.hpp"
#include "jamt/soa_world.hpp"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

namespace jamt {

// ============================================================================
// TM4C123G Tiva-C LaunchPad UART Life-Support Bridge (/dev/ttyACM0 @ 115200)
// Uses identical CRC32C binary framing:
//   TX (Host -> Tiva-C): RGB LED state (Green nominal, Blue low O2, Red rad alert)
//   RX (Tiva-C -> Host): SW1 hardware interrupt -> Emergency O2 Scrubber
//                        SW2 hardware interrupt -> Emergency Shield Overdrive
// ============================================================================
struct alignas(4) UartLedPacket {
    uint32_t magic;       // 0x4A414D54
    uint8_t  rgb_mask;    // bit 0 = RED, bit 1 = BLUE, bit 2 = GREEN (TM4C Port F PF1/PF2/PF3)
    uint8_t  o2_pct;      // 0..100
    uint8_t  rad_level;   // 0..5 (DONKI G-scale)
    uint8_t  reserved;
    uint32_t crc32c;      // CRC32C over bytes [0..8)
};
static_assert(sizeof(UartLedPacket) == 12, "UartLedPacket must be 12 bytes");

struct alignas(4) UartButtonPacket {
    uint32_t magic;       // 0x4A414D54
    uint8_t  sw_mask;     // bit 0 = SW1 (PF4 Scrubber), bit 1 = SW2 (PF0 Shield)
    uint8_t  reserved[3];
    uint32_t crc32c;      // CRC32C over bytes [0..8)
};
static_assert(sizeof(UartButtonPacket) == 12, "UartButtonPacket must be 12 bytes");

class UartBridge {
public:
    explicit UartBridge(std::string device_path = "/dev/ttyACM0");
    ~UartBridge();

    // Attempts to open /dev/ttyACM0 at 115200 8N1; degrades gracefully if board is unplugged
    bool start(SoAWorld& world, uint32_t target_astronaut_id = 0);
    void stop();

    // Drive LaunchPad RGB LEDs based on O2% and DONKI radiation level
    bool push_vitals(uint8_t o2_pct, uint8_t rad_level) noexcept;

    [[nodiscard]] bool is_connected() const noexcept {
        return connected_.load(std::memory_order_acquire);
    }

    // Pure helper for unit testing LED threshold mapping
    static uint8_t compute_rgb_mask(uint8_t o2_pct, uint8_t rad_level) noexcept;

private:
    void rx_loop(SoAWorld* world, uint32_t astronaut_id);

    std::string       device_path_;
    int               fd_ = -1;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::thread       rx_thread_;
};

} // namespace jamt
