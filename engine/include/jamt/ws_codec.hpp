#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace jamt {

enum class WsOpcode : uint8_t {
    Continuation = 0x0,
    Text         = 0x1,
    Binary       = 0x2,
    Close        = 0x8,
    Ping         = 0x9,
    Pong         = 0xA,
};

inline constexpr std::size_t kMaxWsHandshakeBytes = 8192U;
inline constexpr std::size_t kMaxWsPayloadBytes   = 4096U;

struct WsParsedFrame {
    WsOpcode                   opcode = WsOpcode::Binary;
    bool                       fin = true;
    bool                       masked = false;
    bool                       oversized = false; // True if payload_len > kMaxWsPayloadBytes
    uint8_t                    mask_key[4] = {0, 0, 0, 0};
    std::span<const std::byte> payload;      // Zero-copy view into caller's recv buffer
    std::size_t                consumed = 0; // Total wire bytes consumed
};

// RFC 6455 SHA-1 + Base64 Sec-WebSocket-Accept key computation
std::string compute_ws_accept_key(std::string_view client_key);

// Extract Origin header value from an HTTP Upgrade request (empty if absent)
std::string extract_http_header(std::string_view http_request, std::string_view header_name);

// Verify HMAC-SHA256 truncated-16 ticket issued by Next.js /api/auth/engine-ticket
bool verify_hmac_sha256_trunc16(std::span<const std::byte> data,
                                std::string_view secret,
                                std::span<const std::byte> expected_mac16) noexcept;

// Compute HMAC-SHA256 truncated to 16 bytes (used in tests & ticket verification)
std::array<uint8_t, 16> compute_hmac_sha256_trunc16(std::span<const std::byte> data,
                                                    std::string_view secret) noexcept;

// Parse HTTP Upgrade request and build HTTP 101 Switching Protocols response
std::optional<std::string> build_ws_handshake_response(std::string_view http_request);

// Zero-copy WebSocket frame header/slice parser over std::span<const std::byte>
// Returns std::nullopt if more bytes are needed.
std::optional<WsParsedFrame> parse_ws_frame(std::span<const std::byte> wire_buf) noexcept;

// Unmask payload in-place or into a scratch buffer (client->server frames are masked per RFC 6455)
void unmask_ws_payload(std::span<const std::byte> masked_payload,
                       const uint8_t mask_key[4],
                       std::vector<std::byte>& out);

// Encode an unmasked server->client binary frame (opcode 0x02)
std::vector<std::byte> encode_ws_binary_frame(std::span<const std::byte> payload,
                                              WsOpcode opcode = WsOpcode::Binary);

} // namespace jamt
