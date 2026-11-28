#include "jamt/uart_bridge.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

namespace jamt {

UartBridge::UartBridge(std::string device_path)
    : device_path_(std::move(device_path)) {}

UartBridge::~UartBridge() {
    stop();
}

uint8_t UartBridge::compute_rgb_mask(uint8_t o2_pct, uint8_t rad_level) noexcept {
    // TM4C123G Port F RGB mapping: bit 0 = RED (PF1), bit 1 = BLUE (PF2), bit 2 = GREEN (PF3)
    if (rad_level >= 3U) {
        return 0x01U; // RED alert for G3+ solar radiation storm
    }
    if (o2_pct < 35U) {
        return 0x02U; // BLUE alert for low cabin oxygen
    }
    return 0x04U;     // GREEN nominal life support
}

bool UartBridge::start(SoAWorld& world, uint32_t target_astronaut_id) {
    if (running_.exchange(true)) return connected_.load();

    fd_ = ::open(device_path_.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd_ < 0) {
        connected_.store(false, std::memory_order_release);
        running_.store(false);
        return false;
    }

    termios tty{};
    if (::tcgetattr(fd_, &tty) == 0) {
        ::cfsetispeed(&tty, B115200);
        ::cfsetospeed(&tty, B115200);
        tty.c_cflag = (tty.c_cflag & ~CSIZE) | CS8;
        tty.c_cflag |= (CLOCAL | CREAD);
        tty.c_cflag &= ~(PARENB | PARODD | CSTOPB | CRTSCTS);
        tty.c_iflag &= ~(IXON | IXOFF | IXANY | ICRNL);
        tty.c_lflag = 0;
        tty.c_oflag = 0;
        tty.c_cc[VMIN]  = 0;
        tty.c_cc[VTIME] = 1;
        (void)::tcsetattr(fd_, TCSANOW, &tty);
    }

    connected_.store(true, std::memory_order_release);
    rx_thread_ = std::thread(&UartBridge::rx_loop, this, &world, target_astronaut_id);
    return true;
}

void UartBridge::stop() {
    if (!running_.exchange(false)) return;
    if (rx_thread_.joinable()) {
        rx_thread_.join();
    }
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    connected_.store(false, std::memory_order_release);
}

bool UartBridge::push_vitals(uint8_t o2_pct, uint8_t rad_level) noexcept {
    if (fd_ < 0 || !connected_.load(std::memory_order_acquire)) return false;

    UartLedPacket pkt{};
    pkt.magic     = kProtocolMagic;
    pkt.rgb_mask  = compute_rgb_mask(o2_pct, rad_level);
    pkt.o2_pct    = o2_pct;
    pkt.rad_level = rad_level;
    pkt.reserved  = 0;
    pkt.crc32c    = crc32c_struct(pkt, offsetof(UartLedPacket, crc32c));

    const ssize_t w = ::write(fd_, &pkt, sizeof(pkt));
    return w == static_cast<ssize_t>(sizeof(pkt));
}

void UartBridge::rx_loop(SoAWorld* world, uint32_t astronaut_id) {
    UartButtonPacket pkt{};
    uint32_t seq = 0;

    while (running_.load(std::memory_order_acquire)) {
        const ssize_t r = ::read(fd_, &pkt, sizeof(pkt));
        if (r == static_cast<ssize_t>(sizeof(pkt))) {
            const uint32_t expected = crc32c_struct(pkt, offsetof(UartButtonPacket, crc32c));
            if (pkt.magic == kProtocolMagic && pkt.crc32c == expected) {
                if (pkt.sw_mask & 0x01U) {
                    PlayerCommand cmd{};
                    cmd.astronaut_id = astronaut_id;
                    cmd.kind         = PlayerCmdKind::UartScrubber;
                    cmd.seq          = ++seq;
                    (void)world->cmd_ring.try_push(cmd);
                }
                if (pkt.sw_mask & 0x02U) {
                    PlayerCommand cmd{};
                    cmd.astronaut_id = astronaut_id;
                    cmd.kind         = PlayerCmdKind::UartShield;
                    cmd.seq          = ++seq;
                    (void)world->cmd_ring.try_push(cmd);
                }
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
}

} // namespace jamt
