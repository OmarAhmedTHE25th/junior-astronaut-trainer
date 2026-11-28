#include "jamt/ws_codec.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>

namespace jamt {

namespace {

// Self-contained RFC 3174 SHA-1 implementation for RFC 6455 WebSocket handshake
std::array<uint8_t, 20> sha1(std::string_view input) {
    uint32_t h0 = 0x67452301U;
    uint32_t h1 = 0xEFCDAB89U;
    uint32_t h2 = 0x98BADCFEU;
    uint32_t h3 = 0x10325476U;
    uint32_t h4 = 0xC3D2E1F0U;

    const uint64_t bit_len = static_cast<uint64_t>(input.size()) * 8ULL;
    std::vector<uint8_t> msg(input.begin(), input.end());
    msg.push_back(0x80U);
    while ((msg.size() % 64U) != 56U) {
        msg.push_back(0x00U);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFU));
    }

    auto rol = [](uint32_t v, unsigned int bits) noexcept -> uint32_t {
        return (v << bits) | (v >> (32U - bits));
    };

    for (std::size_t chunk = 0; chunk < msg.size(); chunk += 64U) {
        uint32_t w[80]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(msg[chunk + i * 4 + 0]) << 24U) |
                   (static_cast<uint32_t>(msg[chunk + i * 4 + 1]) << 16U) |
                   (static_cast<uint32_t>(msg[chunk + i * 4 + 2]) <<  8U) |
                   (static_cast<uint32_t>(msg[chunk + i * 4 + 3]));
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }

        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999U;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1U;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCU;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6U;
            }
            const uint32_t temp = rol(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rol(b, 30);
            b = a;
            a = temp;
        }
        h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
    }

    std::array<uint8_t, 20> digest{};
    const uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        digest[i * 4 + 0] = static_cast<uint8_t>((hs[i] >> 24U) & 0xFFU);
        digest[i * 4 + 1] = static_cast<uint8_t>((hs[i] >> 16U) & 0xFFU);
        digest[i * 4 + 2] = static_cast<uint8_t>((hs[i] >>  8U) & 0xFFU);
        digest[i * 4 + 3] = static_cast<uint8_t>((hs[i] >>  0U) & 0xFFU);
    }
    return digest;
}

std::string base64_encode(const uint8_t* data, std::size_t len) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (std::size_t i = 0; i < len; i += 3) {
        const uint32_t n =
            (static_cast<uint32_t>(data[i]) << 16U) |
            ((i + 1 < len ? static_cast<uint32_t>(data[i + 1]) : 0U) << 8U) |
            (i + 2 < len ? static_cast<uint32_t>(data[i + 2]) : 0U);
        out.push_back(kTable[(n >> 18U) & 0x3FU]);
        out.push_back(kTable[(n >> 12U) & 0x3FU]);
        out.push_back((i + 1 < len) ? kTable[(n >> 6U) & 0x3FU] : '=');
        out.push_back((i + 2 < len) ? kTable[n & 0x3FU] : '=');
    }
    return out;
}

} // namespace

std::string compute_ws_accept_key(std::string_view client_key) {
    static constexpr std::string_view kGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::string combined;
    combined.reserve(client_key.size() + kGuid.size());
    combined.append(client_key);
    combined.append(kGuid);
    const auto digest = sha1(combined);
    return base64_encode(digest.data(), digest.size());
}

std::optional<std::string> build_ws_handshake_response(std::string_view http_request) {
    if (http_request.find("\r\n\r\n") == std::string_view::npos) {
        return std::nullopt;
    }

    // Case-insensitive search for "sec-websocket-key:"
    std::string lower(http_request.size(), '\0');
    std::transform(http_request.begin(), http_request.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    const std::size_t pos = lower.find("sec-websocket-key:");
    if (pos == std::string::npos) {
        return std::nullopt;
    }
    std::size_t val_start = pos + 18U;
    while (val_start < http_request.size() &&
           (http_request[val_start] == ' ' || http_request[val_start] == '\t')) {
        ++val_start;
    }
    const std::size_t val_end = http_request.find("\r\n", val_start);
    if (val_end == std::string_view::npos) {
        return std::nullopt;
    }
    std::string_view key = http_request.substr(val_start, val_end - val_start);
    while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) {
        key.remove_suffix(1);
    }

    const std::string accept = compute_ws_accept_key(key);
    std::string resp;
    resp.reserve(160);
    resp += "HTTP/1.1 101 Switching Protocols\r\n";
    resp += "Upgrade: websocket\r\n";
    resp += "Connection: Upgrade\r\n";
    resp += "Sec-WebSocket-Accept: ";
    resp += accept;
    resp += "\r\n\r\n";
    return resp;
}

std::optional<WsParsedFrame> parse_ws_frame(std::span<const std::byte> wire_buf) noexcept {
    if (wire_buf.size() < 2U) return std::nullopt;

    const uint8_t b0 = static_cast<uint8_t>(wire_buf[0]);
    const uint8_t b1 = static_cast<uint8_t>(wire_buf[1]);

    WsParsedFrame f{};
    f.fin    = (b0 & 0x80U) != 0U;
    f.opcode = static_cast<WsOpcode>(b0 & 0x0FU);
    f.masked = (b1 & 0x80U) != 0U;

    uint64_t payload_len = static_cast<uint64_t>(b1 & 0x7FU);
    std::size_t offset = 2U;

    if (payload_len == 126U) {
        if (wire_buf.size() < offset + 2U) return std::nullopt;
        payload_len = (static_cast<uint64_t>(static_cast<uint8_t>(wire_buf[offset])) << 8U) |
                       static_cast<uint64_t>(static_cast<uint8_t>(wire_buf[offset + 1U]));
        offset += 2U;
    } else if (payload_len == 127U) {
        if (wire_buf.size() < offset + 8U) return std::nullopt;
        payload_len = 0;
        for (int i = 0; i < 8; ++i) {
            payload_len = (payload_len << 8U) |
                          static_cast<uint64_t>(static_cast<uint8_t>(wire_buf[offset + i]));
        }
        offset += 8U;
    }

    if (f.masked) {
        if (wire_buf.size() < offset + 4U) return std::nullopt;
        for (int i = 0; i < 4; ++i) {
            f.mask_key[i] = static_cast<uint8_t>(wire_buf[offset + i]);
        }
        offset += 4U;
    }

    // Hard cap on frame payload size so abusive clients cannot exhaust memory
    if (payload_len > kMaxWsPayloadBytes) {
        f.oversized = true;
        f.consumed = wire_buf.size();
        return f;
    }

    if (payload_len > wire_buf.size() - offset) {
        return std::nullopt;
    }

    f.payload  = wire_buf.subspan(offset, static_cast<std::size_t>(payload_len));
    f.consumed = offset + static_cast<std::size_t>(payload_len);
    return f;
}

void unmask_ws_payload(std::span<const std::byte> masked_payload,
                       const uint8_t mask_key[4],
                       std::vector<std::byte>& out) {
    out.resize(masked_payload.size());
    for (std::size_t i = 0; i < masked_payload.size(); ++i) {
        out[i] = static_cast<std::byte>(
            static_cast<uint8_t>(masked_payload[i]) ^ mask_key[i & 3U]);
    }
}

std::vector<std::byte> encode_ws_binary_frame(std::span<const std::byte> payload,
                                              WsOpcode opcode) {
    std::vector<std::byte> out;
    const std::size_t len = payload.size();
    std::size_t header_len = 2U;
    if (len >= 126U && len <= 65535U) {
        header_len += 2U;
    } else if (len > 65535U) {
        header_len += 8U;
    }
    out.resize(header_len + len);
    out[0] = static_cast<std::byte>(0x80U | static_cast<uint8_t>(opcode));

    if (len < 126U) {
        out[1] = static_cast<std::byte>(len);
    } else if (len <= 65535U) {
        out[1] = static_cast<std::byte>(126U);
        out[2] = static_cast<std::byte>((len >> 8U) & 0xFFU);
        out[3] = static_cast<std::byte>(len & 0xFFU);
    } else {
        out[1] = static_cast<std::byte>(127U);
        for (int i = 0; i < 8; ++i) {
            out[2 + i] = static_cast<std::byte>((static_cast<uint64_t>(len) >> ((7 - i) * 8)) & 0xFFU);
        }
    }

    if (len > 0U) {
        std::memcpy(out.data() + header_len, payload.data(), len);
    }
    return out;
}

std::string extract_http_header(std::string_view http_request, std::string_view header_name) {
    std::string lower_req(http_request.size(), '\0');
    std::transform(http_request.begin(), http_request.end(), lower_req.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    std::string needle;
    needle.reserve(header_name.size() + 1U);
    for (char c : header_name) {
        needle.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    needle.push_back(':');

    const std::size_t pos = lower_req.find(needle);
    if (pos == std::string::npos) return {};
    std::size_t start = pos + needle.size();
    while (start < http_request.size() && (http_request[start] == ' ' || http_request[start] == '\t')) {
        ++start;
    }
    const std::size_t end = http_request.find("\r\n", start);
    if (end == std::string_view::npos) return {};
    std::string_view val = http_request.substr(start, end - start);
    while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) {
        val.remove_suffix(1);
    }
    return std::string(val);
}

namespace {

// Self-contained FIPS 180-4 SHA-256 for HMAC-SHA256 AuthTicket verification
std::array<uint8_t, 32> sha256(const uint8_t* data, std::size_t len) noexcept {
    static constexpr uint32_t kK[64] = {
        0x428a2f98U,0x71374491U,0xb5c0fbcfU,0xe9b5dba5U,0x3956c25bU,0x59f111f1U,0x923f82a4U,0xab1c5ed5U,
        0xd807aa98U,0x12835b01U,0x243185beU,0x550c7dc3U,0x72be5d74U,0x80deb1feU,0x9bdc06a7U,0xc19bf174U,
        0xe49b69c1U,0xefbe4786U,0x0fc19dc6U,0x240ca1ccU,0x2de92c6fU,0x4a7484aaU,0x5cb0a9dcU,0x76f988daU,
        0x983e5152U,0xa831c66dU,0xb00327c8U,0xbf597fc7U,0xc6e00bf3U,0xd5a79147U,0x06ca6351U,0x14292967U,
        0x27b70a85U,0x2e1b2138U,0x4d2c6dfcU,0x53380d13U,0x650a7354U,0x766a0abbU,0x81c2c92eU,0x92722c85U,
        0xa2bfe8a1U,0xa81a664bU,0xc24b8b70U,0xc76c51a3U,0xd192e819U,0xd6990624U,0xf40e3585U,0x106aa070U,
        0x19a4c116U,0x1e376c08U,0x2748774cU,0x34b0bcb5U,0x391c0cb3U,0x4ed8aa4aU,0x5b9cca4fU,0x682e6ff3U,
        0x748f82eeU,0x78a5636fU,0x84c87814U,0x8cc70208U,0x90befffaU,0xa4506cebU,0xbef9a3f7U,0xc67178f2U
    };

    uint32_t h[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };

    const uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
    std::vector<uint8_t> msg(data, data + len);
    msg.push_back(0x80U);
    while ((msg.size() % 64U) != 56U) msg.push_back(0x00U);
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFU));
    }

    auto rotr = [](uint32_t x, unsigned int n) noexcept -> uint32_t {
        return (x >> n) | (x << (32U - n));
    };

    for (std::size_t off = 0; off < msg.size(); off += 64U) {
        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(msg[off + i * 4 + 0]) << 24U) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 1]) << 16U) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 2]) <<  8U) |
                   (static_cast<uint32_t>(msg[off + i * 4 + 3]));
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3U);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10U);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];

        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t t1 = hh + S1 + ch + kK[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = S0 + maj;

            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i) {
        out[i * 4 + 0] = static_cast<uint8_t>((h[i] >> 24U) & 0xFFU);
        out[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16U) & 0xFFU);
        out[i * 4 + 2] = static_cast<uint8_t>((h[i] >>  8U) & 0xFFU);
        out[i * 4 + 3] = static_cast<uint8_t>((h[i] >>  0U) & 0xFFU);
    }
    return out;
}

} // namespace

std::array<uint8_t, 16> compute_hmac_sha256_trunc16(std::span<const std::byte> data,
                                                    std::string_view secret) noexcept {
    std::array<uint8_t, 64> key_block{};
    if (secret.size() > 64U) {
        const auto hk = sha256(reinterpret_cast<const uint8_t*>(secret.data()), secret.size());
        std::memcpy(key_block.data(), hk.data(), 32U);
    } else {
        std::memcpy(key_block.data(), secret.data(), secret.size());
    }

    std::vector<uint8_t> inner(64U + data.size());
    std::array<uint8_t, 64 + 32> outer{};
    for (std::size_t i = 0; i < 64U; ++i) {
        inner[i] = key_block[i] ^ 0x36U;
        outer[i] = key_block[i] ^ 0x5CU;
    }
    if (!data.empty()) {
        std::memcpy(inner.data() + 64U, data.data(), data.size());
    }
    const auto inner_hash = sha256(inner.data(), inner.size());
    std::memcpy(outer.data() + 64U, inner_hash.data(), 32U);
    const auto full_mac = sha256(outer.data(), outer.size());

    std::array<uint8_t, 16> trunc{};
    std::memcpy(trunc.data(), full_mac.data(), 16U);
    return trunc;
}

bool verify_hmac_sha256_trunc16(std::span<const std::byte> data,
                                std::string_view secret,
                                std::span<const std::byte> expected_mac16) noexcept {
    if (expected_mac16.size() != 16U) return false;
    const auto computed = compute_hmac_sha256_trunc16(data, secret);
    uint8_t diff = 0U;
    for (std::size_t i = 0; i < 16U; ++i) {
        diff |= static_cast<uint8_t>(computed[i] ^ static_cast<uint8_t>(expected_mac16[i]));
    }
    return diff == 0U;
}

} // namespace jamt
