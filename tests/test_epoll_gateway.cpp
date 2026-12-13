// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/AsyncMatchingEngine.h"
#include "matching/MysqlLedger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/gateway/EpollGatewayServer.h"
#include "matching/gateway/WebSocketCodec.h"
#include "matching/repository/MysqlAccountRepository.h"
#include "matching/repository/MysqlPositionRepository.h"

#include <arpa/inet.h>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace matching;

namespace {

int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::cerr << "CHECK failed: " #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                          \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

void cleanup_egw_db(MysqlConnection& conn) {
    mysql_query(conn.handle(), "DELETE FROM request_log WHERE request_id LIKE 'egw-%'");
    mysql_query(conn.handle(), "DELETE FROM trades WHERE symbol LIKE 'EGW-%'");
    mysql_query(conn.handle(), "DELETE FROM orders WHERE symbol LIKE 'EGW-%'");
    mysql_query(conn.handle(), "DELETE FROM positions WHERE account_id BETWEEN 993001 AND 993010");
    mysql_query(conn.handle(), "DELETE FROM accounts WHERE account_id BETWEEN 993001 AND 993010");
}

// 轻量同步测试用 WebSocket 客户端（设置 5 秒读写超时防异常死挂）
class WsTestClient {
public:
    ~WsTestClient() {
        close_abruptly();
    }

    bool connect_ws(std::uint16_t port, std::string_view key = "dGhlIHNhbXBsZSBub25jZQ==") {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd_ < 0) {
            return false;
        }
        timeval tv{};
        tv.tv_sec = 5;
        ::setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        ::setsockopt(fd_, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        ::inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::connect(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            close_abruptly();
            return false;
        }

        const std::string hs_req =
            WebSocketCodec::build_client_handshake("127.0.0.1", "/ws", key);
        if (!send_all(hs_req)) {
            return false;
        }

        while (true) {
            std::size_t consumed = 0;
            const auto st = WebSocketCodec::verify_server_handshake(
                reinterpret_cast<const std::uint8_t*>(rx_.data() + rx_pos_),
                rx_.size() - rx_pos_,
                key,
                consumed);
            if (st == WsHandshakeStatus::Ok) {
                rx_pos_ += consumed;
                return true;
            }
            if (st == WsHandshakeStatus::BadRequest) {
                return false;
            }
            if (!recv_more()) {
                return false;
            }
        }
    }

    bool send_all(std::string_view raw) {
        std::size_t total = 0;
        while (total < raw.size()) {
            const ssize_t n = ::send(fd_, raw.data() + total, raw.size() - total, MSG_NOSIGNAL);
            if (n <= 0) {
                return false;
            }
            total += static_cast<std::size_t>(n);
        }
        return true;
    }

    bool send_text(std::string_view json) {
        return send_all(WebSocketCodec::encode_client_text(json));
    }

    bool recv_frame(WsFrame& out) {
        while (true) {
            std::size_t consumed = 0;
            const auto st = WebSocketCodec::try_decode_frame(
                reinterpret_cast<const std::uint8_t*>(rx_.data() + rx_pos_),
                rx_.size() - rx_pos_,
                false,
                WebSocketCodec::kDefaultMaxPayload,
                consumed,
                out);
            if (st == WsFrameStatus::Ok) {
                rx_pos_ += consumed;
                if (rx_pos_ == rx_.size()) {
                    rx_.clear();
                    rx_pos_ = 0;
                }
                return true;
            }
            if (st != WsFrameStatus::NeedMoreData) {
                return false;
            }
            if (!recv_more()) {
                return false;
            }
        }
    }

    bool close_gracefully() {
        if (fd_ < 0) {
            return true;
        }
        if (!send_all(WebSocketCodec::encode_frame(WsOpcode::Close, "", true))) {
            close_abruptly();
            return false;
        }
        WsFrame reply;
        const bool ok = recv_frame(reply) && reply.opcode == WsOpcode::Close;
        close_abruptly();
        return ok;
    }

    void close_abruptly() noexcept {
        if (fd_ >= 0) {
            ::close(fd_);
            fd_ = -1;
        }
    }

private:
    bool recv_more() {
        char buf[4096];
        const ssize_t n = ::recv(fd_, buf, sizeof(buf), 0);
        if (n <= 0) {
            return false;
        }
        rx_.append(buf, static_cast<std::size_t>(n));
        return true;
    }

    int fd_{-1};
    std::string rx_;
    std::size_t rx_pos_{0};
};

} // namespace

int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    MysqlConnection verify_conn("localhost", "matching", password, "matching");
    if (!verify_conn.ok()) {
        std::cerr << "MySQL connect failed: " << verify_conn.error() << "\n";
        return 1;
    }
    cleanup_egw_db(verify_conn);

    // 专用隔离测试账号 993001 ~ 993003，初始注入资金与双品种持仓
    const std::vector<std::string> symbols = {"EGW-BTC", "EGW-ETH"};
    constexpr std::int64_t kInitCash = 5000000;
    constexpr std::int64_t kInitPos = 5000;
    const std::int64_t expected_total_cash = kInitCash * 3;
    const std::int64_t expected_total_pos = kInitPos * 3;

    {
        MysqlTransaction tx(verify_conn);
        CHECK(tx.begin());
        MysqlLedger boot_ledger(verify_conn);
        for (std::uint64_t acc = 993001; acc <= 993003; ++acc) {
            CHECK(boot_ledger.create_account(acc, kInitCash));
            for (const auto& sym : symbols) {
                CHECK(boot_ledger.deposit_position(acc, sym, kInitPos));
            }
        }
        CHECK(tx.commit());
    }

    {
        AsyncMatchingEngine engine("localhost", "matching", password, "matching",
                                   2, 128, DurabilityMode::GroupCommit);
        CHECK(engine.ok());
        for (const auto& sym : symbols) {
            CHECK(engine.add_symbol(sym));
        }

        EpollGatewayConfig cfg;
        cfg.bind_ip = "127.0.0.1";
        cfg.port = 0; // 由内核动态分配空闲端口
        EpollGatewayServer server(engine, cfg);
        CHECK(server.start());
        const std::uint16_t port = server.bound_port();
        CHECK(port > 0U);

        // ------------------------------------------------------------------
        // 场景 1：Ping/Pong 心跳 + 坏 JSON 容错不断连 + 挂单与撤单闭环
        // ------------------------------------------------------------------
        {
            WsTestClient cli;
            CHECK(cli.connect_ws(port));

            // 1.1 控制帧 Ping -> Pong
            CHECK(cli.send_all(WebSocketCodec::encode_frame(WsOpcode::Ping, "hb-egw", true)));
            WsFrame pong;
            CHECK(cli.recv_frame(pong));
            CHECK(pong.opcode == WsOpcode::Pong && pong.payload == "hb-egw");

            // 1.2 故意发送非法 JSON 与未知品种，验证返回 error JSON 且长连接继续可用
            CHECK(cli.send_text("not-valid-json"));
            WsFrame err1;
            CHECK(cli.recv_frame(err1));
            CHECK(err1.payload.find("\"BadJson\"") != std::string::npos);

            CHECK(cli.send_text(
                R"({"op":"submit","request_id":"egw-unk-1","symbol":"EGW-NONE","client_order_id":"c-unk","order_id":9930000,"account_id":993001,"side":"buy","price_cents":1000,"quantity":1})"));
            WsFrame err2;
            CHECK(cli.recv_frame(err2));
            CHECK(err2.payload.find("\"UnknownSymbol\"") != std::string::npos);

            // 1.3 同一连接继续正常挂单并撤单
            CHECK(cli.send_text(
                R"({"op":"submit","request_id":"egw-sub-1","symbol":"EGW-BTC","client_order_id":"egw-c-1","order_id":9930001,"account_id":993001,"side":"buy","price_cents":1000,"quantity":10})"));
            WsFrame sub_resp;
            CHECK(cli.recv_frame(sub_resp));
            CHECK(sub_resp.payload.find("\"ok\":true") != std::string::npos);
            CHECK(sub_resp.payload.find("\"New\"") != std::string::npos);

            CHECK(cli.send_text(
                R"({"op":"cancel","request_id":"egw-can-1","symbol":"EGW-BTC","order_id":9930001})"));
            WsFrame can_resp;
            CHECK(cli.recv_frame(can_resp));
            CHECK(can_resp.payload.find("\"ok\":true") != std::string::npos);
            CHECK(can_resp.payload.find("\"Cancelled\"") != std::string::npos);

            CHECK(cli.close_gracefully());
        }

        // ------------------------------------------------------------------
        // 场景 2：双线程客户端单次 send 粘包连发 20 单流水线并发撮合成交
        // ------------------------------------------------------------------
        constexpr int kPipelineOrders = 20;
        std::thread seller([&]() {
            WsTestClient s_cli;
            CHECK(s_cli.connect_ws(port));
            std::string sticky_batch;
            for (int i = 0; i < kPipelineOrders; ++i) {
                const std::string sym = (i % 2 == 0) ? "EGW-BTC" : "EGW-ETH";
                const std::string json =
                    "{\"op\":\"submit\",\"request_id\":\"egw-sell-" + std::to_string(i) +
                    "\",\"symbol\":\"" + sym +
                    "\",\"client_order_id\":\"egw-sc-" + std::to_string(i) +
                    "\",\"order_id\":" + std::to_string(9931001 + i) +
                    ",\"account_id\":993002,\"side\":\"sell\",\"price_cents\":1000,\"quantity\":5}";
                sticky_batch.append(WebSocketCodec::encode_client_text(json));
            }
            CHECK(s_cli.send_all(sticky_batch));
            for (int i = 0; i < kPipelineOrders; ++i) {
                WsFrame f;
                CHECK(s_cli.recv_frame(f));
                CHECK(f.payload.find("\"ok\":true") != std::string::npos);
            }
            CHECK(s_cli.close_gracefully());
        });

        std::thread buyer([&]() {
            WsTestClient b_cli;
            CHECK(b_cli.connect_ws(port));
            std::string sticky_batch;
            for (int i = 0; i < kPipelineOrders; ++i) {
                const std::string sym = (i % 2 == 0) ? "EGW-BTC" : "EGW-ETH";
                // 买方出价 1050 吃 1000 卖单（顺带测试跨网关限价差价退还）
                const std::string json =
                    "{\"op\":\"submit\",\"request_id\":\"egw-buy-" + std::to_string(i) +
                    "\",\"symbol\":\"" + sym +
                    "\",\"client_order_id\":\"egw-bc-" + std::to_string(i) +
                    "\",\"order_id\":" + std::to_string(9932001 + i) +
                    ",\"account_id\":993001,\"side\":\"buy\",\"price_cents\":1050,\"quantity\":5}";
                sticky_batch.append(WebSocketCodec::encode_client_text(json));
            }
            CHECK(b_cli.send_all(sticky_batch));
            for (int i = 0; i < kPipelineOrders; ++i) {
                WsFrame f;
                CHECK(b_cli.recv_frame(f));
                CHECK(f.payload.find("\"ok\":true") != std::string::npos);
            }
            CHECK(b_cli.close_gracefully());
        });

        seller.join();
        buyer.join();

        // ------------------------------------------------------------------
        // 场景 3：发单后立即强行闪断 + 新连接瞬间复用 FD（验证 64位 conn_id 零串包！）
        // ------------------------------------------------------------------
        {
            WsTestClient drop_cli;
            CHECK(drop_cli.connect_ws(port));
            std::string burst;
            for (int i = 0; i < 10; ++i) {
                const std::string json =
                    "{\"op\":\"submit\",\"request_id\":\"egw-drop-" + std::to_string(i) +
                    "\",\"symbol\":\"EGW-BTC\",\"client_order_id\":\"egw-dc-" + std::to_string(i) +
                    "\",\"order_id\":" + std::to_string(9933001 + i) +
                    ",\"account_id\":993003,\"side\":\"buy\",\"price_cents\":900,\"quantity\":1}";
                burst.append(WebSocketCodec::encode_client_text(json));
            }
            CHECK(drop_cli.send_all(burst));
            drop_cli.close_abruptly(); // 不等 GroupCommit 回调返回，当场拔网线！

            // 紧接着立刻建立新连接（极大概率复用刚才释放的内核 fd）
            WsTestClient fresh_cli;
            CHECK(fresh_cli.connect_ws(port));
            CHECK(fresh_cli.send_text(R"({"op":"ping","request_id":"egw-fresh-check"})"));
            WsFrame fresh_resp;
            CHECK(fresh_cli.recv_frame(fresh_resp));
            // 断言只收到属于自己的 pong，绝不会混入上一个断线客户的成交单！
            CHECK(fresh_resp.payload.find("\"op\":\"pong\"") != std::string::npos);
            CHECK(fresh_resp.payload.find("\"egw-fresh-check\"") != std::string::npos);
            CHECK(fresh_cli.close_gracefully());
        }

        // 等待全部连接归零并刷齐 MySQL 磁盘
        for (int retry = 0; retry < 50 && server.active_connections() != 0U; ++retry) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(server.active_connections() == 0U);
        CHECK(server.total_accepted() >= 5U);

        engine.flush();
        server.stop();
    }

    // ------------------------------------------------------------------
    // 场景 4：核对 MySQL 物理表总资金与总持仓 100% 守恒（含 993003 的 10 笔未撤挂单冻结款）
    // ------------------------------------------------------------------
    {
        MysqlAccountRepository acc_repo(verify_conn);
        MysqlPositionRepository pos_repo(verify_conn);

        std::int64_t actual_cash_sum = 0;
        std::int64_t acc3_frozen_cash = 0;
        for (std::uint64_t acc = 993001; acc <= 993003; ++acc) {
            const auto a = acc_repo.get_account(acc);
            CHECK(a.has_value());
            if (a.has_value()) {
                actual_cash_sum += (a->cash_available + a->cash_frozen);
                if (acc == 993003) {
                    acc3_frozen_cash = a->cash_frozen;
                }
            }
        }
        CHECK(actual_cash_sum == expected_total_cash);
        CHECK(acc3_frozen_cash == 10 * 900); // 993003 挂出的 10 笔 900 分买单冻结款精准在账

        for (const auto& sym : symbols) {
            std::int64_t pos_sum = 0;
            for (std::uint64_t acc = 993001; acc <= 993003; ++acc) {
                const Position p = pos_repo.get_position(acc, sym).value_or(Position{});
                pos_sum += (p.available + p.frozen);
            }
            CHECK(pos_sum == expected_total_pos);
        }
    }

    // ------------------------------------------------------------------
    // 场景 5（验证 D-010 recover_all()）：模拟重启新建引擎，不手写 add_symbol，
    // 自动找回 EGW-BTC / EGW-ETH 并通过 WebSocket 吃空重启前 993003 遗留的 10 笔买单！
    // ------------------------------------------------------------------
    {
        AsyncMatchingEngine rebooted_engine("localhost", "matching", password, "matching",
                                            2, 128, DurabilityMode::Async);
        CHECK(rebooted_engine.ok());
        CHECK(rebooted_engine.recover_all());
        CHECK(rebooted_engine.has_symbol("EGW-BTC"));
        CHECK(rebooted_engine.has_symbol("EGW-ETH"));

        EpollGatewayConfig cfg2;
        cfg2.bind_ip = "127.0.0.1";
        cfg2.port = 0;
        EpollGatewayServer server2(rebooted_engine, cfg2);
        CHECK(server2.start());

        WsTestClient taker_cli;
        CHECK(taker_cli.connect_ws(server2.bound_port()));
        // 993002 发一笔数量 10、价格 900 的卖单，一口气吃光 993003 重启恢复回来的 10 笔买单！
        CHECK(taker_cli.send_text(
            R"({"op":"submit","request_id":"egw-reboot-eat","symbol":"EGW-BTC","client_order_id":"egw-rc-1","order_id":9939001,"account_id":993002,"side":"sell","price_cents":900,"quantity":10})"));
        WsFrame eat_resp;
        CHECK(taker_cli.recv_frame(eat_resp));
        CHECK(eat_resp.payload.find("\"ok\":true") != std::string::npos);
        CHECK(eat_resp.payload.find("\"Filled\"") != std::string::npos);
        CHECK(taker_cli.close_gracefully());

        rebooted_engine.flush();
        server2.stop();

        // 核验 993003 的 9,000 分冻结款已全部解冻交割清零，持仓增加 10
        MysqlAccountRepository acc_repo(verify_conn);
        MysqlPositionRepository pos_repo(verify_conn);
        const auto acc3 = acc_repo.get_account(993003);
        CHECK(acc3.has_value() && acc3->cash_frozen == 0);
        const Position p3 = pos_repo.get_position(993003, "EGW-BTC").value_or(Position{});
        CHECK(p3.available == kInitPos + 10 && p3.frozen == 0);
    }

    cleanup_egw_db(verify_conn);

    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed!\n";
        return 1;
    }
    std::cout << "All EpollGatewayServer integration tests passed!\n";
    return 0;
}
