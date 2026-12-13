// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/gateway/EpollGatewayServer.h"

#include "matching/gateway/GatewayProtocol.h"
#include "matching/gateway/WebSocketCodec.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace matching {

namespace {

constexpr int kMaxEpollEvents = 256;
constexpr std::size_t kBufferCompactThreshold = 32 * 1024; // 游标推进超 32KB 时压缩一次已读前缀

void safe_close_fd(int& fd) noexcept {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

} // namespace

EpollGatewayServer::EpollGatewayServer(AsyncMatchingEngine& engine,
                                       EpollGatewayConfig config)
    : engine_(engine), config_(std::move(config)) {}

EpollGatewayServer::~EpollGatewayServer() {
    stop();
}

bool EpollGatewayServer::start() {
    if (running_.load()) {
        return true;
    }
    if (!engine_.ok()) {
        return false;
    }

    stopping_.store(false);
    wakeup_pending_.store(false);

    // 1. 创建非阻塞监听 Socket
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) {
        return false;
    }

    int opt = 1;
    ::setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(config_.port);
    if (config_.bind_ip.empty() || config_.bind_ip == "0.0.0.0") {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (::inet_pton(AF_INET, config_.bind_ip.c_str(), &addr.sin_addr) != 1) {
        safe_close_fd(listen_fd_);
        return false;
    }

    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        safe_close_fd(listen_fd_);
        return false;
    }

    // 查询实际绑定的端口（支持 port=0 测试动态分配）
    sockaddr_in bound{};
    socklen_t bound_len = sizeof(bound);
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&bound), &bound_len) == 0) {
        bound_port_.store(ntohs(bound.sin_port));
    }

    if (::listen(listen_fd_, config_.listen_backlog) < 0) {
        safe_close_fd(listen_fd_);
        return false;
    }

    // 2. 创建 epoll 实例与跨线程唤醒 eventfd
    epoll_fd_ = ::epoll_create1(EPOLL_CLOEXEC);
    if (epoll_fd_ < 0) {
        safe_close_fd(listen_fd_);
        return false;
    }

    wakeup_fd_ = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (wakeup_fd_ < 0) {
        safe_close_fd(epoll_fd_);
        safe_close_fd(listen_fd_);
        return false;
    }

    epoll_event ev_listen{};
    ev_listen.events = EPOLLIN;
    ev_listen.data.fd = listen_fd_;
    if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, listen_fd_, &ev_listen) < 0) {
        safe_close_fd(wakeup_fd_);
        safe_close_fd(epoll_fd_);
        safe_close_fd(listen_fd_);
        return false;
    }

    epoll_event ev_wake{};
    ev_wake.events = EPOLLIN;
    ev_wake.data.fd = wakeup_fd_;
    if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, wakeup_fd_, &ev_wake) < 0) {
        safe_close_fd(wakeup_fd_);
        safe_close_fd(epoll_fd_);
        safe_close_fd(listen_fd_);
        return false;
    }

    running_.store(true);
    io_thread_ = std::thread(&EpollGatewayServer::event_loop, this);
    return true;
}

void EpollGatewayServer::stop() {
    if (!running_.exchange(false)) {
        return;
    }
    stopping_.store(true);

    // 往 eventfd 写入 1，立刻叫醒正在 epoll_wait 睡眠的 IO 线程
    if (wakeup_fd_ >= 0) {
        const std::uint64_t one = 1ULL;
        const ssize_t ignored = ::write(wakeup_fd_, &one, sizeof(one));
        (void)ignored;
    }

    if (io_thread_.joinable()) {
        io_thread_.join();
    }

    for (auto& kv : conns_by_id_) {
        safe_close_fd(kv.second.fd);
    }
    conns_by_id_.clear();
    fd_to_conn_id_.clear();
    active_conns_.store(0);

    safe_close_fd(wakeup_fd_);
    safe_close_fd(epoll_fd_);
    safe_close_fd(listen_fd_);
}

void EpollGatewayServer::event_loop() {
    std::vector<epoll_event> events(kMaxEpollEvents);

    while (!stopping_.load()) {
        const int n = ::epoll_wait(epoll_fd_, events.data(),
                                   static_cast<int>(events.size()), -1);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        bool need_drain_outbound = false;
        for (int i = 0; i < n; ++i) {
            const int fd = events[i].data.fd;
            const std::uint32_t mask = events[i].events;

            if (fd == listen_fd_) {
                handle_accept();
                continue;
            }
            if (fd == wakeup_fd_) {
                need_drain_outbound = true;
                continue;
            }

            if ((mask & (EPOLLERR | EPOLLHUP)) != 0U) {
                close_connection(fd);
                continue;
            }
            if ((mask & EPOLLIN) != 0U) {
                handle_client_readable(fd);
            }
            // 注意：handle_client_readable 可能已因对端断开将连接关闭，需二次确认存活后再写
            if ((mask & EPOLLOUT) != 0U && fd_to_conn_id_.count(fd) != 0U) {
                handle_client_writable(fd);
            }
        }

        if (need_drain_outbound || wakeup_pending_.load(std::memory_order_acquire)) {
            drain_outbound_queue();
        }
    }
}

void EpollGatewayServer::handle_accept() {
    while (true) {
        sockaddr_in cli_addr{};
        socklen_t cli_len = sizeof(cli_addr);
        const int cfd = ::accept4(listen_fd_, reinterpret_cast<sockaddr*>(&cli_addr),
                                  &cli_len, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break; // 全连接队列已抽干
            }
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        // 交易网关关键调优：禁用 Nagle 算法，小帧回包立即发往网卡，不憋 40ms
        int nodelay = 1;
        ::setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));

        epoll_event ev{};
        ev.events = EPOLLIN;
        ev.data.fd = cfd;
        if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, cfd, &ev) < 0) {
            ::close(cfd);
            continue;
        }

        const std::uint64_t cid = next_conn_id_++;
        ClientConnection conn;
        conn.conn_id = cid;
        conn.fd = cfd;
        conn.rx_buf.reserve(1024);
        conn.tx_buf.reserve(1024);

        conns_by_id_.emplace(cid, std::move(conn));
        fd_to_conn_id_.emplace(cfd, cid);
        active_conns_.fetch_add(1U, std::memory_order_relaxed);
        total_accepted_.fetch_add(1U, std::memory_order_relaxed);
    }
}

void EpollGatewayServer::handle_client_readable(int fd) {
    const auto map_it = fd_to_conn_id_.find(fd);
    if (map_it == fd_to_conn_id_.end()) {
        return;
    }
    const auto conn_it = conns_by_id_.find(map_it->second);
    if (conn_it == conns_by_id_.end()) {
        return;
    }
    ClientConnection& conn = conn_it->second;

    char scratch[8192];
    bool peer_closed = false;
    while (true) {
        const ssize_t n = ::recv(fd, scratch, sizeof(scratch), 0);
        if (n > 0) {
            conn.rx_buf.append(scratch, static_cast<std::size_t>(n));
        } else if (n == 0) {
            peer_closed = true;
            break;
        } else {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break; // 当前内核可读字节已全部抽干
            }
            close_connection(fd);
            return;
        }
    }

    if (!process_client_buffer(conn)) {
        close_connection(fd);
        return;
    }

    if (peer_closed) {
        close_connection(fd);
    }
}

bool EpollGatewayServer::process_client_buffer(ClientConnection& conn) {
    // 阶段 1：若尚未完成 WebSocket 升级握手，先流式解析 HTTP Upgrade 头
    if (conn.state == ConnState::Handshaking) {
        std::size_t consumed = 0;
        WsHandshakeRequest req;
        std::string http_resp;
        const auto hs = WebSocketCodec::try_parse_client_handshake(
            reinterpret_cast<const std::uint8_t*>(conn.rx_buf.data() + conn.rx_offset),
            conn.rx_buf.size() - conn.rx_offset,
            consumed, req, http_resp);

        if (hs == WsHandshakeStatus::NeedMoreData) {
            return true;
        }
        if (hs == WsHandshakeStatus::BadRequest) {
            return false;
        }

        conn.rx_offset += consumed;
        conn.state = ConnState::Open;
        if (!queue_send(conn, http_resp)) {
            return false;
        }
        // 注意：此处不 return！若客户端把握手包和第 1 个下单帧粘在一起发来，继续往下无缝拆帧！
    }

    // 阶段 2：循环拆解所有已收齐的粘包帧
    while (conn.state == ConnState::Open && conn.rx_offset < conn.rx_buf.size()) {
        std::size_t consumed = 0;
        WsFrame frame;
        const auto st = WebSocketCodec::try_decode_frame(
            reinterpret_cast<const std::uint8_t*>(conn.rx_buf.data() + conn.rx_offset),
            conn.rx_buf.size() - conn.rx_offset,
            true, // 服务端强制校验客户端掩码
            config_.max_frame_payload_bytes,
            consumed,
            frame);

        if (st == WsFrameStatus::NeedMoreData) {
            break;
        }
        if (st != WsFrameStatus::Ok) {
            return false; // ProtocolError 或 PayloadTooLarge 立即熔断断开
        }

        conn.rx_offset += consumed;
        total_frames_rx_.fetch_add(1U, std::memory_order_relaxed);

        // RFC 6455：若客户端将文本帧拆片（当前网关要求单帧完整 JSON），按协议错误拦截
        if (!frame.fin || frame.opcode == WsOpcode::Continuation) {
            return false;
        }

        if (frame.opcode == WsOpcode::Text) {
            handle_ws_text_message(conn.conn_id, frame.payload);
        } else if (frame.opcode == WsOpcode::Ping) {
            // 收到心跳 Ping，立即原样打包 Pong 回显
            const std::string pong =
                WebSocketCodec::encode_frame(WsOpcode::Pong, frame.payload, false);
            total_frames_tx_.fetch_add(1U, std::memory_order_relaxed);
            if (!queue_send(conn, pong)) {
                return false;
            }
        } else if (frame.opcode == WsOpcode::Pong) {
            // 单向心跳应答，静默忽略即可
        } else if (frame.opcode == WsOpcode::Close) {
            // 优雅挥手：回发 Close 帧，待发送缓冲排空后关闭 socket
            const std::string close_echo =
                WebSocketCodec::encode_frame(WsOpcode::Close, frame.payload, false);
            conn.state = ConnState::Closing;
            total_frames_tx_.fetch_add(1U, std::memory_order_relaxed);
            if (!queue_send(conn, close_echo)) {
                return false;
            }
            if (conn.tx_offset >= conn.tx_buf.size()) {
                return false; // Close 帧已当场发完，通知外层回收 fd
            }
            break;
        } else {
            return false;
        }
    }

    // 游标归零或定期压缩：平常整包读完直接 O(1) 清零，零 memmove 开销
    if (conn.rx_offset == conn.rx_buf.size()) {
        conn.rx_buf.clear();
        conn.rx_offset = 0;
    } else if (conn.rx_offset >= kBufferCompactThreshold) {
        conn.rx_buf.erase(0, conn.rx_offset);
        conn.rx_offset = 0;
    }
    return true;
}

void EpollGatewayServer::handle_ws_text_message(std::uint64_t conn_id,
                                                const std::string& payload) {
    GatewayParseResult parsed = GatewayProtocol::parse_request(payload);
    if (!parsed.ok) {
        const std::string err_json = GatewayProtocol::serialize_error_response(
            parsed.request_id, parsed.error_code, parsed.error_message);
        enqueue_outbound(conn_id, WebSocketCodec::encode_server_text(err_json));
        return;
    }

    GatewayRequest& req = parsed.request;
    if (req.op == GatewayOp::Ping) {
        const std::string pong_json =
            GatewayProtocol::serialize_pong_response(req.request_id);
        enqueue_outbound(conn_id, WebSocketCodec::encode_server_text(pong_json));
        return;
    }

    if (!engine_.has_symbol(req.symbol)) {
        const std::string err_json = GatewayProtocol::serialize_error_response(
            req.request_id, "UnknownSymbol", "Symbol is not registered on gateway");
        enqueue_outbound(conn_id, WebSocketCodec::encode_server_text(err_json));
        return;
    }

    if (req.op == GatewayOp::Submit) {
        const std::string target_symbol = req.symbol;
        std::string cb_req_id = req.request_id;
        std::string cb_symbol = req.symbol;
        engine_.submit_async(
            target_symbol,
            req.order,
            std::move(req.request_id),
            std::move(req.client_order_id),
            [this, conn_id, req_id = std::move(cb_req_id), sym = std::move(cb_symbol)](
                SubmitResult result) {
                const std::string json =
                    GatewayProtocol::serialize_submit_response(req_id, sym, result);
                enqueue_outbound(conn_id, WebSocketCodec::encode_server_text(json));
            });
        return;
    }

    if (req.op == GatewayOp::Cancel) {
        const std::string target_symbol = req.symbol;
        std::string cb_req_id = req.request_id;
        std::string cb_symbol = req.symbol;
        engine_.cancel_async(
            target_symbol,
            req.cancel_order_id,
            std::move(req.request_id),
            [this, conn_id, req_id = std::move(cb_req_id), sym = std::move(cb_symbol)](
                CancelResult result) {
                const std::string json =
                    GatewayProtocol::serialize_cancel_response(req_id, sym, result);
                enqueue_outbound(conn_id, WebSocketCodec::encode_server_text(json));
            });
    }
}

void EpollGatewayServer::enqueue_outbound(std::uint64_t conn_id,
                                          std::string wire_bytes) {
    {
        std::lock_guard<std::mutex> lock(outbound_mutex_);
        outbound_queue_.push_back(OutboundItem{conn_id, std::move(wire_bytes)});
    }
    // 原子合并唤醒：若已有待处理唤醒信号在途，无需重复执行 write(eventfd) 系统调用
    if (!wakeup_pending_.exchange(true, std::memory_order_acq_rel)) {
        if (wakeup_fd_ >= 0) {
            const std::uint64_t one = 1ULL;
            const ssize_t ignored = ::write(wakeup_fd_, &one, sizeof(one));
            (void)ignored;
        }
    }
}

void EpollGatewayServer::drain_outbound_queue() {
    // 1. 先抽干 eventfd 计数器
    std::uint64_t counter = 0;
    while (::read(wakeup_fd_, &counter, sizeof(counter)) > 0) {
    }

    // 2. 严格先清除 wakeup_pending_ 再加锁 swap 队列，数学上 100% 根除漏唤醒（Lost Wakeup）！
    wakeup_pending_.store(false, std::memory_order_release);

    std::deque<OutboundItem> batch;
    {
        std::lock_guard<std::mutex> lock(outbound_mutex_);
        batch.swap(outbound_queue_);
    }

    for (OutboundItem& item : batch) {
        const auto it = conns_by_id_.find(item.conn_id);
        if (it == conns_by_id_.end()) {
            // 客户端已在异步撮合期间断线关闭：安全丢弃，彻底杜绝新连接复用同 fd 引发的串包泄露
            continue;
        }
        ClientConnection& conn = it->second;
        if (conn.state != ConnState::Open) {
            continue;
        }
        total_frames_tx_.fetch_add(1U, std::memory_order_relaxed);
        if (!queue_send(conn, item.wire_bytes)) {
            close_connection(conn.fd);
        }
    }
}

bool EpollGatewayServer::queue_send(ClientConnection& conn, std::string_view bytes) {
    if (bytes.empty()) {
        return true;
    }

    const std::size_t backlog = conn.tx_buf.size() - conn.tx_offset;
    if (backlog + bytes.size() > config_.max_tx_buffer_bytes) {
        return false; // 慢消费积压超限，保护服务端内存主动断连
    }

    // 快速路径：若此前无积压数据，直接尝试一次非阻塞 send，99.9% 场景零缓冲拷贝、零 epoll_ctl！
    if (backlog == 0U) {
        ssize_t sent = 0;
        do {
            sent = ::send(conn.fd, bytes.data(), bytes.size(), MSG_NOSIGNAL);
        } while (sent < 0 && errno == EINTR);

        if (sent == static_cast<ssize_t>(bytes.size())) {
            return true;
        }
        if (sent < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                return false;
            }
            sent = 0;
        }
        // 仅将未发完的剩余尾巴存入 tx_buf，并挂载 EPOLLOUT 等内核通知可写
        conn.tx_buf.assign(bytes.data() + sent, bytes.size() - static_cast<std::size_t>(sent));
        conn.tx_offset = 0;
        return update_epoll_events(conn, true);
    }

    conn.tx_buf.append(bytes);
    return flush_tx_buffer(conn);
}

void EpollGatewayServer::handle_client_writable(int fd) {
    const auto map_it = fd_to_conn_id_.find(fd);
    if (map_it == fd_to_conn_id_.end()) {
        return;
    }
    const auto conn_it = conns_by_id_.find(map_it->second);
    if (conn_it == conns_by_id_.end()) {
        return;
    }
    ClientConnection& conn = conn_it->second;
    if (!flush_tx_buffer(conn)) {
        close_connection(fd);
        return;
    }
    if (conn.state == ConnState::Closing && conn.tx_offset >= conn.tx_buf.size()) {
        close_connection(fd);
    }
}

bool EpollGatewayServer::flush_tx_buffer(ClientConnection& conn) {
    while (conn.tx_offset < conn.tx_buf.size()) {
        const char* ptr = conn.tx_buf.data() + conn.tx_offset;
        const std::size_t rem = conn.tx_buf.size() - conn.tx_offset;
        const ssize_t sent = ::send(conn.fd, ptr, rem, MSG_NOSIGNAL);
        if (sent > 0) {
            conn.tx_offset += static_cast<std::size_t>(sent);
        } else if (sent < 0 && errno == EINTR) {
            continue;
        } else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (conn.tx_offset >= kBufferCompactThreshold) {
                conn.tx_buf.erase(0, conn.tx_offset);
                conn.tx_offset = 0;
            }
            return update_epoll_events(conn, true);
        } else {
            return false;
        }
    }

    // 积压全部发空：清空缓冲并立即摘除 EPOLLOUT，防止 LT 模式空转唤醒
    conn.tx_buf.clear();
    conn.tx_offset = 0;
    return update_epoll_events(conn, false);
}

bool EpollGatewayServer::update_epoll_events(ClientConnection& conn, bool want_write) {
    if (conn.epoll_out_armed == want_write) {
        return true;
    }
    epoll_event ev{};
    ev.events = EPOLLIN | (want_write ? EPOLLOUT : 0U);
    ev.data.fd = conn.fd;
    if (::epoll_ctl(epoll_fd_, EPOLL_CTL_MOD, conn.fd, &ev) < 0) {
        return false;
    }
    conn.epoll_out_armed = want_write;
    return true;
}

void EpollGatewayServer::close_connection(int fd) {
    const auto map_it = fd_to_conn_id_.find(fd);
    if (map_it == fd_to_conn_id_.end()) {
        return;
    }
    const std::uint64_t cid = map_it->second;
    fd_to_conn_id_.erase(map_it);

    ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
    ::close(fd);

    conns_by_id_.erase(cid);
    active_conns_.fetch_sub(1U, std::memory_order_relaxed);
}

} // namespace matching
