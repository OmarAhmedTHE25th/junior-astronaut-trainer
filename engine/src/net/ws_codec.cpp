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

} // namespace jamt
