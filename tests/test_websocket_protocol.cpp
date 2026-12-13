// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#include "matching/gateway/GatewayProtocol.h"
#include "matching/gateway/WebSocketCodec.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

using namespace matching;

namespace {

void test_rfc6455_handshake_and_sticky_first_frame() {
    // 1. 验证 RFC 6455 Section 1.3 官方标准测试向量
    const std::string accept =
        WebSocketCodec::compute_accept_key("dGhlIHNhbXBsZSBub25jZQ==");
    assert(accept == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    // 2. 构造浏览器风格握手（含 keep-alive, Upgrade）并故意在末尾粘上一帧下单请求
    std::string stream =
        "GET /ws HTTP/1.1\r\n"
        "Host: localhost:9001\r\n"
        "Upgrade: WebSocket\r\n"
        "Connection: keep-alive, Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    const std::size_t expected_hs_len = stream.size();

    const std::string first_msg = "{\"op\":\"ping\",\"request_id\":\"p-sticky\"}";
    stream.append(WebSocketCodec::encode_client_text(first_msg));

    // 半包测试：只给前 20 个字节，必须返回 NeedMoreData
    std::size_t consumed = 99;
    WsHandshakeRequest req;
    std::string resp;
    assert(WebSocketCodec::try_parse_client_handshake(
               reinterpret_cast<const std::uint8_t*>(stream.data()), 20U,
               consumed, req, resp) == WsHandshakeStatus::NeedMoreData);
    assert(consumed == 0U);

    // 完整缓冲送入：只消费握手头，保留末尾粘包帧
    assert(WebSocketCodec::try_parse_client_handshake(
               reinterpret_cast<const std::uint8_t*>(stream.data()), stream.size(),
               consumed, req, resp) == WsHandshakeStatus::Ok);
    assert(consumed == expected_hs_len);
    assert(req.path == "/ws");

    // 客户端核验服务端生成的 101 响应
    std::size_t resp_consumed = 0;
    assert(WebSocketCodec::verify_server_handshake(
               reinterpret_cast<const std::uint8_t*>(resp.data()), resp.size(),
               "dGhlIHNhbXBsZSBub25jZQ==", resp_consumed) == WsHandshakeStatus::Ok);
    assert(resp_consumed == resp.size());

    // 继续从 consumed 偏移处解码粘在一起的第 1 个数据帧
    std::size_t frame_consumed = 0;
    WsFrame frame;
    assert(WebSocketCodec::try_decode_frame(
               reinterpret_cast<const std::uint8_t*>(stream.data() + consumed),
               stream.size() - consumed, true, WebSocketCodec::kDefaultMaxPayload,
               frame_consumed, frame) == WsFrameStatus::Ok);
    assert(frame.opcode == WsOpcode::Text);
    assert(frame.payload == first_msg);
}

void test_streaming_byte_by_byte_and_sticky_frames() {
    const std::string short_msg = "{\"op\":\"cancel\",\"request_id\":\"r1\",\"symbol\":\"BTC\",\"order_id\":42}";
    const std::string medium_msg(300, 'X'); // > 125 字节，触发 16-bit 大端扩展长度编码
    const std::string ping_payload = "hb-1";

    std::string wire;
    wire.append(WebSocketCodec::encode_client_text(short_msg, {0x01, 0x02, 0x03, 0x04}));
    wire.append(WebSocketCodec::encode_client_text(medium_msg, {0xAA, 0xBB, 0xCC, 0xDD}));
    wire.append(WebSocketCodec::encode_frame(WsOpcode::Ping, ping_payload, true, {0x11, 0x22, 0x33, 0x44}));

    // 场景 A：极端半包——每次只往接收缓冲喂 1 个字节
    std::string rx;
    std::size_t read_pos = 0;
    std::vector<WsFrame> decoded;
    for (char byte : wire) {
        rx.push_back(byte);
        while (true) {
            std::size_t consumed = 0;
            WsFrame f;
            const auto st = WebSocketCodec::try_decode_frame(
                reinterpret_cast<const std::uint8_t*>(rx.data() + read_pos),
                rx.size() - read_pos, true, WebSocketCodec::kDefaultMaxPayload,
                consumed, f);
            if (st == WsFrameStatus::NeedMoreData) {
                break;
            }
            assert(st == WsFrameStatus::Ok);
            read_pos += consumed;
            decoded.push_back(std::move(f));
        }
    }
    assert(read_pos == wire.size());
    assert(decoded.size() == 3U);
    assert(decoded[0].opcode == WsOpcode::Text && decoded[0].payload == short_msg);
    assert(decoded[1].opcode == WsOpcode::Text && decoded[1].payload == medium_msg);
    assert(decoded[2].opcode == WsOpcode::Ping && decoded[2].payload == ping_payload);

    // 场景 B：粘包 + 末尾半包一次性到达
    std::string sticky = wire;
    const std::string tail_frame = WebSocketCodec::encode_client_text("incomplete-tail");
    sticky.append(tail_frame.substr(0, 5U)); // 故意只切前 5 个字节制造半包尾巴

    std::size_t offset = 0;
    std::size_t count = 0;
    while (true) {
        std::size_t consumed = 0;
        WsFrame f;
        const auto st = WebSocketCodec::try_decode_frame(
            reinterpret_cast<const std::uint8_t*>(sticky.data() + offset),
            sticky.size() - offset, true, WebSocketCodec::kDefaultMaxPayload,
            consumed, f);
        if (st == WsFrameStatus::NeedMoreData) {
            break;
        }
        assert(st == WsFrameStatus::Ok);
        offset += consumed;
        ++count;
    }
    assert(count == 3U);
    assert(sticky.size() - offset == 5U); // 末尾半包的 5 个字节完好保留
}

void test_protocol_security_guards() {
    // 1. 客户端发来未加掩码的帧，服务端必须拒绝
    const std::string unmasked = WebSocketCodec::encode_server_text("hello");
    std::size_t consumed = 0;
    WsFrame frame;
    assert(WebSocketCodec::try_decode_frame(
               reinterpret_cast<const std::uint8_t*>(unmasked.data()), unmasked.size(),
               true, WebSocketCodec::kDefaultMaxPayload, consumed, frame) ==
           WsFrameStatus::ProtocolError);

    // 2. 超大包熔断：伪造一个声明 64 位长度 1MB 的 10 字节帧头，无需收齐 1MB 立即返回 PayloadTooLarge
    const std::uint8_t giant_127[10] = {
        0x81U, 0xFFU, // FIN=1, Text(0x1) | MASK=1, len_code=127 (后跟 8 字节大端长度)
        0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x10U, 0x00U, 0x00U // 1,048,576 bytes
    };
    assert(WebSocketCodec::try_decode_frame(
               giant_127, sizeof(giant_127), true, 64U * 1024U, consumed, frame) ==
           WsFrameStatus::PayloadTooLarge);

    // 3. 控制帧禁止分片（FIN=0 的 Ping 帧）
    const std::uint8_t fragmented_ping[6] = {0x09U, 0x80U, 0x01U, 0x02U, 0x03U, 0x04U};
    assert(WebSocketCodec::try_decode_frame(
               fragmented_ping, sizeof(fragmented_ping), true, 1024U, consumed, frame) ==
           WsFrameStatus::ProtocolError);
}

void test_gateway_json_protocol_roundtrip() {
    // 1. 解析合法限价买单请求（故意打乱字段顺序并混入换行空白）
    const std::string submit_json = R"({
        "quantity": 25,
        "price_cents": 50200,
        "side": "BUY",
        "account_id": 1001,
        "order_id": 90001,
        "client_order_id": "cli-90001",
        "symbol": "BTC-USDT",
        "request_id": "req-submit-1",
        "op": "submit"
    })";
    const auto parsed_sub = GatewayProtocol::parse_request(submit_json);
    assert(parsed_sub.ok);
    assert(parsed_sub.request.op == GatewayOp::Submit);
    assert(parsed_sub.request.request_id == "req-submit-1");
    assert(parsed_sub.request.symbol == "BTC-USDT");
    assert(parsed_sub.request.client_order_id == "cli-90001");
    assert(parsed_sub.request.order.id == 90001U);
    assert(parsed_sub.request.order.account_id == 1001U);
    assert(parsed_sub.request.order.side == Side::Buy);
    assert(parsed_sub.request.order.price_cents == 50200);
    assert(parsed_sub.request.order.quantity == 25);

    // 2. 解析合法撤单请求
    const auto parsed_can = GatewayProtocol::parse_request(
        R"({"op":"cancel","request_id":"req-can-1","symbol":"ETH-USDT","order_id":90001})");
    assert(parsed_can.ok);
    assert(parsed_can.request.op == GatewayOp::Cancel);
    assert(parsed_can.request.cancel_order_id == 90001U);

    // 3. 字段非法时仍能保留 request_id 生成可追踪报错
    const auto bad_price = GatewayProtocol::parse_request(
        R"({"op":"submit","request_id":"req-bad-99","symbol":"BTC","client_order_id":"c1","order_id":1,"account_id":1,"side":"buy","price_cents":-5,"quantity":10})");
    assert(!bad_price.ok);
    assert(bad_price.request_id == "req-bad-99");
    const std::string err_json = GatewayProtocol::serialize_error_response(
        bad_price.request_id, bad_price.error_code, bad_price.error_message);
    assert(err_json.find("\"ok\":false") != std::string::npos);
    assert(err_json.find("\"req-bad-99\"") != std::string::npos);

    // 4. 验证成交回报序列化包含订单状态与成交明细
    SubmitResult res;
    res.error = TradingError::None;
    res.order = parsed_sub.request.order;
    res.order.filled = 10;
    res.order.status = OrderStatus::PartiallyFilled;
    res.order.sequence = 7;
    res.trades.push_back(Trade{501U, 90001U, 80001U, 1001U, 2002U, 50100, 10});

    const std::string resp_json =
        GatewayProtocol::serialize_submit_response("req-submit-1", "BTC-USDT", res);
    assert(resp_json.find("\"ok\":true") != std::string::npos);
    assert(resp_json.find("\"PartiallyFilled\"") != std::string::npos);
    assert(resp_json.find("\"trade_id\":501") != std::string::npos);
}

} // namespace

int main() {
    test_rfc6455_handshake_and_sticky_first_frame();
    test_streaming_byte_by_byte_and_sticky_frames();
    test_protocol_security_guards();
    test_gateway_json_protocol_roundtrip();
    std::cout << "All WebSocket & Gateway protocol tests passed!\n";
    return 0;
}
