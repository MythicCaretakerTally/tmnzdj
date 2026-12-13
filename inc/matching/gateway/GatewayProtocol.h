// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/TradingService.h"
#include "matching/types.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace matching {

enum class GatewayOp {
    Submit, // 限价单提交
    Cancel, // 订单撤销
    Ping    // 应用层 JSON 心跳探测
};

struct GatewayRequest {
    GatewayOp op{GatewayOp::Submit};
    std::string request_id;
    std::string symbol;
    std::string client_order_id;       // Submit 必填
    Order order;                       // Submit 组装好的入参订单
    std::uint64_t cancel_order_id{0};  // Cancel 必填的目标撤单 ID
};

struct GatewayParseResult {
    bool ok{false};
    std::string request_id;    // 即使个别参数缺失也尽量提取 request_id，方便客户端定位报错请求
    std::string error_code;    // 如 "BadJson" / "MissingField" / "InvalidField"
    std::string error_message; // 人类可读错误详情
    GatewayRequest request;
};

// 项目意义：网关应用层 JSON 协议翻译器。
// 负责在 WebSocket 文本帧净荷与 AsyncMatchingEngine 强类型 C++ 参数/结果之间做双向转换。
class GatewayProtocol {
public:
    // 解析客户端发来的单条 JSON 请求文本：
    // 1) 下单示例：
    //    {"op":"submit","request_id":"r1","symbol":"BTC-USDT","client_order_id":"c1",
    //     "order_id":1001,"account_id":1,"side":"buy","price_cents":50000,"quantity":10}
    // 2) 撤单示例：
    //    {"op":"cancel","request_id":"r2","symbol":"BTC-USDT","order_id":1001}
    // 3) 应用心跳：
    //    {"op":"ping","request_id":"p1"}
    static GatewayParseResult parse_request(std::string_view json_text);

    // 序列化下单回包（含订单最终状态与逐笔成交明细列表）
    static std::string serialize_submit_response(std::string_view request_id,
                                                 std::string_view symbol,
                                                 const SubmitResult& result);

    // 序列化撤单回包
    static std::string serialize_cancel_response(std::string_view request_id,
                                                 std::string_view symbol,
                                                 const CancelResult& result);

    // 序列化应用层心跳应答
    static std::string serialize_pong_response(std::string_view request_id);

    // 序列化网关层错误回包（如未知品种、JSON 语法错误、缺失字段、队列过载等）
    static std::string serialize_error_response(std::string_view request_id,
                                                std::string_view error_code,
                                                std::string_view message);

    static std::string_view trading_error_to_string(TradingError error) noexcept;
    static std::string_view order_status_to_string(OrderStatus status) noexcept;
    static std::string_view side_to_string(Side side) noexcept;
};

} // namespace matching
