#include "jamt/donki_chaos.hpp"
#include "jamt/epoll_reactor.hpp"
#include "jamt/fixed_point.hpp"
#include "jamt/flight_recorder.hpp"
#include "jamt/pg_sink.hpp"
#include "jamt/protocol.hpp"
#include "jamt/soa_world.hpp"
#include "jamt/spsc_ring.hpp"
#include "jamt/uart_bridge.hpp"
#include "jamt/wal_ledger.hpp"
#include "jamt/ws_codec.hpp"

#include <arpa/inet.h>
#include <cassert>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

#define CHECK(expr)                                                                      \
    do {                                                                                 \
        if (!(expr)) {                                                                   \
            std::fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #expr);     \
            ++g_failed;                                                                  \
            return;                                                                      \
        }                                                                                \
    } while (0)

#define RUN_TEST(fn)                                                                     \
    do {                                                                                 \
        const int before = g_failed;                                                     \
        fn();                                                                            \
        if (g_failed == before) {                                                        \
            ++g_passed;                                                                  \
            std::printf("  [PASS] %s\n", #fn);                                           \
        }                                                                                \
    } while (0)

inline uint64_t monotonic_raw_ns() noexcept {
    struct timespec ts {};
#ifdef CLOCK_MONOTONIC_RAW
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
#else
    clock_gettime(CLOCK_MONOTONIC, &ts);
#endif
    return static_cast<uint64_t>(ts.tv_sec) * 1'000'000'000ULL + static_cast<uint64_t>(ts.tv_nsec);
}

// 1. Verify Hardware CRC32C matches Software CRC32C and detects 1-bit SEU flips
void test_protocol_and_crc32c() {
    const char msg[] = "123456789";
    const auto span = std::span<const std::byte>(reinterpret_cast<const std::byte*>(msg), 9);
    // Standard Castagnoli CRC32C test vector for "123456789" is 0xE3069283
    const uint32_t hw = jamt::crc32c(span);
    const uint32_t sw = jamt::crc32c_sw(span);
    CHECK(hw == 0xE3069283U);
    CHECK(sw == 0xE3069283U);

    jamt::AstronautTelemetryFrame f{};
    f.tick = 42;
    f.astronaut_id = 7;
    f.power_q16 = 85 << 16;
    f.oxygen_q16 = 90 << 16;
    f.seq = 101;
    jamt::seal_telemetry_frame(f);
    CHECK(jamt::verify_telemetry_frame(f));

    // Inject a 1-bit SEU flip and verify CRC32C catches it
    jamt::DonkiChaosEngine::apply_seu_bit_flip(f, 24, 3);
    CHECK(!jamt::verify_telemetry_frame(f));
}

// 2. Verify Deterministic Q32.32 SoA Simulation & Mulberry32 Bit-Identity
void test_deterministic_soa_simulation() {
    jamt::SoAWorld w1(64, 0xCAFEBABEU);
    jamt::SoAWorld w2(64, 0xCAFEBABEU);
    w1.init_astronauts(64, 2);
    w2.init_astronauts(64, 2);

    for (uint32_t t = 1; t <= 40; ++t) {
        jamt::PlayerCommand c{};
        c.astronaut_id = t % 64U;
        c.kind = jamt::PlayerCmdKind::PlayOpCard;
        c.arg0 = static_cast<uint8_t>(t % jamt::kOpCardCount);
        c.arg1 = static_cast<uint8_t>(t % 4U);
        c.arg2 = 0;
        c.seq = t;
        CHECK(w1.cmd_ring.try_push(c));
        CHECK(w2.cmd_ring.try_push(c));

        w1.step_tick(t * 1000ULL);
        w2.step_tick(t * 1000ULL);
    }

    for (std::size_t i = 0; i < 64; ++i) {
        CHECK(w1.power[i] == w2.power[i]);
        CHECK(w1.oxygen[i] == w2.oxygen[i]);
        CHECK(w1.shielding[i] == w2.shielding[i]);
        CHECK(w1.score[i] == w2.score[i]);
        CHECK(w1.debuff_flags[i] == w2.debuff_flags[i]);
    }

    // Verify Battle Royale 6x6 storm shrink expanded storm_sector_mask after 40 ticks
    const auto br = w1.snapshot_br_delta(0);
    CHECK(br.shrink_stage == 2U);
    CHECK(br.storm_sector_mask != 0ULL);
}

// 3. Verify Lock-Free SPSC Ring Buffer Multi-Threaded Integrity
void test_spsc_ring_buffer() {
    jamt::SpscRingBuffer<uint64_t, 1024> ring;
    constexpr uint64_t kCount = 50000;

    std::thread producer([&]() {
        for (uint64_t i = 1; i <= kCount; ++i) {
            while (!ring.try_push(i)) {
                std::this_thread::yield();
            }
        }
    });

    uint64_t expected = 1;
    uint64_t val = 0;
    while (expected <= kCount) {
        if (ring.try_pop(val)) {
            CHECK(val == expected);
            ++expected;
        }
    }
    producer.join();
    CHECK(ring.empty_approx());
}

// 4. Verify RFC 6455 WebSocket Handshake & Zero-Copy Binary Frame Parser
void test_ws_codec_rfc6455() {
    // RFC 6455 Section 4.2.2 canonical test vector
    const std::string accept = jamt::compute_ws_accept_key("dGhlIHNhbXBsZSBub25jZQ==");
    CHECK(accept == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    const std::string req =
        "GET / HTTP/1.1\r\n"
        "Host: localhost:8080\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    auto resp = jamt::build_ws_handshake_response(req);
    CHECK(resp.has_value());
    CHECK(resp->find("101 Switching Protocols") != std::string::npos);
    CHECK(resp->find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") != std::string::npos);

    // Roundtrip binary frame encode + zero-copy parse
    std::vector<std::byte> payload(140, std::byte{0x5A});
    auto wire = jamt::encode_ws_binary_frame(payload);
    auto parsed = jamt::parse_ws_frame(wire);
    CHECK(parsed.has_value());
    CHECK(parsed->opcode == jamt::WsOpcode::Binary);
    CHECK(parsed->payload.size() == 140U);
    CHECK(parsed->consumed == wire.size());
}

// 5. Verify mmap Flight Recorder & O(log N) SEEK_TICK < 1 ms Gate
void test_mmap_flight_recorder_seek_tick() {
    const std::string path = "/tmp/jamt_test_recorder.daq";
    ::unlink(path.c_str());

    jamt::FlightRecorder rec(path, 8ULL * 1024ULL * 1024ULL); // 8 MB test slab
    CHECK(rec.open());

    constexpr uint64_t kFrames = 10000;
    for (uint64_t t = 1; t <= kFrames; ++t) {
        jamt::AstronautTelemetryFrame f{};
        f.tick = t;
        f.astronaut_id = 0;
        f.score = static_cast<uint32_t>(t * 10U);
        f.seq = static_cast<uint32_t>(t);
        jamt::seal_telemetry_frame(f);
        CHECK(rec.append(f));
    }
    CHECK(rec.record_count() == kFrames);

    const uint64_t t0 = monotonic_raw_ns();
    jamt::AstronautTelemetryFrame found{};
    CHECK(rec.seek_tick(7331, found));
    const uint64_t t1 = monotonic_raw_ns();

    CHECK(found.tick == 7331ULL);
    CHECK(found.score == 73310U);
    CHECK((t1 - t0) < 1'000'000ULL); // M3 Gate: SEEK_TICK < 1 ms
    rec.close();
    ::unlink(path.c_str());
}

// 6. Verify Crash-Safe Marketplace WAL with Real fork() + SIGKILL Recovery Test (M3 Gate)
void test_wal_sigkill_crash_recovery() {
    const std::string wal_path = "/tmp/jamt_test_sigkill.wal";
    ::unlink(wal_path.c_str());

    // Fork a child process that commits trades via fdatasync(), then gets killed by SIGKILL!
    const pid_t pid = ::fork();
    CHECK(pid >= 0);

    if (pid == 0) {
        jamt::WalLedger child_wal(wal_path);
        if (!child_wal.open_and_recover()) std::_Exit(2);
        child_wal.credit_wallet(10, 1000, true); // Buyer 10 starts with 1000 GC
        child_wal.seed_inventory(20, 5, 10, true); // Seller 20 starts with 10x item 5
        const uint32_t lid = child_wal.create_listing(20, 5, 4, 100, true); // 4x @ 100 GC
        if (lid == 0U) std::_Exit(3);
        const auto res = child_wal.execute_buy(10, lid, 3, true); // Buy 3x = 300 GC, 5% tax = 15 GC
        if (!res.ok) std::_Exit(4);

        // Abrupt SIGKILL — no destructors, no graceful close()!
        ::kill(::getpid(), SIGKILL);
        std::_Exit(0);
    }

    int status = 0;
    CHECK(::waitpid(pid, &status, 0) == pid);
    CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);

    // Recover from WAL after abrupt SIGKILL and verify zero lost Galaxy Coins or duplicated items
    jamt::WalLedger recovered(wal_path);
    CHECK(recovered.open_and_recover());
    CHECK(recovered.wallet_balance(10) == 700ULL);  // 1000 - 300
    CHECK(recovered.wallet_balance(20) == 285ULL);  // 300 - 15 (5% Colony Trade Tax)
    CHECK(recovered.total_tax_collected() == 15ULL);
    CHECK(recovered.inventory_qty(10, 5) == 3U);    // Buyer received 3
    CHECK(recovered.inventory_qty(20, 5) == 6U);    // Seller has 10 - 4 escrowed = 6 (1 left in listing)
    CHECK(recovered.cancel_listing(20, 1, true));   // Cancel returns remaining 1 item from escrow
    CHECK(recovered.inventory_qty(20, 5) == 7U);    // 6 + 1 = 7; total items conserved (3 + 7 == 10)!

    recovered.close();
    ::unlink(wal_path.c_str());
}

// 7. Verify Live epoll WebSocket Server + DONKI G4 SEU Bit-Flip Detection & NACK Retransmit (M2 Gate)
void test_epoll_ws_and_seu_nack_recovery() {
    jamt::SoAWorld world(16, 0x1234U);
    world.init_astronauts(16, 0);

    jamt::DonkiChaosEngine chaos("../src/data/donki-events.json");
    chaos.set_storm_level(4); // G4 severe storm

    jamt::EpollReactor reactor(0, world, chaos);
    CHECK(reactor.start(-1));
    const uint16_t port = reactor.bound_port();
    CHECK(port > 0);

    // Connect a raw TCP client and perform RFC 6455 WebSocket upgrade
    const int sfd = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(sfd >= 0);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    CHECK(::connect(sfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);

    const std::string upgrade =
        "GET / HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    CHECK(::send(sfd, upgrade.data(), upgrade.size(), 0) == static_cast<ssize_t>(upgrade.size()));

    char resp_buf[512]{};
    const ssize_t rn = ::recv(sfd, resp_buf, sizeof(resp_buf) - 1, 0);
    CHECK(rn > 0);
    CHECK(std::string_view(resp_buf, static_cast<std::size_t>(rn)).find("101 Switching Protocols") != std::string_view::npos);

    // Broadcast a clean telemetry frame so it lands in reactor's retransmit cache
    auto f = world.snapshot_frame(0, monotonic_raw_ns(), 777);
    reactor.broadcast_telemetry(f);

    // Send a masked NackRetransmit client frame requesting seq 777
    jamt::NackRequest nack{777, 0xDEADBEEFU};
    jamt::PacketHeader hdr{};
    hdr.magic = jamt::kProtocolMagic;
    hdr.opcode = static_cast<uint16_t>(jamt::Opcode::NackRetransmit);
    hdr.payload_len = sizeof(nack);
    hdr.seq = 1;
    hdr.crc32c = jamt::crc32c_struct(nack, sizeof(nack));

    std::vector<uint8_t> pkt(sizeof(hdr) + sizeof(nack));
    std::memcpy(pkt.data(), &hdr, sizeof(hdr));
    std::memcpy(pkt.data() + sizeof(hdr), &nack, sizeof(nack));

    // Wrap as masked client WebSocket binary frame
    const uint8_t mask[4] = {0x12, 0x34, 0x56, 0x78};
    std::vector<uint8_t> ws_cli;
    ws_cli.push_back(0x82); // FIN + Binary
    ws_cli.push_back(static_cast<uint8_t>(0x80 | pkt.size()));
    ws_cli.insert(ws_cli.end(), mask, mask + 4);
    for (std::size_t i = 0; i < pkt.size(); ++i) {
        ws_cli.push_back(pkt[i] ^ mask[i & 3U]);
    }
    CHECK(::send(sfd, ws_cli.data(), ws_cli.size(), 0) == static_cast<ssize_t>(ws_cli.size()));

    // Wait briefly for epoll reactor to process NACK and increment seu_nacks_recovered
    for (int i = 0; i < 40 && reactor.seu_nacks_recovered() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(reactor.seu_nacks_recovered() >= 1U);

    ::close(sfd);
    reactor.stop();
}

// 8. Verify TM4C123G Tiva-C RGB LED Threshold Mapping & PgColdSink Spool
void test_uart_led_and_pg_sink() {
    CHECK(jamt::UartBridge::compute_rgb_mask(80, 0) == 0x04U); // GREEN nominal
    CHECK(jamt::UartBridge::compute_rgb_mask(25, 1) == 0x02U); // BLUE low O2
    CHECK(jamt::UartBridge::compute_rgb_mask(90, 4) == 0x01U); // RED G4 radiation

    const std::string spool = "/tmp/jamt_test_pg_spool.ndjson";
    ::unlink(spool.c_str());
    jamt::PgColdSink sink("", spool, 64);
    sink.start(-1);
    jamt::ColdSyncEvent ev{};
    ev.kind = jamt::ColdSyncKind::WalletCompaction;
    ev.player_id = "cadet-01";
    ev.value_a = 1250;
    CHECK(sink.enqueue(ev));
    for (int i = 0; i < 30 && sink.flushed_count() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    CHECK(sink.flushed_count() == 1ULL);
    sink.stop();
    ::unlink(spool.c_str());
}

// 9. Verify G1-G2 Stochastic Jitter Delivery Queue in EpollReactor
void test_epoll_g2_jitter_delivery() {
    jamt::SoAWorld world(8, 0x5678U);
    world.init_astronauts(8, 0);

    jamt::DonkiChaosEngine chaos("../src/data/donki-events.json");
    chaos.set_storm_level(2); // G2 moderate storm -> 15-40ms stochastic jitter

    jamt::EpollReactor reactor(0, world, chaos);
    CHECK(reactor.start(-1));
    const uint16_t port = reactor.bound_port();
    CHECK(port > 0);

    const int sfd = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(sfd >= 0);

    timeval tv{};
    tv.tv_sec = 1;
    (void)::setsockopt(sfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    CHECK(::connect(sfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);

    const std::string upgrade =
        "GET / HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    CHECK(::send(sfd, upgrade.data(), upgrade.size(), 0) == static_cast<ssize_t>(upgrade.size()));

    char resp_buf[512]{};
    CHECK(::recv(sfd, resp_buf, sizeof(resp_buf) - 1, 0) > 0);

    // Broadcast 12 frames under G2 (50% jitter probability) and verify all arrive cleanly
    for (uint32_t s = 1; s <= 12; ++s) {
        auto frame = world.snapshot_frame(0, monotonic_raw_ns(), s);
        reactor.broadcast_telemetry(frame);
    }

    // Receive at least 1 complete WebSocket binary frame (2-byte header + 16B PacketHeader + 64B payload = 82 bytes)
    std::vector<std::byte> rx;
    std::byte tmp[1024];
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
    while (rx.size() < 82U * 12U && std::chrono::steady_clock::now() < deadline) {
        const ssize_t n = ::recv(sfd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            rx.insert(rx.end(), tmp, tmp + n);
        } else {
            break;
        }
    }
    CHECK(rx.size() >= 82U * 12U);

    // Verify first parsed frame decodes cleanly with valid CRC32C
    auto parsed = jamt::parse_ws_frame(rx);
    CHECK(parsed.has_value());
    CHECK(parsed->payload.size() == sizeof(jamt::PacketHeader) + sizeof(jamt::AstronautTelemetryFrame));
    jamt::AstronautTelemetryFrame decoded{};
    std::memcpy(&decoded, parsed->payload.data() + sizeof(jamt::PacketHeader), sizeof(decoded));
    CHECK(jamt::verify_telemetry_frame(decoded));

    ::close(sfd);
    reactor.stop();
}

// 10. Verify Phase 5 Hardening: Junk-Stream Cutoff & Signed AuthTicket Astronaut Binding
void test_epoll_hardening_and_auth_ticket() {
    jamt::SoAWorld world(16, 0x9999U);
    world.init_astronauts(16, 0);

    jamt::DonkiChaosEngine chaos("../src/data/donki-events.json");
    chaos.set_storm_level(0);

    jamt::EpollReactor reactor(0, world, chaos);
    reactor.set_auth_secret("unit-test-shared-hmac-secret-123456");
    reactor.set_require_command_auth(true);
    CHECK(reactor.start(-1));
    const uint16_t port = reactor.bound_port();
    CHECK(port > 0);

    auto connect_raw = [&]() -> int {
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            ::close(fd);
            return -1;
        }
        return fd;
    };

    // (a) Oversized junk stream (> 8 KB pre-upgrade) must be cut off immediately
    {
        const int junk_fd = connect_raw();
        CHECK(junk_fd >= 0);
        std::vector<char> junk(16384, 'X');
        (void)::send(junk_fd, junk.data(), junk.size(), MSG_NOSIGNAL);
        for (int i = 0; i < 30 && reactor.connected_clients() > 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(reactor.connected_clients() == 0U);
        ::close(junk_fd);
    }

    // (b) Valid WebSocket upgrade + HMAC-SHA256 AuthTicket binds connection to astronaut 5
    {
        const int sfd = connect_raw();
        CHECK(sfd >= 0);
        const std::string upgrade =
            "GET / HTTP/1.1\r\n"
            "Host: 127.0.0.1\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n";
        CHECK(::send(sfd, upgrade.data(), upgrade.size(), 0) == static_cast<ssize_t>(upgrade.size()));
        char resp_buf[256]{};
        CHECK(::recv(sfd, resp_buf, sizeof(resp_buf) - 1, 0) > 0);

        auto send_masked_pkt = [&](jamt::Opcode op, const void* payload_ptr, uint16_t payload_len) {
            jamt::PacketHeader hdr{};
            hdr.magic = jamt::kProtocolMagic;
            hdr.opcode = static_cast<uint16_t>(op);
            hdr.payload_len = payload_len;
            hdr.seq = 1;
            hdr.crc32c = jamt::crc32c(std::span<const std::byte>(
                reinterpret_cast<const std::byte*>(payload_ptr), payload_len));

            std::vector<uint8_t> pkt(sizeof(hdr) + payload_len);
            std::memcpy(pkt.data(), &hdr, sizeof(hdr));
            std::memcpy(pkt.data() + sizeof(hdr), payload_ptr, payload_len);

            const uint8_t mask[4] = {0xAA, 0xBB, 0xCC, 0xDD};
            std::vector<uint8_t> ws;
            ws.push_back(0x82);
            ws.push_back(static_cast<uint8_t>(0x80 | pkt.size()));
            ws.insert(ws.end(), mask, mask + 4);
            for (std::size_t i = 0; i < pkt.size(); ++i) {
                ws.push_back(pkt[i] ^ mask[i & 3U]);
            }
            (void)::send(sfd, ws.data(), ws.size(), MSG_NOSIGNAL);
        };

        // 1. Unauthenticated CommandOpCard for astronaut 7 -> must be ignored (cmd_ring stays empty)
        jamt::OpCardCommand bad_cmd{7, 0, 0, 0};
        send_masked_pkt(jamt::Opcode::CommandOpCard, &bad_cmd, sizeof(bad_cmd));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        CHECK(world.cmd_ring.empty_approx());

        // 2. Authenticate with signed 28-byte HMAC-SHA256 AuthTicket for astronaut 5
        std::array<std::byte, jamt::kAuthTicketWireSize> ticket{};
        const uint32_t astro_id = 5U;
        const uint64_t exp_unix = static_cast<uint64_t>(std::time(nullptr)) + 60ULL;
        std::memcpy(ticket.data(), &astro_id, 4);
        std::memcpy(ticket.data() + 4, &exp_unix, 8);
        const auto mac = jamt::compute_hmac_sha256_trunc16(
            std::span<const std::byte>(ticket.data(), 12),
            "unit-test-shared-hmac-secret-123456");
        std::memcpy(ticket.data() + 12, mac.data(), 16);
        send_masked_pkt(jamt::Opcode::AuthTicket, ticket.data(), static_cast<uint16_t>(ticket.size()));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));

        // 3. Cross-astronaut CommandOpCard for astronaut 7 -> still rejected!
        send_masked_pkt(jamt::Opcode::CommandOpCard, &bad_cmd, sizeof(bad_cmd));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        CHECK(world.cmd_ring.empty_approx());

        // 4. Authorized CommandOpCard for bound astronaut 5 -> accepted into cmd_ring!
        jamt::OpCardCommand good_cmd{5, 2, 1, 0};
        send_masked_pkt(jamt::Opcode::CommandOpCard, &good_cmd, sizeof(good_cmd));
        for (int i = 0; i < 30 && world.cmd_ring.empty_approx(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(!world.cmd_ring.empty_approx());
        jamt::PlayerCommand popped{};
        CHECK(world.cmd_ring.try_pop(popped));
        CHECK(popped.astronaut_id == 5U);

        ::close(sfd);
    }

    reactor.stop();
}

} // namespace

int main() {
    std::printf("================================================================\n");
    std::printf("  JAMT-TESTS | C++20 Unit, Protocol, SEU NACK & SIGKILL Suite\n");
    std::printf("================================================================\n");

    RUN_TEST(test_protocol_and_crc32c);
    RUN_TEST(test_deterministic_soa_simulation);
    RUN_TEST(test_spsc_ring_buffer);
    RUN_TEST(test_ws_codec_rfc6455);
    RUN_TEST(test_mmap_flight_recorder_seek_tick);
    RUN_TEST(test_wal_sigkill_crash_recovery);
    RUN_TEST(test_epoll_ws_and_seu_nack_recovery);
    RUN_TEST(test_uart_led_and_pg_sink);
    RUN_TEST(test_epoll_g2_jitter_delivery);
    RUN_TEST(test_epoll_hardening_and_auth_ticket);

    std::printf("----------------------------------------------------------------\n");
    std::printf("  Results: %d passed, %d failed\n", g_passed, g_failed);
    std::printf("================================================================\n");
    return (g_failed == 0) ? 0 : 1;
}
