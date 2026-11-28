#include "jamt/epoll_reactor.hpp"
#include "jamt/ws_codec.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <sched.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

namespace jamt {

namespace {

bool set_nonblocking(int fd) noexcept {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void pin_thread_to_core(int core_id) noexcept {
#ifdef __linux__
    if (core_id < 0) return;
    cpu_set_t cpuset;
    CPU_ZERO(&cpuset);
    CPU_SET(static_cast<std::size_t>(core_id), &cpuset);
    (void)::pthread_setaffinity_np(::pthread_self(), sizeof(cpu_set_t), &cpuset);
#else
    (void)core_id;
#endif
}

std::vector<std::byte> pack_jamt_message(Opcode opcode, uint32_t seq, std::span<const std::byte> payload) {
    PacketHeader hdr{};
    hdr.magic       = kProtocolMagic;
    hdr.opcode      = static_cast<uint16_t>(opcode);
    hdr.payload_len = static_cast<uint16_t>(payload.size());
    hdr.seq         = seq;
    hdr.crc32c      = crc32c(payload);

    std::vector<std::byte> msg(sizeof(PacketHeader) + payload.size());
    std::memcpy(msg.data(), &hdr, sizeof(PacketHeader));
    if (!payload.empty()) {
        std::memcpy(msg.data() + sizeof(PacketHeader), payload.data(), payload.size());
    }
    return encode_ws_binary_frame(msg, WsOpcode::Binary);
}

} // namespace

EpollReactor::EpollReactor(uint16_t port,
                           SoAWorld& world,
                           DonkiChaosEngine& chaos,
                           SeekHandler seek_handler)
    : port_(port),
      world_(world),
      chaos_(chaos),
      seek_handler_(std::move(seek_handler)) {
    if (const char* env_secret = std::getenv("ENGINE_AUTH_SECRET")) {
        if (std::strlen(env_secret) >= 16U) auth_secret_ = env_secret;
    } else if (const char* sess_secret = std::getenv("SESSION_SECRET")) {
        if (std::strlen(sess_secret) >= 16U) auth_secret_ = sess_secret;
    }
    if (const char* env_origin = std::getenv("ENGINE_ALLOWED_ORIGIN")) {
        allowed_origin_ = env_origin;
    }
}

EpollReactor::~EpollReactor() {
    stop();
}

bool EpollReactor::start(int pin_core) {
    if (running_.exchange(true)) return true;

    listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        running_.store(false);
        return false;
    }

    int opt = 1;
    (void)::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#ifdef SO_REUSEPORT
    (void)::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt));
#endif

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(port_);

    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
        running_.store(false);
        return false;
    }

    socklen_t addrlen = sizeof(addr);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &addrlen) == 0) {
        bound_port_ = ntohs(addr.sin_port);
    }

    if (::listen(listen_fd_, 1024) < 0) {
        ::close(listen_fd_);
        listen_fd_ = -1;
        running_.store(false);
        return false;
    }

    epoll_fd_ = ::epoll_create1(EPOLL_CLOEXEC);
    wake_fd_  = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (epoll_fd_ < 0 || wake_fd_ < 0) {
        stop();
        return false;
    }

    epoll_event ev{};
    ev.events  = EPOLLIN | EPOLLET;
    ev.data.fd = listen_fd_;
    ::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, listen_fd_, &ev);

    ev.events  = EPOLLIN | EPOLLET;
    ev.data.fd = wake_fd_;
    ::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, wake_fd_, &ev);

    loop_thread_ = std::thread(&EpollReactor::event_loop, this, pin_core);
    return true;
}

void EpollReactor::stop() {
    if (!running_.exchange(false)) return;
    wake_loop();
    if (loop_thread_.joinable()) {
        loop_thread_.join();
    }
    {
        std::lock_guard<std::mutex> lk(clients_mu_);
        for (auto& [fd, _] : clients_) {
            ::close(fd);
        }
        clients_.clear();
        client_count_.store(0, std::memory_order_relaxed);
    }
    if (wake_fd_ >= 0)   { ::close(wake_fd_);   wake_fd_ = -1; }
    if (epoll_fd_ >= 0)  { ::close(epoll_fd_);  epoll_fd_ = -1; }
    if (listen_fd_ >= 0) { ::close(listen_fd_); listen_fd_ = -1; }
}

void EpollReactor::wake_loop() noexcept {
    if (wake_fd_ >= 0) {
        uint64_t one = 1;
        const ssize_t ignored = ::write(wake_fd_, &one, sizeof(one));
        (void)ignored;
    }
}

void EpollReactor::flush_all_clients_locked() {
    std::vector<int> dead;
    for (auto& [cfd, c] : clients_) {
        if (!c.send_buf.empty()) {
            const ssize_t w = ::send(cfd, c.send_buf.data(), c.send_buf.size(), MSG_NOSIGNAL);
            if (w > 0) {
                c.send_buf.erase(c.send_buf.begin(), c.send_buf.begin() + w);
            } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                dead.push_back(cfd);
            }
        }
    }
    for (int dfd : dead) {
        ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, dfd, nullptr);
        ::close(dfd);
        clients_.erase(dfd);
    }
    client_count_.store(static_cast<uint16_t>(clients_.size()), std::memory_order_relaxed);
}

void EpollReactor::flush_delayed_broadcasts() {
    if (!has_delayed_.load(std::memory_order_acquire)) return;

    const auto now = std::chrono::steady_clock::now();
    std::vector<std::vector<std::byte>> ready;
    {
        std::lock_guard<std::mutex> dlk(delayed_mu_);
        std::size_t write_idx = 0;
        for (std::size_t i = 0; i < delayed_queue_.size(); ++i) {
            if (delayed_queue_[i].release_at <= now) {
                ready.push_back(std::move(delayed_queue_[i].ws_bytes));
            } else {
                if (write_idx != i) {
                    delayed_queue_[write_idx] = std::move(delayed_queue_[i]);
                }
                ++write_idx;
            }
        }
        delayed_queue_.resize(write_idx);
        has_delayed_.store(!delayed_queue_.empty(), std::memory_order_release);
    }

    if (ready.empty()) return;

    std::lock_guard<std::mutex> lk(clients_mu_);
    for (const auto& ws_bytes : ready) {
        for (auto& [_, c] : clients_) {
            if (!c.ws_upgraded) continue;
            if (c.send_buf.size() < 65536U) {
                c.send_buf.insert(c.send_buf.end(), ws_bytes.begin(), ws_bytes.end());
            }
        }
    }
    flush_all_clients_locked();
}

void EpollReactor::reap_stale_handshakes() {
    const auto now = std::chrono::steady_clock::now();
    const auto timeout = std::chrono::milliseconds(handshake_timeout_ms_);
    std::lock_guard<std::mutex> lk(clients_mu_);
    std::vector<int> expired;
    for (const auto& [cfd, c] : clients_) {
        if (!c.ws_upgraded && (now - c.connected_at) > timeout) {
            expired.push_back(cfd);
        }
    }
    for (int dfd : expired) {
        ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, dfd, nullptr);
        ::close(dfd);
        clients_.erase(dfd);
    }
    if (!expired.empty()) {
        client_count_.store(static_cast<uint16_t>(clients_.size()), std::memory_order_relaxed);
    }
}

void EpollReactor::event_loop(int pin_core) {
    pin_thread_to_core(pin_core);

    constexpr int kMaxEvents = 128;
    epoll_event events[kMaxEvents];

    while (running_.load(std::memory_order_acquire)) {
        const int wait_ms = has_delayed_.load(std::memory_order_acquire) ? 5 : 50;
        const int n = ::epoll_wait(epoll_fd_, events, kMaxEvents, wait_ms);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        for (int i = 0; i < n; ++i) {
            const int fd = events[i].data.fd;
            const uint32_t ev = events[i].events;
            if (fd == listen_fd_) {
                accept_all();
            } else if (fd == wake_fd_) {
                uint64_t sink = 0;
                while (::read(wake_fd_, &sink, sizeof(sink)) > 0) {}
                std::lock_guard<std::mutex> lk(clients_mu_);
                flush_all_clients_locked();
            } else {
                if (ev & (EPOLLERR | EPOLLHUP)) {
                    close_client(fd);
                    continue;
                }
                if (ev & EPOLLIN) {
                    handle_read(fd);
                }
                if (ev & EPOLLOUT) {
                    handle_write(fd);
                }
            }
        }
        flush_delayed_broadcasts();
        reap_stale_handshakes();
    }
}

void EpollReactor::accept_all() {
    while (true) {
        sockaddr_in cli_addr{};
        socklen_t cli_len = sizeof(cli_addr);
        const int cfd = ::accept4(listen_fd_, reinterpret_cast<sockaddr*>(&cli_addr),
                                  &cli_len, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            break;
        }

        // Enforce hard max_connections cap before adding to epoll
        if (client_count_.load(std::memory_order_relaxed) >= max_connections_) {
            ::close(cfd);
            continue;
        }

        int nodelay = 1;
        (void)::setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
        (void)set_nonblocking(cfd);

        epoll_event ev{};
        ev.events  = EPOLLIN | EPOLLOUT | EPOLLET;
        ev.data.fd = cfd;
        if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, cfd, &ev) < 0) {
            ::close(cfd);
            continue;
        }

        std::lock_guard<std::mutex> lk(clients_mu_);
        const auto now = std::chrono::steady_clock::now();
        ClientConn conn{};
        conn.fd = cfd;
        conn.connected_at = now;
        conn.rate_window_start = now;
        conn.recv_buf.reserve(4096);
        conn.send_buf.reserve(4096);
        clients_.emplace(cfd, std::move(conn));
        client_count_.store(static_cast<uint16_t>(clients_.size()), std::memory_order_relaxed);
    }
}

void EpollReactor::close_client(int fd) {
    std::lock_guard<std::mutex> lk(clients_mu_);
    auto it = clients_.find(fd);
    if (it != clients_.end()) {
        ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
        ::close(fd);
        clients_.erase(it);
        client_count_.store(static_cast<uint16_t>(clients_.size()), std::memory_order_relaxed);
    }
}

void EpollReactor::handle_read(int fd) {
    std::lock_guard<std::mutex> lk(clients_mu_);
    auto it = clients_.find(fd);
    if (it == clients_.end()) return;
    ClientConn& client = it->second;

    auto drop_client = [&]() {
        ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
        ::close(fd);
        clients_.erase(it);
        client_count_.store(static_cast<uint16_t>(clients_.size()), std::memory_order_relaxed);
    };

    const std::size_t max_buf = client.ws_upgraded
        ? (kMaxWsPayloadBytes + 64U)
        : kMaxWsHandshakeBytes;

    std::byte tmp[4096];
    while (true) {
        const ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n > 0) {
            if (client.recv_buf.size() + static_cast<std::size_t>(n) > max_buf) {
                // Hard cap exceeded (junk stream or oversized header/frame) -> cut off immediately
                drop_client();
                return;
            }
            client.recv_buf.insert(client.recv_buf.end(), tmp, tmp + n);
        } else if (n == 0) {
            drop_client();
            return;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            drop_client();
            return;
        }
    }

    if (!client.ws_upgraded) {
        std::string_view req(reinterpret_cast<const char*>(client.recv_buf.data()), client.recv_buf.size());
        if (req.find("\r\n\r\n") == std::string_view::npos) {
            return;
        }

        // Enforce Origin check when ENGINE_ALLOWED_ORIGIN is configured
        if (!allowed_origin_.empty()) {
            const std::string origin = extract_http_header(req, "Origin");
            if (origin != allowed_origin_) {
                static constexpr std::string_view kForbidden =
                    "HTTP/1.1 403 Forbidden\r\nConnection: close\r\n\r\n";
                (void)::send(fd, kForbidden.data(), kForbidden.size(), MSG_NOSIGNAL);
                drop_client();
                return;
            }
        }

        auto resp = build_ws_handshake_response(req);
        if (!resp.has_value()) {
            drop_client();
            return;
        }

        const auto* p = reinterpret_cast<const std::byte*>(resp->data());
        client.send_buf.insert(client.send_buf.end(), p, p + resp->size());
        const std::size_t end_hdr = req.find("\r\n\r\n") + 4U;
        client.recv_buf.erase(client.recv_buf.begin(), client.recv_buf.begin() + static_cast<std::ptrdiff_t>(end_hdr));
        client.ws_upgraded = true;
        const ssize_t w = ::send(fd, client.send_buf.data(), client.send_buf.size(), MSG_NOSIGNAL);
        if (w > 0) {
            client.send_buf.erase(client.send_buf.begin(), client.send_buf.begin() + w);
        }
        return;
    }

    // Parse zero-copy WebSocket binary frames with rate limiting & frame size enforcement
    std::vector<std::byte> unmasked;
    const auto now = std::chrono::steady_clock::now();
    while (!client.recv_buf.empty()) {
        auto frame_opt = parse_ws_frame(client.recv_buf);
        if (!frame_opt.has_value()) break;

        const WsParsedFrame& f = *frame_opt;
        if (f.oversized) {
            drop_client();
            return;
        }

        // Per-client message rate limit (sliding 1-second window)
        if ((now - client.rate_window_start) >= std::chrono::seconds(1)) {
            client.rate_window_start = now;
            client.msgs_in_window = 0;
        }
        if (++client.msgs_in_window > kMaxMsgsPerSec) {
            drop_client();
            return;
        }

        if (f.opcode == WsOpcode::Close) {
            drop_client();
            return;
        } else if (f.opcode == WsOpcode::Ping) {
            unmask_ws_payload(f.payload, f.mask_key, unmasked);
            auto pong = encode_ws_binary_frame(unmasked, WsOpcode::Pong);
            client.send_buf.insert(client.send_buf.end(), pong.begin(), pong.end());
        } else if (f.opcode == WsOpcode::Binary) {
            bool ok = true;
            if (f.masked) {
                unmask_ws_payload(f.payload, f.mask_key, unmasked);
                ok = handle_binary_packet(client, unmasked);
            } else {
                ok = handle_binary_packet(client, f.payload);
            }
            if (!ok) {
                drop_client();
                return;
            }
        }

        client.recv_buf.erase(client.recv_buf.begin(),
                              client.recv_buf.begin() + static_cast<std::ptrdiff_t>(f.consumed));
    }

    if (!client.send_buf.empty()) {
        const ssize_t w = ::send(fd, client.send_buf.data(), client.send_buf.size(), MSG_NOSIGNAL);
        if (w > 0) {
            client.send_buf.erase(client.send_buf.begin(), client.send_buf.begin() + w);
        }
    }
}

void EpollReactor::handle_write(int fd) {
    std::lock_guard<std::mutex> lk(clients_mu_);
    auto it = clients_.find(fd);
    if (it == clients_.end()) return;
    ClientConn& client = it->second;
    while (!client.send_buf.empty()) {
        const ssize_t w = ::send(fd, client.send_buf.data(), client.send_buf.size(), MSG_NOSIGNAL);
        if (w > 0) {
            client.send_buf.erase(client.send_buf.begin(), client.send_buf.begin() + w);
        } else if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        } else {
            ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
            ::close(fd);
            clients_.erase(it);
            client_count_.store(static_cast<uint16_t>(clients_.size()), std::memory_order_relaxed);
            return;
        }
    }
}

void EpollReactor::enqueue_packet_locked(ClientConn& client, Opcode opcode, uint32_t seq,
                                         std::span<const std::byte> payload) {
    auto ws_frame = pack_jamt_message(opcode, seq, payload);
    client.send_buf.insert(client.send_buf.end(), ws_frame.begin(), ws_frame.end());
}

bool EpollReactor::handle_binary_packet(ClientConn& client, std::span<const std::byte> data) {
    if (data.size() < sizeof(PacketHeader)) return true;

    PacketHeader hdr{};
    std::memcpy(&hdr, data.data(), sizeof(PacketHeader));
    if (hdr.magic != kProtocolMagic) return false;
    if (data.size() < sizeof(PacketHeader) + hdr.payload_len) return true;

    const auto payload = data.subspan(sizeof(PacketHeader), hdr.payload_len);
    const auto op = static_cast<Opcode>(hdr.opcode);

    if (op == Opcode::AuthTicket && payload.size() == kAuthTicketWireSize) {
        // Wire layout: astronaut_id(4B LE) | expires_unix(8B LE) | hmac_sha256_trunc16(16B)
        const auto signed_body = payload.subspan(0, 12);
        const auto mac16       = payload.subspan(12, 16);
        if (!verify_hmac_sha256_trunc16(signed_body, auth_secret_, mac16)) {
            return false; // Invalid signature -> disconnect
        }
        uint32_t astronaut_id = 0;
        uint64_t expires_unix = 0;
        std::memcpy(&astronaut_id, payload.data(), 4);
        std::memcpy(&expires_unix, payload.data() + 4, 8);
        const uint64_t now_unix = static_cast<uint64_t>(std::time(nullptr));
        if (expires_unix < now_unix) {
            return false; // Expired ticket
        }
        client.authenticated = true;
        client.bound_astronaut_id = astronaut_id;
        return true;
    }

    if (op == Opcode::CommandOpCard && payload.size() >= sizeof(OpCardCommand)) {
        OpCardCommand op_cmd{};
        std::memcpy(&op_cmd, payload.data(), sizeof(op_cmd));
        // Enforce signed ticket & astronaut binding so a client cannot command someone else's astronaut
        if (require_command_auth_) {
            if (!client.authenticated || op_cmd.astronaut_id != client.bound_astronaut_id) {
                return true; // Silently drop unauthorized command
            }
        }
        PlayerCommand cmd{};
        cmd.astronaut_id = op_cmd.astronaut_id;
        cmd.kind         = PlayerCmdKind::PlayOpCard;
        cmd.arg0         = static_cast<uint8_t>(op_cmd.card_index);
        cmd.arg1         = op_cmd.specialty_id;
        cmd.arg2         = op_cmd.boost_mask;
        cmd.seq          = hdr.seq;
        (void)world_.cmd_ring.try_push(cmd);
    } else if (op == Opcode::NackRetransmit && payload.size() >= sizeof(NackRequest)) {
        NackRequest nack{};
        std::memcpy(&nack, payload.data(), sizeof(nack));
        AstronautTelemetryFrame clean{};
        bool found = false;
        {
            std::lock_guard<std::mutex> clk(cache_mu_);
            const auto& slot = retransmit_cache_[nack.bad_seq % kRetransmitCacheSize];
            if (slot.seq == nack.bad_seq && verify_telemetry_frame(slot)) {
                clean = slot;
                found = true;
            }
        }
        if (found) {
            seu_nacks_recovered_.fetch_add(1, std::memory_order_relaxed);
            enqueue_packet_locked(
                client, Opcode::TelemetryFrame, clean.seq,
                std::span<const std::byte>(reinterpret_cast<const std::byte*>(&clean), sizeof(clean)));
        }
    } else if (op == Opcode::SeekTick && payload.size() >= sizeof(SeekTickRequest)) {
        if (seek_handler_) {
            SeekTickRequest req{};
            std::memcpy(&req, payload.data(), sizeof(req));
            AstronautTelemetryFrame hist{};
            if (seek_handler_(req.target_tick, hist)) {
                enqueue_packet_locked(
                    client, Opcode::SeekTickReply, hdr.seq,
                    std::span<const std::byte>(reinterpret_cast<const std::byte*>(&hist), sizeof(hist)));
            }
        }
    } else if (op == Opcode::Ping) {
        enqueue_packet_locked(client, Opcode::Pong, hdr.seq, {});
    }
    return true;
}

void EpollReactor::broadcast_telemetry(const AstronautTelemetryFrame& clean_frame) {
    // Store verified clean frame in retransmit cache before DONKI chaos injection
    {
        std::lock_guard<std::mutex> clk(cache_mu_);
        retransmit_cache_[clean_frame.seq % kRetransmitCacheSize] = clean_frame;
    }

    if (client_count_.load(std::memory_order_relaxed) == 0U) return;

    const ChaosDecision fault = chaos_.evaluate_fault(clean_frame.seq);
    if (fault.shed_channel) {
        return; // G5 channel shedding
    }

    AstronautTelemetryFrame wire_frame = clean_frame;
    if (fault.inject_seu_bit) {
        // Flip 1 bit WITHOUT recomputing CRC32C so client detects SEU and sends NackRetransmit
        DonkiChaosEngine::apply_seu_bit_flip(wire_frame, fault.flipped_byte, fault.flipped_bit);
    }

    auto ws_bytes = pack_jamt_message(
        Opcode::TelemetryFrame,
        wire_frame.seq,
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(&wire_frame), sizeof(wire_frame)));

    // G1-G2 stochastic packet delay/jitter (15-40 ms): release non-blockingly in epoll loop
    if (fault.delay_ms > 0U) {
        {
            std::lock_guard<std::mutex> dlk(delayed_mu_);
            if (delayed_queue_.size() < 2048U) {
                delayed_queue_.push_back(DelayedBroadcast{
                    std::chrono::steady_clock::now() + std::chrono::milliseconds(fault.delay_ms),
                    std::move(ws_bytes),
                });
                has_delayed_.store(true, std::memory_order_release);
            }
        }
        wake_loop();
        return;
    }

    {
        std::lock_guard<std::mutex> lk(clients_mu_);
        for (auto& [_, c] : clients_) {
            if (!c.ws_upgraded) continue;
            if (c.send_buf.size() < 65536U) {
                c.send_buf.insert(c.send_buf.end(), ws_bytes.begin(), ws_bytes.end());
            }
        }
    }
    wake_loop();
}

void EpollReactor::broadcast_metrics(const EngineMetricsPayload& metrics) {
    if (client_count_.load(std::memory_order_relaxed) == 0U) return;

    auto ws_bytes = pack_jamt_message(
        Opcode::EngineMetrics,
        static_cast<uint32_t>(metrics.tick),
        std::span<const std::byte>(reinterpret_cast<const std::byte*>(&metrics), sizeof(metrics)));

    {
        std::lock_guard<std::mutex> lk(clients_mu_);
        for (auto& [_, c] : clients_) {
            if (!c.ws_upgraded) continue;
            if (c.send_buf.size() < 65536U) {
                c.send_buf.insert(c.send_buf.end(), ws_bytes.begin(), ws_bytes.end());
            }
        }
    }
    wake_loop();
}

} // namespace jamt
