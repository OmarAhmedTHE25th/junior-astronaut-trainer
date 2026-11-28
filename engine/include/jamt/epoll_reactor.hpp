#pragma once

#include "jamt/donki_chaos.hpp"
#include "jamt/protocol.hpp"
#include "jamt/soa_world.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace jamt {

// Forward declaration for SEEK_TICK replay integration
class FlightRecorder;

// ============================================================================
// Edge-Triggered Linux epoll Binary WebSocket Reactor (Core 0)
// Supports SO_REUSEPORT, EPOLLET, RFC 6455 binary frames (opcode 0x02),
// DONKI G1-G2 stochastic jitter queue, G3-G4 SEU bit-flip injection + NACK
// retransmission cache, and SEEK_TICK replay.
//
// Concurrency boundary:
//   - Inbound commands/hazards (cmd_ring, hazard_ring) and storage (recorder_ring)
//     are lock-free SPSC rings.
//   - Outbound multi-client fan-out (clients_ / delayed_queue_) is mutex-guarded.
// ============================================================================
class EpollReactor {
public:
    using SeekHandler = std::function<bool(uint64_t target_tick, AstronautTelemetryFrame& out)>;

    EpollReactor(uint16_t port,
                 SoAWorld& world,
                 DonkiChaosEngine& chaos,
                 SeekHandler seek_handler = nullptr);
    ~EpollReactor();

    bool start(int pin_core = 0);
    void stop();

    // Thread-safe broadcast of a 64-byte telemetry frame (subject to DONKI chaos)
    void broadcast_telemetry(const AstronautTelemetryFrame& clean_frame);

    // Thread-safe broadcast of 64-byte live engine kernel/latency metrics
    void broadcast_metrics(const EngineMetricsPayload& metrics);

    [[nodiscard]] uint16_t connected_clients() const noexcept {
        return client_count_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] uint32_t seu_nacks_recovered() const noexcept {
        return seu_nacks_recovered_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] uint16_t bound_port() const noexcept { return bound_port_; }

    // Configure security hardening limits (defaults are production-safe)
    void set_allowed_origin(std::string origin) { allowed_origin_ = std::move(origin); }
    void set_auth_secret(std::string secret)    { auth_secret_ = std::move(secret); }
    void set_require_command_auth(bool req)     { require_command_auth_ = req; }
    void set_max_connections(std::size_t cap)   { max_connections_ = cap; }
    void set_handshake_timeout_ms(uint32_t ms)  { handshake_timeout_ms_ = ms; }

private:
    struct ClientConn {
        int                                   fd = -1;
        bool                                  ws_upgraded = false;
        bool                                  authenticated = false;
        uint32_t                              bound_astronaut_id = 0;
        std::chrono::steady_clock::time_point connected_at{};
        std::chrono::steady_clock::time_point rate_window_start{};
        uint32_t                              msgs_in_window = 0;
        std::vector<std::byte>                recv_buf;
        std::vector<std::byte>                send_buf;
    };

    struct DelayedBroadcast {
        std::chrono::steady_clock::time_point release_at;
        std::vector<std::byte>                ws_bytes;
    };

    static constexpr std::size_t kRetransmitCacheSize = 256;
    static constexpr uint32_t    kMaxMsgsPerSec       = 60;

    void event_loop(int pin_core);
    void accept_all();
    void handle_read(int fd);
    void handle_write(int fd);
    void reap_stale_handshakes();
    void flush_delayed_broadcasts();
    void flush_all_clients_locked();
    void close_client(int fd);
    bool handle_binary_packet(ClientConn& client, std::span<const std::byte> payload);
    void enqueue_packet_locked(ClientConn& client, Opcode opcode, uint32_t seq,
                               std::span<const std::byte> payload);
    void wake_loop() noexcept;

    uint16_t          port_;
    uint16_t          bound_port_ = 0;
    SoAWorld&         world_;
    DonkiChaosEngine& chaos_;
    SeekHandler       seek_handler_;

    std::string       allowed_origin_;
    std::string       auth_secret_ = "jat-local-dev-only-session-secret-do-not-use-in-prod";
    bool              require_command_auth_ = true;
    std::size_t       max_connections_ = 1024U;
    uint32_t          handshake_timeout_ms_ = 5000U;

    int listen_fd_ = -1;
    int epoll_fd_  = -1;
    int wake_fd_   = -1;

    std::atomic<bool>     running_{false};
    std::atomic<uint16_t> client_count_{0};
    std::atomic<uint32_t> seu_nacks_recovered_{0};
    std::thread           loop_thread_;

    std::mutex                          clients_mu_;
    std::unordered_map<int, ClientConn> clients_;

    // G1-G2 stochastic jitter queue (non-blocking delayed release in epoll loop)
    std::mutex                    delayed_mu_;
    std::vector<DelayedBroadcast> delayed_queue_;
    std::atomic<bool>             has_delayed_{false};

    // Clean frame ring cache for instant NACK retransmission after DONKI SEU flips
    std::mutex                                                      cache_mu_;
    std::array<AstronautTelemetryFrame, kRetransmitCacheSize>       retransmit_cache_{};
};

} // namespace jamt
