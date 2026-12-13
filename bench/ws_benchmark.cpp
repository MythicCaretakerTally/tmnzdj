#include "matching/AsyncMatchingEngine.h"
#include "matching/MysqlLedger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/gateway/EpollGatewayServer.h"
#include "matching/gateway/WebSocketCodec.h"

#include <algorithm>
#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <string>
#include <sys/epoll.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace matching;

namespace {

using Clock = std::chrono::steady_clock;

void try_raise_nofile_limit() {
    rlimit rl{};
    if (::getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < 16384U) {
        rl.rlim_cur = (rl.rlim_max < 16384U) ? rl.rlim_max : 16384U;
        ::setrlimit(RLIMIT_NOFILE, &rl);
    }
}

void cleanup_wsb_db(MysqlConnection& conn) {
    mysql_query(conn.handle(), "DELETE FROM request_log WHERE request_id LIKE 'wsb-%'");
    mysql_query(conn.handle(), "DELETE FROM trades WHERE symbol LIKE 'WSB-%'");
    mysql_query(conn.handle(), "DELETE FROM orders WHERE symbol LIKE 'WSB-%'");
    mysql_query(conn.handle(), "DELETE FROM positions WHERE account_id BETWEEN 995001 AND 995020");
    mysql_query(conn.handle(), "DELETE FROM accounts WHERE account_id BETWEEN 995001 AND 995020");
}

void seed_wsb_accounts(MysqlConnection& conn, const std::vector<std::string>& symbols) {
    MysqlTransaction tx(conn);
    if (!tx.begin()) {
        std::cerr << "Failed to begin seed transaction\n";
        std::exit(1);
    }
    MysqlLedger ledger(conn);
    // 995001..995004 为买方账户池，995005..995008 为卖方账户池
    for (std::uint64_t acc = 995001; acc <= 995008; ++acc) {
        if (!ledger.create_account(acc, 5000000000LL)) {
            std::cerr << "Failed to create benchmark account " << acc << "\n";
            std::exit(1);
        }
        for (const auto& sym : symbols) {
            if (!ledger.deposit_position(acc, sym, 10000000LL)) {
                std::cerr << "Failed to deposit benchmark position\n";
                std::exit(1);
            }
        }
    }
    if (!tx.commit()) {
        std::cerr << "Failed to commit seed transaction\n";
        std::exit(1);
    }
}

double percentile_us(std::vector<double>& sorted_us, double p) {
    if (sorted_us.empty()) {
        return 0.0;
    }
    const double idx_f = (p / 100.0) * static_cast<double>(sorted_us.size() - 1U);
    const std::size_t idx = static_cast<std::size_t>(idx_f);
    return sorted_us[idx];
}

// 简单可重用线程屏障：确保 1,200 条连接 100% 同时握手完毕在线后，再统一鸣枪开火发单！
class SimpleBarrier {
public:
    explicit SimpleBarrier(std::size_t total) : total_(total) {}

    void arrive_and_wait() {
        std::unique_lock<std::mutex> lock(mu_);
        const std::size_t gen = generation_;
        if (++arrived_ == total_) {
            arrived_ = 0;
            ++generation_;
            cv_.notify_all();
        } else {
            cv_.wait(lock, [&] { return generation_ != gen; });
        }
    }

private:
    std::size_t total_;
    std::size_t arrived_{0};
    std::size_t generation_{0};
    std::mutex mu_;
    std::condition_variable cv_;
};

struct ScenarioConfig {
    std::string title;
    std::string req_prefix;
    std::uint64_t base_order_id{10000000ULL};
    DurabilityMode mode{DurabilityMode::Async};
    std::size_t client_threads{4};
    std::size_t conns_per_thread{300}; // 4 * 300 = 1,200 并发 WebSocket 长连接
    int orders_per_conn{20};           // 1,200 * 20 = 24,000 笔全双工订单往返
    int max_inflight_per_conn{4};      // 单连接异步流水线窗口深度
};

struct ClientConn {
    int fd{-1};
    std::size_t global_idx{0};
    enum class Phase { Connecting, Handshaking, Ready, Trading, Done } phase{Phase::Connecting};
    bool want_write{false};

    std::string ws_key;
    std::string tx_buf;
    std::size_t tx_off{0};
    std::string rx_buf;
    std::size_t rx_off{0};

    // 预构建好该连接待发送的所有带掩码 WebSocket 下单帧，避免秒表内做字符串拼接干扰网络测量
    std::vector<std::string> prebuilt_frames;
    int sent_count{0};
    int recv_count{0};
    std::deque<Clock::time_point> inflight_starts;
};

void set_epoll_mod(int epfd, ClientConn& c, bool want_write) {
    if (c.want_write == want_write) {
        return;
    }
    epoll_event ev{};
    ev.events = EPOLLIN | (want_write ? EPOLLOUT : 0U);
    ev.data.ptr = &c;
    ::epoll_ctl(epfd, EPOLL_CTL_MOD, c.fd, &ev);
    c.want_write = want_write;
}

bool flush_conn_tx(int epfd, ClientConn& c) {
    while (c.tx_off < c.tx_buf.size()) {
        const ssize_t n = ::send(c.fd, c.tx_buf.data() + c.tx_off,
                                 c.tx_buf.size() - c.tx_off, MSG_NOSIGNAL);
        if (n > 0) {
            c.tx_off += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            set_epoll_mod(epfd, c, true);
            return true;
        } else {
            return false;
        }
    }
    c.tx_buf.clear();
    c.tx_off = 0;
    set_epoll_mod(epfd, c, false);
    return true;
}

void pump_window_orders(int epfd, ClientConn& c, int max_inflight) {
    const int total = static_cast<int>(c.prebuilt_frames.size());
    while (c.sent_count < total &&
           (c.sent_count - c.recv_count) < max_inflight) {
        c.inflight_starts.push_back(Clock::now());
        c.tx_buf.append(c.prebuilt_frames[static_cast<std::size_t>(c.sent_count)]);
        ++c.sent_count;
    }
    if (!c.tx_buf.empty()) {
        flush_conn_tx(epfd, c);
    }
}

void run_scenario(const char* password,
                  const std::vector<std::string>& symbols,
                  const ScenarioConfig& sc) {
    {
        MysqlConnection clean_conn("localhost", "matching", password, "matching");
        cleanup_wsb_db(clean_conn);
        seed_wsb_accounts(clean_conn, symbols);
    }

    AsyncMatchingEngine engine("localhost", "matching", password, "matching",
                               4, 256, sc.mode);
    if (!engine.ok() || !engine.recover_all()) {
        std::cerr << "Engine init failed\n";
        std::exit(1);
    }

    EpollGatewayConfig gw_cfg;
    gw_cfg.bind_ip = "127.0.0.1";
    gw_cfg.port = 0;
    gw_cfg.listen_backlog = 4096;
    EpollGatewayServer server(engine, gw_cfg);
    if (!server.start()) {
        std::cerr << "Gateway server start failed\n";
        std::exit(1);
    }
    const std::uint16_t port = server.bound_port();
    const std::size_t total_conns = sc.client_threads * sc.conns_per_thread;
    const std::size_t total_orders =
        total_conns * static_cast<std::size_t>(sc.orders_per_conn);

    SimpleBarrier barrier(sc.client_threads + 1U);
    std::vector<std::vector<double>> thread_rtts(sc.client_threads);
    std::atomic<std::size_t> ok_responses{0};

    std::vector<std::thread> workers;
    workers.reserve(sc.client_threads);

    const auto hs_t0 = Clock::now();

    for (std::size_t tid = 0; tid < sc.client_threads; ++tid) {
        workers.emplace_back([&, tid]() {
            const int epfd = ::epoll_create1(EPOLL_CLOEXEC);
            std::vector<ClientConn> conns(sc.conns_per_thread);
            thread_rtts[tid].reserve(sc.conns_per_thread *
                                     static_cast<std::size_t>(sc.orders_per_conn));

            sockaddr_in srv_addr{};
            srv_addr.sin_family = AF_INET;
            srv_addr.sin_port = htons(port);
            ::inet_pton(AF_INET, "127.0.0.1", &srv_addr.sin_addr);

            // 1. 预先构造该线程 300 条连接的请求帧并发起非阻塞 TCP connect
            for (std::size_t i = 0; i < sc.conns_per_thread; ++i) {
                ClientConn& c = conns[i];
                c.global_idx = tid * sc.conns_per_thread + i;
                c.ws_key = "dGhlIHNhbXBsZSBub25jZQ==";

                const std::size_t sym_idx = c.global_idx % symbols.size();
                const std::string& sym = symbols[sym_idx];
                const bool is_buy = (c.global_idx % 2U == 1U);
                const std::uint64_t acc_id =
                    is_buy ? (995001ULL + sym_idx) : (995005ULL + sym_idx);

                c.prebuilt_frames.reserve(static_cast<std::size_t>(sc.orders_per_conn));
                for (int k = 0; k < sc.orders_per_conn; ++k) {
                    const std::uint64_t oid =
                        sc.base_order_id +
                        c.global_idx * static_cast<std::uint64_t>(sc.orders_per_conn) +
                        static_cast<std::uint64_t>(k) + 1ULL;
                    const std::string req_id =
                        sc.req_prefix + "-" + std::to_string(oid);
                    const std::string json =
                        "{\"op\":\"submit\",\"request_id\":\"" + req_id +
                        "\",\"symbol\":\"" + sym +
                        "\",\"client_order_id\":\"" + req_id +
                        "\",\"order_id\":" + std::to_string(oid) +
                        ",\"account_id\":" + std::to_string(acc_id) +
                        ",\"side\":\"" + (is_buy ? "buy" : "sell") +
                        "\",\"price_cents\":1000,\"quantity\":1}";
                    c.prebuilt_frames.push_back(WebSocketCodec::encode_client_text(json));
                }

                c.fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
                int nodelay = 1;
                ::setsockopt(c.fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

                const int rc = ::connect(c.fd, reinterpret_cast<sockaddr*>(&srv_addr),
                                         sizeof(srv_addr));
                c.tx_buf = WebSocketCodec::build_client_handshake("127.0.0.1", "/ws", c.ws_key);
                c.phase = (rc == 0) ? ClientConn::Phase::Handshaking
                                    : ClientConn::Phase::Connecting;
                c.want_write = true;

                epoll_event ev{};
                ev.events = EPOLLIN | EPOLLOUT;
                ev.data.ptr = &c;
                ::epoll_ctl(epfd, EPOLL_CTL_ADD, c.fd, &ev);
            }

            // 阶段 A：等待全部 300 条连接完成 HTTP 101 WebSocket 握手
            std::size_t ready_conns = 0;
            std::vector<epoll_event> events(256);
            char scratch[8192];

            while (ready_conns < sc.conns_per_thread) {
                const int n = ::epoll_wait(epfd, events.data(),
                                           static_cast<int>(events.size()), 1000);
                for (int idx = 0; idx < n; ++idx) {
                    auto* c = static_cast<ClientConn*>(events[idx].data.ptr);
                    const std::uint32_t mask = events[idx].events;

                    if ((mask & EPOLLOUT) != 0U) {
                        if (c->phase == ClientConn::Phase::Connecting) {
                            c->phase = ClientConn::Phase::Handshaking;
                        }
                        flush_conn_tx(epfd, *c);
                    }
                    if ((mask & EPOLLIN) != 0U) {
                        while (true) {
                            const ssize_t r = ::recv(c->fd, scratch, sizeof(scratch), 0);
                            if (r > 0) {
                                c->rx_buf.append(scratch, static_cast<std::size_t>(r));
                            } else {
                                break;
                            }
                        }
                        if (c->phase == ClientConn::Phase::Handshaking) {
                            std::size_t consumed = 0;
                            const auto st = WebSocketCodec::verify_server_handshake(
                                reinterpret_cast<const std::uint8_t*>(c->rx_buf.data() + c->rx_off),
                                c->rx_buf.size() - c->rx_off,
                                c->ws_key,
                                consumed);
                            if (st == WsHandshakeStatus::Ok) {
                                c->rx_off += consumed;
                                if (c->rx_off == c->rx_buf.size()) {
                                    c->rx_buf.clear();
                                    c->rx_off = 0;
                                }
                                c->phase = ClientConn::Phase::Ready;
                                ++ready_conns;
                            }
                        }
                    }
                }
            }

            // 全员 1,200 连接握手就绪！等待主线程发令枪响！
            barrier.arrive_and_wait();
            barrier.arrive_and_wait();

            // 阶段 B：1,200 条长连接同时开火压测订单往返！
            std::size_t finished_conns = 0;
            for (ClientConn& c : conns) {
                c.phase = ClientConn::Phase::Trading;
                pump_window_orders(epfd, c, sc.max_inflight_per_conn);
            }

            while (finished_conns < sc.conns_per_thread) {
                const int n = ::epoll_wait(epfd, events.data(),
                                           static_cast<int>(events.size()), 1000);
                for (int idx = 0; idx < n; ++idx) {
                    auto* c = static_cast<ClientConn*>(events[idx].data.ptr);
                    const std::uint32_t mask = events[idx].events;

                    if ((mask & EPOLLOUT) != 0U) {
                        flush_conn_tx(epfd, *c);
                    }
                    if ((mask & EPOLLIN) != 0U) {
                        while (true) {
                            const ssize_t r = ::recv(c->fd, scratch, sizeof(scratch), 0);
                            if (r > 0) {
                                c->rx_buf.append(scratch, static_cast<std::size_t>(r));
                            } else {
                                break;
                            }
                        }

                        while (c->rx_off < c->rx_buf.size()) {
                            std::size_t consumed = 0;
                            WsFrame frame;
                            const auto st = WebSocketCodec::try_decode_frame(
                                reinterpret_cast<const std::uint8_t*>(c->rx_buf.data() + c->rx_off),
                                c->rx_buf.size() - c->rx_off,
                                false,
                                WebSocketCodec::kDefaultMaxPayload,
                                consumed,
                                frame);
                            if (st != WsFrameStatus::Ok) {
                                break;
                            }
                            c->rx_off += consumed;
                            const auto now = Clock::now();
                            if (!c->inflight_starts.empty()) {
                                const double rtt_us =
                                    std::chrono::duration<double, std::micro>(
                                        now - c->inflight_starts.front())
                                        .count();
                                c->inflight_starts.pop_front();
                                thread_rtts[tid].push_back(rtt_us);
                            }
                            if (frame.payload.find("\"ok\":true") != std::string::npos) {
                                ok_responses.fetch_add(1U, std::memory_order_relaxed);
                            }
                            ++c->recv_count;
                        }

                        if (c->rx_off == c->rx_buf.size()) {
                            c->rx_buf.clear();
                            c->rx_off = 0;
                        }

                        if (c->phase == ClientConn::Phase::Trading) {
                            pump_window_orders(epfd, *c, sc.max_inflight_per_conn);
                            if (c->recv_count >= sc.orders_per_conn) {
                                c->phase = ClientConn::Phase::Done;
                                ++finished_conns;
                            }
                        }
                    }
                }
            }

            // 订单压测完成，等待主线程记录峰值时间后再优雅关闭连接
            barrier.arrive_and_wait();

            for (ClientConn& c : conns) {
                if (c.fd >= 0) {
                    ::close(c.fd);
                }
            }
            ::close(epfd);
        });
    }

    // 主线程等待 1,200 条连接全部握手就绪
    barrier.arrive_and_wait();
    const auto hs_t1 = Clock::now();
    const double hs_ms =
        std::chrono::duration<double, std::milli>(hs_t1 - hs_t0).count();
    const std::size_t peak_active_conns = server.active_connections();

    // 鸣枪开跑！
    const auto trade_t0 = Clock::now();
    barrier.arrive_and_wait();

    // 等待全部 WebSocket 订单请求-响应往返完成
    barrier.arrive_and_wait();
    const auto trade_t1 = Clock::now();

    // 追加等待 MySQL 双 1 物理刷盘排空
    engine.flush();
    const auto flush_t2 = Clock::now();

    for (auto& th : workers) {
        th.join();
    }
    server.stop();

    const double net_sec = std::chrono::duration<double>(trade_t1 - trade_t0).count();
    const double full_sec = std::chrono::duration<double>(flush_t2 - trade_t0).count();
    const double net_rps = static_cast<double>(total_orders) / net_sec;
    const double persisted_rps = static_cast<double>(total_orders) / full_sec;

    std::vector<double> all_rtts;
    all_rtts.reserve(total_orders);
    for (auto& vec : thread_rtts) {
        all_rtts.insert(all_rtts.end(), vec.begin(), vec.end());
    }
    std::sort(all_rtts.begin(), all_rtts.end());

    std::cout << "\n====================================================================\n";
    std::cout << sc.title << "\n";
    std::cout << "--------------------------------------------------------------------\n";
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "  Concurrent WebSocket Conns : " << peak_active_conns << " / " << total_conns
              << " (Handshake: " << hs_ms << " ms)\n";
    std::cout << "  Total Orders (OK / Sent)   : " << ok_responses.load() << " / " << total_orders << "\n";
    std::cout << "  Gateway + Match Throughput : " << net_rps << " req/s ("
              << (net_sec * 1000.0) << " ms)\n";
    std::cout << "  Full Dual-1 Persisted TPS  : " << persisted_rps << " ops/s ("
              << (full_sec * 1000.0) << " ms, DB batches="
              << engine.committed_db_batches() << ")\n";
    std::cout << "  End-to-End WebSocket RTT   : P50=" << percentile_us(all_rtts, 50.0)
              << " us | P95=" << percentile_us(all_rtts, 95.0)
              << " us | P99=" << percentile_us(all_rtts, 99.0) << " us\n";
    std::cout << "====================================================================\n";

    MysqlConnection clean_conn("localhost", "matching", password, "matching");
    cleanup_wsb_db(clean_conn);
}

} // namespace

int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    try_raise_nofile_limit();

    const std::vector<std::string> symbols = {
        "WSB-BTC", "WSB-ETH", "WSB-SOL", "WSB-BNB"
    };

    // 场景 0：低排队无拥塞端到端延迟基线（8 并发连接，单连接串行 inflight=1，4,000 单）
    ScenarioConfig low_lat_sc;
    low_lat_sc.title = "[Scenario 0] Uncongested Low-Latency Baseline | 8 Conns, inflight=1 | Async (4,000 Orders)";
    low_lat_sc.req_prefix = "wsb-lat";
    low_lat_sc.base_order_id = 99400000ULL;
    low_lat_sc.mode = DurabilityMode::Async;
    low_lat_sc.client_threads = 4;
    low_lat_sc.conns_per_thread = 2;
    low_lat_sc.orders_per_conn = 500;
    low_lat_sc.max_inflight_per_conn = 1;
    run_scenario(password, symbols, low_lat_sc);

    // 场景 1：1,500 并发长连接标准一问一答（inflight=1，45,000 单全链路往返）
    ScenarioConfig c1500_sc;
    c1500_sc.title = "[Scenario 1A] 1,500 Concurrent WebSocket Conns (inflight=1) | DurabilityMode::Async (45,000 Orders)";
    c1500_sc.req_prefix = "wsb-1500";
    c1500_sc.base_order_id = 99450000ULL;
    c1500_sc.mode = DurabilityMode::Async;
    c1500_sc.client_threads = 4;
    c1500_sc.conns_per_thread = 375; // 4 * 375 = 1,500 并发 WebSocket 长连接
    c1500_sc.orders_per_conn = 30;    // 1,500 * 30 = 45,000 笔订单
    c1500_sc.max_inflight_per_conn = 1;
    run_scenario(password, symbols, c1500_sc);

    // 场景 1B：Async 流水线打满极限模式（1,200 并发 WebSocket 长连接，inflight=4，24,000 单）
    ScenarioConfig async_sc;
    async_sc.title = "[Scenario 1] 1,200 Concurrent WebSocket Conns | DurabilityMode::Async (24,000 Orders)";
    async_sc.req_prefix = "wsb-async";
    async_sc.base_order_id = 99500000ULL;
    async_sc.mode = DurabilityMode::Async;
    async_sc.client_threads = 4;
    async_sc.conns_per_thread = 300;
    async_sc.orders_per_conn = 20;
    async_sc.max_inflight_per_conn = 4;
    run_scenario(password, symbols, async_sc);

    // 场景 2：GroupCommit 防断电幽灵成交模式（1,200 并发 WebSocket 长连接，12,000 单物理落盘后回包）
    ScenarioConfig gc_sc;
    gc_sc.title = "[Scenario 2] 1,200 Concurrent WebSocket Conns | DurabilityMode::GroupCommit (12,000 Orders)";
    gc_sc.req_prefix = "wsb-gc";
    gc_sc.base_order_id = 99600000ULL;
    gc_sc.mode = DurabilityMode::GroupCommit;
    gc_sc.client_threads = 4;
    gc_sc.conns_per_thread = 300;
    gc_sc.orders_per_conn = 10;
    gc_sc.max_inflight_per_conn = 4;
    run_scenario(password, symbols, gc_sc);

    return 0;
}
