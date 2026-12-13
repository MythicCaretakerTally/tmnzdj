#pragma once

#include "matching/AsyncMatchingEngine.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace matching {

struct EpollGatewayConfig {
    std::string bind_ip{"0.0.0.0"};
    std::uint16_t port{9001};                         // 传 0 表示由内核自动分配可用临时端口（便于集成测试）
    int listen_backlog{1024};                         // 全连接队列长度，支撑千连接并发瞬时建连
    std::size_t max_frame_payload_bytes{64 * 1024};   // 单帧最大允许 64KB（超限提前熔断防 OOM）
    std::size_t max_tx_buffer_bytes{4 * 1024 * 1024}; // 单连接最大待发积压 4MB（防慢客户端拖垮内存）
};

// 项目意义：基于 Linux epoll 非阻塞 IO 多路复用 + eventfd 跨线程异步唤醒的高并发 WebSocket 交易网关。
// 单 Reactor IO 线程独占管理全部客户端 socket 生命周期，零 socket 锁对接多线程 AsyncMatchingEngine。
class EpollGatewayServer {
public:
    EpollGatewayServer(AsyncMatchingEngine& engine, EpollGatewayConfig config = {});
    ~EpollGatewayServer();

    EpollGatewayServer(const EpollGatewayServer&) = delete;
    EpollGatewayServer& operator=(const EpollGatewayServer&) = delete;

    // 启动监听 socket、epoll 与后台 IO 事件循环线程
    bool start();

    // 幂等优雅停机：通过 eventfd 瞬间唤醒 epoll_wait，关闭全部连接并回收 IO 线程
    void stop();

    bool running() const noexcept { return running_.load(); }
    std::uint16_t bound_port() const noexcept { return bound_port_.load(); }

    // 压测与测试观测指标
    std::size_t active_connections() const noexcept { return active_conns_.load(); }
    std::uint64_t total_accepted() const noexcept { return total_accepted_.load(); }
    std::uint64_t total_frames_received() const noexcept { return total_frames_rx_.load(); }
    std::uint64_t total_frames_sent() const noexcept { return total_frames_tx_.load(); }

private:
    enum class ConnState {
        Handshaking, // 刚完成 TCP 三次握手，等待 HTTP Upgrade 协议升级
        Open,        // 已完成 101 握手，全双工收发 WebSocket 数据帧
        Closing      // 收到 Close 控制帧，待 tx_buf 中尾包发完后关闭连接
    };

    // 单连接上下文（100% 由 io_thread_ 独占读写，无需加锁）
    struct ClientConnection {
        std::uint64_t conn_id{0}; // 全局唯一单调递增连接号（防关闭后内核复用同一 fd 导致回包串号）
        int fd{-1};
        ConnState state{ConnState::Handshaking};
        bool epoll_out_armed{false}; // 当前是否已在 epoll 中订阅 EPOLLOUT（按需开关防空转）

        std::string rx_buf;          // 接收字节流缓冲
        std::size_t rx_offset{0};    // 接收已消费游标（避免每次拆帧都 erase 平移内存）

        std::string tx_buf;          // 待发送字节流缓冲
        std::size_t tx_offset{0};    // 已写入内核 socket 的偏移游标
    };

    struct OutboundItem {
        std::uint64_t conn_id{0};
        std::string wire_bytes; // 已编码好 WebSocket 帧头的待发送字节流
    };

    void event_loop();
    void handle_accept();
    void handle_client_readable(int fd);
    void handle_client_writable(int fd);
    bool process_client_buffer(ClientConnection& conn);
    void handle_ws_text_message(std::uint64_t conn_id, const std::string& payload);

    void enqueue_outbound(std::uint64_t conn_id, std::string wire_bytes);
    void drain_outbound_queue();

    bool queue_send(ClientConnection& conn, std::string_view bytes);
    bool flush_tx_buffer(ClientConnection& conn);
    bool update_epoll_events(ClientConnection& conn, bool want_write);
    void close_connection(int fd);

    AsyncMatchingEngine& engine_;
    EpollGatewayConfig config_;

    int listen_fd_{-1};
    int epoll_fd_{-1};
    int wakeup_fd_{-1}; // Linux eventfd：供后台撮合/落盘线程零轮询唤醒 epoll_wait

    std::atomic<bool> running_{false};
    std::atomic<bool> stopping_{false};
    std::atomic<std::uint16_t> bound_port_{0};
    std::thread io_thread_;

    // 仅由 io_thread_ 独占访问的连接路由表
    std::uint64_t next_conn_id_{1};
    std::unordered_map<std::uint64_t, ClientConnection> conns_by_id_;
    std::unordered_map<int, std::uint64_t> fd_to_conn_id_;

    // 跨线程 MPSC 完成回包队列（SymbolWorker / AsyncDbWriter 生产 -> io_thread_ 批量消费）
    std::mutex outbound_mutex_;
    std::deque<OutboundItem> outbound_queue_;
    std::atomic<bool> wakeup_pending_{false}; // 合并同一批次内的百次 eventfd 系统调用为 1 次

    std::atomic<std::size_t> active_conns_{0};
    std::atomic<std::uint64_t> total_accepted_{0};
    std::atomic<std::uint64_t> total_frames_rx_{0};
    std::atomic<std::uint64_t> total_frames_tx_{0};
};

} // namespace matching
