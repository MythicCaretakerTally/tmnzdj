// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#include "matching/gateway/WebSocketCodec.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

namespace matching {

namespace {

constexpr std::string_view kWebSocketGuid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

inline std::uint32_t rotl32(std::uint32_t value, unsigned int bits) noexcept {
    return (value << bits) | (value >> (32U - bits));
}

// 标准零依赖 SHA-1 摘要计算（仅用于 RFC 6455 握手签名，输出固定 20 字节）
std::array<std::uint8_t, 20> sha1_digest(std::string_view input) {
    std::uint32_t h0 = 0x67452301U;
    std::uint32_t h1 = 0xEFCDAB89U;
    std::uint32_t h2 = 0x98BADCFEU;
    std::uint32_t h3 = 0x10325476U;
    std::uint32_t h4 = 0xC3D2E1F0U;

    const std::uint64_t bit_len = static_cast<std::uint64_t>(input.size()) * 8ULL;
    std::vector<std::uint8_t> padded(input.begin(), input.end());
    padded.push_back(0x80U);
    while ((padded.size() % 64U) != 56U) {
        padded.push_back(0x00U);
    }
    for (int shift = 56; shift >= 0; shift -= 8) {
        padded.push_back(static_cast<std::uint8_t>((bit_len >> shift) & 0xFFULL));
    }

    std::uint32_t w[80]{};
    for (std::size_t offset = 0; offset < padded.size(); offset += 64U) {
        for (std::size_t i = 0; i < 16U; ++i) {
            const std::size_t p = offset + i * 4U;
            w[i] = (static_cast<std::uint32_t>(padded[p]) << 24U) |
                   (static_cast<std::uint32_t>(padded[p + 1U]) << 16U) |
                   (static_cast<std::uint32_t>(padded[p + 2U]) << 8U) |
                   static_cast<std::uint32_t>(padded[p + 3U]);
        }
        for (std::size_t i = 16U; i < 80U; ++i) {
            w[i] = rotl32(w[i - 3U] ^ w[i - 8U] ^ w[i - 14U] ^ w[i - 16U], 1U);
        }

        std::uint32_t a = h0;
        std::uint32_t b = h1;
        std::uint32_t c = h2;
        std::uint32_t d = h3;
        std::uint32_t e = h4;

        for (std::size_t i = 0; i < 80U; ++i) {
            std::uint32_t f = 0;
            std::uint32_t k = 0;
            if (i < 20U) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999U;
            } else if (i < 40U) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1U;
            } else if (i < 60U) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCU;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6U;
            }
            const std::uint32_t temp = rotl32(a, 5U) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl32(b, 30U);
            b = a;
            a = temp;
        }

        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::array<std::uint8_t, 20> out{};
    const std::uint32_t words[5] = {h0, h1, h2, h3, h4};
    for (std::size_t i = 0; i < 5U; ++i) {
        out[i * 4U]      = static_cast<std::uint8_t>((words[i] >> 24U) & 0xFFU);
        out[i * 4U + 1U] = static_cast<std::uint8_t>((words[i] >> 16U) & 0xFFU);
        out[i * 4U + 2U] = static_cast<std::uint8_t>((words[i] >> 8U) & 0xFFU);
        out[i * 4U + 3U] = static_cast<std::uint8_t>(words[i] & 0xFFU);
    }
    return out;
}

std::string base64_encode(const std::uint8_t* bytes, std::size_t len) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2U) / 3U) * 4U);

    std::size_t i = 0;
    while (i + 3U <= len) {
        const std::uint32_t triple = (static_cast<std::uint32_t>(bytes[i]) << 16U) |
                                     (static_cast<std::uint32_t>(bytes[i + 1U]) << 8U) |
                                     static_cast<std::uint32_t>(bytes[i + 2U]);
        out.push_back(kTable[(triple >> 18U) & 0x3FU]);
        out.push_back(kTable[(triple >> 12U) & 0x3FU]);
        out.push_back(kTable[(triple >> 6U) & 0x3FU]);
        out.push_back(kTable[triple & 0x3FU]);
        i += 3U;
    }

    const std::size_t rem = len - i;
    if (rem == 1U) {
        const std::uint32_t triple = static_cast<std::uint32_t>(bytes[i]) << 16U;
        out.push_back(kTable[(triple >> 18U) & 0x3FU]);
        out.push_back(kTable[(triple >> 12U) & 0x3FU]);
        out.push_back('=');
        out.push_back('=');
    } else if (rem == 2U) {
        const std::uint32_t triple = (static_cast<std::uint32_t>(bytes[i]) << 16U) |
                                     (static_cast<std::uint32_t>(bytes[i + 1U]) << 8U);
        out.push_back(kTable[(triple >> 18U) & 0x3FU]);
        out.push_back(kTable[(triple >> 12U) & 0x3FU]);
        out.push_back(kTable[(triple >> 6U) & 0x3FU]);
        out.push_back('=');
    }
    return out;
}

std::string trim_ascii(std::string_view sv) {
    std::size_t start = 0;
    while (start < sv.size() &&
           std::isspace(static_cast<unsigned char>(sv[start])) != 0) {
        ++start;
    }
    std::size_t end = sv.size();
    while (end > start &&
           std::isspace(static_cast<unsigned char>(sv[end - 1U])) != 0) {
        --end;
    }
    return std::string(sv.substr(start, end - start));
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char ch : sv) {
        out.push_back(static_cast<char>(
            std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

// 检查逗号分隔的 HTTP 头（如 "keep-alive, Upgrade"）是否包含指定 token（忽略大小写）
bool header_contains_token(std::string_view header_val, std::string_view token_lower) {
    std::size_t pos = 0;
    while (pos < header_val.size()) {
        std::size_t comma = header_val.find(',', pos);
        if (comma == std::string_view::npos) {
            comma = header_val.size();
        }
        const std::string item = to_lower_ascii(trim_ascii(header_val.substr(pos, comma - pos)));
        if (item == token_lower) {
            return true;
        }
        pos = comma + 1U;
    }
    return false;
}

} // namespace

std::string WebSocketCodec::compute_accept_key(std::string_view client_key) {
    std::string combined;
    combined.reserve(client_key.size() + kWebSocketGuid.size());
    combined.append(client_key);
    combined.append(kWebSocketGuid);
    const auto digest = sha1_digest(combined);
    return base64_encode(digest.data(), digest.size());
}

WsHandshakeStatus WebSocketCodec::try_parse_client_handshake(
    const std::uint8_t* data,
    std::size_t len,
    std::size_t& consumed,
    WsHandshakeRequest& out_req,
    std::string& out_http_response) {
    consumed = 0;
    if (data == nullptr || len == 0U) {
        return WsHandshakeStatus::NeedMoreData;
    }

    const std::string_view raw(reinterpret_cast<const char*>(data), len);
    const std::size_t header_end = raw.find("\r\n\r\n");
    if (header_end == std::string_view::npos) {
        if (len > kMaxHandshakeBytes) {
            return WsHandshakeStatus::BadRequest;
        }
        return WsHandshakeStatus::NeedMoreData;
    }

    if (header_end + 4U > kMaxHandshakeBytes) {
        return WsHandshakeStatus::BadRequest;
    }

    const std::string_view block = raw.substr(0, header_end);
    const std::size_t first_line_end = block.find("\r\n");
    const std::string_view req_line =
        (first_line_end == std::string_view::npos) ? block : block.substr(0, first_line_end);

    // 解析首行：GET /path HTTP/1.1
    const std::size_t sp1 = req_line.find(' ');
    if (sp1 == std::string_view::npos) {
        return WsHandshakeStatus::BadRequest;
    }
    const std::size_t sp2 = req_line.find(' ', sp1 + 1U);
    if (sp2 == std::string_view::npos) {
        return WsHandshakeStatus::BadRequest;
    }
    const std::string_view method = req_line.substr(0, sp1);
    const std::string_view path = req_line.substr(sp1 + 1U, sp2 - sp1 - 1U);
    const std::string_view version = req_line.substr(sp2 + 1U);
    if (method != "GET" || path.empty() || version != "HTTP/1.1") {
        return WsHandshakeStatus::BadRequest;
    }

    bool has_upgrade_ws = false;
    bool has_conn_upgrade = false;
    bool has_version_13 = false;
    std::string sec_key;

    std::size_t line_pos = (first_line_end == std::string_view::npos)
                               ? block.size()
                               : first_line_end + 2U;
    while (line_pos < block.size()) {
        std::size_t next_end = block.find("\r\n", line_pos);
        if (next_end == std::string_view::npos) {
            next_end = block.size();
        }
        const std::string_view line = block.substr(line_pos, next_end - line_pos);
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            return WsHandshakeStatus::BadRequest;
        }
        const std::string key = to_lower_ascii(trim_ascii(line.substr(0, colon)));
        const std::string val = trim_ascii(line.substr(colon + 1U));

        if (key == "upgrade" && header_contains_token(val, "websocket")) {
            has_upgrade_ws = true;
        } else if (key == "connection" && header_contains_token(val, "upgrade")) {
            has_conn_upgrade = true;
        } else if (key == "sec-websocket-version" && val == "13") {
            has_version_13 = true;
        } else if (key == "sec-websocket-key") {
            sec_key = val;
        }

        line_pos = next_end + 2U;
    }

    if (!has_upgrade_ws || !has_conn_upgrade || !has_version_13 || sec_key.empty()) {
        return WsHandshakeStatus::BadRequest;
    }

    const std::string accept_key = compute_accept_key(sec_key);
    out_req.path = std::string(path);
    out_req.client_key = sec_key;

    out_http_response.clear();
    out_http_response.reserve(192);
    out_http_response.append("HTTP/1.1 101 Switching Protocols\r\n");
    out_http_response.append("Upgrade: websocket\r\n");
    out_http_response.append("Connection: Upgrade\r\n");
    out_http_response.append("Sec-WebSocket-Accept: ");
    out_http_response.append(accept_key);
    out_http_response.append("\r\n\r\n");

    consumed = header_end + 4U;
    return WsHandshakeStatus::Ok;
}

std::string WebSocketCodec::build_client_handshake(std::string_view host,
                                                   std::string_view path,
                                                   std::string_view client_key) {
    std::string req;
    req.reserve(256);
    req.append("GET ");
    req.append(path.empty() ? "/" : path);
    req.append(" HTTP/1.1\r\nHost: ");
    req.append(host);
    req.append("\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ");
    req.append(client_key);
    req.append("\r\nSec-WebSocket-Version: 13\r\n\r\n");
    return req;
}

WsHandshakeStatus WebSocketCodec::verify_server_handshake(
    const std::uint8_t* data,
    std::size_t len,
    std::string_view expected_client_key,
    std::size_t& consumed) {
    consumed = 0;
    if (data == nullptr || len == 0U) {
        return WsHandshakeStatus::NeedMoreData;
    }

    const std::string_view raw(reinterpret_cast<const char*>(data), len);
    const std::size_t header_end = raw.find("\r\n\r\n");
    if (header_end == std::string_view::npos) {
        return (len > kMaxHandshakeBytes) ? WsHandshakeStatus::BadRequest
                                          : WsHandshakeStatus::NeedMoreData;
    }

    const std::string_view block = raw.substr(0, header_end);
    const std::size_t first_line_end = block.find("\r\n");
    const std::string_view status_line =
        (first_line_end == std::string_view::npos) ? block : block.substr(0, first_line_end);
    if (status_line.find("HTTP/1.1 101") != 0U) {
        return WsHandshakeStatus::BadRequest;
    }

    bool has_upgrade_ws = false;
    bool has_conn_upgrade = false;
    std::string accept_val;

    std::size_t line_pos = (first_line_end == std::string_view::npos)
                               ? block.size()
                               : first_line_end + 2U;
    while (line_pos < block.size()) {
        std::size_t next_end = block.find("\r\n", line_pos);
        if (next_end == std::string_view::npos) {
            next_end = block.size();
        }
        const std::string_view line = block.substr(line_pos, next_end - line_pos);
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            return WsHandshakeStatus::BadRequest;
        }
        const std::string key = to_lower_ascii(trim_ascii(line.substr(0, colon)));
        const std::string val = trim_ascii(line.substr(colon + 1U));
        if (key == "upgrade" && header_contains_token(val, "websocket")) {
            has_upgrade_ws = true;
        } else if (key == "connection" && header_contains_token(val, "upgrade")) {
            has_conn_upgrade = true;
        } else if (key == "sec-websocket-accept") {
            accept_val = val;
        }
        line_pos = next_end + 2U;
    }

    if (!has_upgrade_ws || !has_conn_upgrade ||
        accept_val != compute_accept_key(expected_client_key)) {
        return WsHandshakeStatus::BadRequest;
    }

    consumed = header_end + 4U;
    return WsHandshakeStatus::Ok;
}

WsFrameStatus WebSocketCodec::try_decode_frame(const std::uint8_t* data,
                                               std::size_t len,
                                               bool require_mask,
                                               std::size_t max_payload_bytes,
                                               std::size_t& consumed,
                                               WsFrame& out_frame) {
    consumed = 0;
    if (data == nullptr || len < 2U) {
        return WsFrameStatus::NeedMoreData;
    }

    const std::uint8_t b0 = data[0];
    const std::uint8_t b1 = data[1];

    const bool fin = (b0 & 0x80U) != 0U;
    const std::uint8_t rsv = (b0 & 0x70U);
    if (rsv != 0U) {
        return WsFrameStatus::ProtocolError;
    }

    const std::uint8_t raw_opcode = (b0 & 0x0FU);
    switch (raw_opcode) {
        case 0x0U:
        case 0x1U:
        case 0x2U:
        case 0x8U:
        case 0x9U:
        case 0xAU:
            break;
        default:
            return WsFrameStatus::ProtocolError;
    }
    const bool is_control = (raw_opcode >= 0x8U);
    // RFC 6455 Section 5.5：控制帧（Close/Ping/Pong）禁止分片且净荷不得超过 125 字节
    if (is_control && !fin) {
        return WsFrameStatus::ProtocolError;
    }

    const bool masked = (b1 & 0x80U) != 0U;
    if (masked != require_mask) {
        return WsFrameStatus::ProtocolError;
    }

    std::uint64_t payload_len = static_cast<std::uint64_t>(b1 & 0x7FU);
    std::size_t header_len = 2U;

    if (payload_len == 126ULL) {
        if (is_control) {
            return WsFrameStatus::ProtocolError;
        }
        if (len < 4U) {
            return WsFrameStatus::NeedMoreData;
        }
        payload_len = (static_cast<std::uint64_t>(data[2]) << 8U) |
                      static_cast<std::uint64_t>(data[3]);
        if (payload_len < 126ULL) {
            return WsFrameStatus::ProtocolError; // 违反最短长度编码原则
        }
        header_len = 4U;
    } else if (payload_len == 127ULL) {
        if (is_control) {
            return WsFrameStatus::ProtocolError;
        }
        if (len < 10U) {
            return WsFrameStatus::NeedMoreData;
        }
        if ((data[2] & 0x80U) != 0U) {
            return WsFrameStatus::ProtocolError; // RFC 6455 规定 64 位长度最高位必须为 0
        }
        payload_len = 0ULL;
        for (std::size_t i = 2U; i < 10U; ++i) {
            payload_len = (payload_len << 8U) | static_cast<std::uint64_t>(data[i]);
        }
        if (payload_len <= 0xFFFFULL) {
            return WsFrameStatus::ProtocolError; // 违反最短长度编码原则
        }
        header_len = 10U;
    }

    // 关键安全边界：一旦读出长度头就立即检查上限，绝不等恶意大包填满内存才报错
    if (payload_len > static_cast<std::uint64_t>(max_payload_bytes)) {
        return WsFrameStatus::PayloadTooLarge;
    }

    std::array<std::uint8_t, 4> mask_key{};
    if (masked) {
        if (len < header_len + 4U) {
            return WsFrameStatus::NeedMoreData;
        }
        for (std::size_t i = 0; i < 4U; ++i) {
            mask_key[i] = data[header_len + i];
        }
        header_len += 4U;
    }

    const std::size_t payload_size = static_cast<std::size_t>(payload_len);
    if (len < header_len + payload_size) {
        return WsFrameStatus::NeedMoreData;
    }

    out_frame.fin = fin;
    out_frame.opcode = static_cast<WsOpcode>(raw_opcode);
    out_frame.payload.resize(payload_size);

    const std::uint8_t* payload_ptr = data + header_len;
    if (masked) {
        for (std::size_t i = 0; i < payload_size; ++i) {
            out_frame.payload[i] = static_cast<char>(payload_ptr[i] ^ mask_key[i & 3U]);
        }
    } else if (payload_size > 0U) {
        std::memcpy(&out_frame.payload[0], payload_ptr, payload_size);
    }

    consumed = header_len + payload_size;
    return WsFrameStatus::Ok;
}

std::string WebSocketCodec::encode_frame(WsOpcode opcode,
                                         std::string_view payload,
                                         bool mask,
                                         std::array<std::uint8_t, 4> mask_key) {
    const std::size_t len = payload.size();
    std::string out;
    out.reserve(14U + len);

    // Byte 0: FIN = 1 (0x80) | Opcode
    out.push_back(static_cast<char>(0x80U | static_cast<std::uint8_t>(opcode)));

    // Byte 1 + Extended Payload Length
    const std::uint8_t mask_bit = mask ? 0x80U : 0x00U;
    if (len < 126U) {
        out.push_back(static_cast<char>(mask_bit | static_cast<std::uint8_t>(len)));
    } else if (len <= 0xFFFFU) {
        out.push_back(static_cast<char>(mask_bit | 126U));
        out.push_back(static_cast<char>((len >> 8U) & 0xFFU));
        out.push_back(static_cast<char>(len & 0xFFU));
    } else {
        out.push_back(static_cast<char>(mask_bit | 127U));
        const std::uint64_t len64 = static_cast<std::uint64_t>(len);
        for (int shift = 56; shift >= 0; shift -= 8) {
            out.push_back(static_cast<char>((len64 >> shift) & 0xFFULL));
        }
    }

    if (mask) {
        for (std::uint8_t b : mask_key) {
            out.push_back(static_cast<char>(b));
        }
        for (std::size_t i = 0; i < len; ++i) {
            const std::uint8_t raw_byte = static_cast<std::uint8_t>(payload[i]);
            out.push_back(static_cast<char>(raw_byte ^ mask_key[i & 3U]));
        }
    } else {
        out.append(payload);
    }

    return out;
}

} // namespace matching
