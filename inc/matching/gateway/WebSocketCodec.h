// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace matching {

// RFC 6455 标准帧操作码（Opcode）
enum class WsOpcode : std::uint8_t {
    Continuation = 0x0,
    Text         = 0x1, // JSON 交易指令与成交回报均走 UTF-8 文本帧
    Binary       = 0x2,
    Close        = 0x8, // 连接优雅关闭控制帧
    Ping         = 0x9, // 心跳探测帧
    Pong         = 0xA  // 心跳应答帧
};

// HTTP Upgrade 握手流式解析结果状态
enum class WsHandshakeStatus {
    Ok,           // 握手头完整且合法，已生成 101 响应
    NeedMoreData, // 尚未读到 "\r\n\r\n"，需等待下次非阻塞 read 拼齐半包
    BadRequest    // 非法 HTTP 方法/版本、缺失 WebSocket 头或超过最大头部长度限制
};

// WebSocket 数据帧流式解码结果状态
enum class WsFrameStatus {
    Ok,              // 成功拆出一个完整帧，游标可推进 consumed 字节
    NeedMoreData,    // 半包：帧头或 Payload 字节尚未收齐，保持缓冲区不动
    PayloadTooLarge, // 帧头声明的长度超过网关安全阈值，立即熔断防 OOM
    ProtocolError    // 违反 RFC 6455（如客户端未加掩码、RSV 非 0、控制帧超 125 字节或被分片）
};

struct WsHandshakeRequest {
    std::string path;       // 请求路径，如 "/ws"
    std::string client_key; // 客户端 Sec-WebSocket-Key 原文
};

struct WsFrame {
    bool fin{true};
    WsOpcode opcode{WsOpcode::Text};
    std::string payload; // 已自动完成 XOR 掩码还原后的净荷数据
};

// 项目意义：纯内存、零外部依赖、零网络 API 耦合的 RFC 6455 编解码器。
// 通过 (data, len) + consumed 游标设计，天然适配后续 epoll 非阻塞读写缓冲区处理 TCP 粘包/半包。
class WebSocketCodec {
public:
    static constexpr std::size_t kMaxHandshakeBytes = 8192;      // 握手 HTTP 头最大允许 8KB
    static constexpr std::size_t kDefaultMaxPayload = 64 * 1024; // 单帧默认最大净荷 64KB

    // 计算 RFC 6455 Sec-WebSocket-Accept 签名：Base64(SHA1(client_key + GUID))
    static std::string compute_accept_key(std::string_view client_key);

    // 服务端使用：从客户端接收字节流中流式解析 HTTP Upgrade 握手请求，并生成 101 响应报文
    static WsHandshakeStatus try_parse_client_handshake(const std::uint8_t* data,
                                                        std::size_t len,
                                                        std::size_t& consumed,
                                                        WsHandshakeRequest& out_req,
                                                        std::string& out_http_response);

    // 压测客户端使用：构造客户端 HTTP Upgrade 请求报文
    static std::string build_client_handshake(std::string_view host,
                                              std::string_view path,
                                              std::string_view client_key);

    // 压测客户端使用：流式校验服务端返回的 HTTP 101 Switching Protocols 响应及 Accept 签名
    static WsHandshakeStatus verify_server_handshake(const std::uint8_t* data,
                                                     std::size_t len,
                                                     std::string_view expected_client_key,
                                                     std::size_t& consumed);

    // 核心流式拆帧器：
    // - 服务端收包传 require_mask = true（RFC 6455 强制客户端发包必须加掩码）
    // - 客户端收包传 require_mask = false（RFC 6455 强制服务端回包不得加掩码）
    static WsFrameStatus try_decode_frame(const std::uint8_t* data,
                                          std::size_t len,
                                          bool require_mask,
                                          std::size_t max_payload_bytes,
                                          std::size_t& consumed,
                                          WsFrame& out_frame);

    // 帧编码器：将净荷打包为 WebSocket 二进制帧（服务端回包 mask=false，客户端发包 mask=true）
    static std::string encode_frame(WsOpcode opcode,
                                    std::string_view payload,
                                    bool mask = false,
                                    std::array<std::uint8_t, 4> mask_key = {0x12, 0x34, 0x56, 0x78});

    // 便捷封装：服务端编码文本帧（不加掩码）
    static std::string encode_server_text(std::string_view text) {
        return encode_frame(WsOpcode::Text, text, false);
    }

    // 便捷封装：客户端编码文本帧（带 4 字节掩码）
    static std::string encode_client_text(std::string_view text,
                                          std::array<std::uint8_t, 4> mask_key = {0x37, 0xFA, 0x21, 0x3D}) {
        return encode_frame(WsOpcode::Text, text, true, mask_key);
    }
};

} // namespace matching
