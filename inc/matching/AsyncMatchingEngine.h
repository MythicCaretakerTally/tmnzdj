// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/AsyncDbWriter.h"
#include "matching/Ledger.h"
#include "matching/OrderBook.h"
#include "matching/TradingService.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace matching {

// 回包持久性策略：
// - Async：内存校验撮合完成并送入落库队列后立即回包（微秒级低延迟，后台批量刷盘）
// - GroupCommit：将客户端回包挂在 PersistEvent::on_committed 上，等 AsyncDbWriter 完成整批 MySQL COMMIT
//               物理刷盘后再统一触发回包（根除断电幽灵成交，高并发拼车依然具备高吞吐）
enum class DurabilityMode {
    Async,
    GroupCommit
};

class AsyncMatchingEngine {
public:
    using SubmitCallback = std::function<void(SubmitResult)>;
    using CancelCallback = std::function<void(CancelResult)>;

    AsyncMatchingEngine(std::string host,
                        std::string user,
                        std::string password,
                        std::string database,
                        std::size_t worker_count = 4,
                        std::size_t db_batch_size = 256,
                        DurabilityMode mode = DurabilityMode::Async);

    // 严格按序停机：先停所有前台 SymbolWorker，再排空并刷盘 AsyncDbWriter，保证零丢单
    ~AsyncMatchingEngine();

    AsyncMatchingEngine(const AsyncMatchingEngine&) = delete;
    AsyncMatchingEngine& operator=(const AsyncMatchingEngine&) = delete;

    bool ok() const noexcept { return ok_; }

    // 启动阶段注册品种：恢复活跃挂单、序号及历史订单唯一键集合，并轮询绑定到专属 SymbolWorker 分片
    bool add_symbol(const std::string& symbol);
    bool has_symbol(const std::string& symbol) const;

    // D-010 重启多品种全量自动发现与恢复：自动扫描 orders UNION positions 并幂等注册所有存量品种
    bool recover_all();

    // 异步非阻塞接口（供后续 EPOLL + WebSocket 网络 IO 线程直接投递，调用方零阻塞）
    void submit_async(const std::string& symbol,
                      Order order,
                      std::string request_id,
                      std::string client_order_id,
                      SubmitCallback callback);

    void cancel_async(const std::string& symbol,
                      std::uint64_t order_id,
                      std::string request_id,
                      CancelCallback callback);

    // 同步调用接口（内部封装 submit_async + 条件变量等待，签名与旧版 MatchingEngine 完全一致）
    SubmitResult submit(const std::string& symbol,
                        Order order,
                        const std::string& request_id,
                        const std::string& client_order_id);

    CancelResult cancel(const std::string& symbol,
                        std::uint64_t order_id,
                        const std::string& request_id);

    // 阻塞等待截止目前的所有内存交易全部 COMMIT 落入 MySQL 物理磁盘
    void flush();

    // 读取内存实时账户与持仓快照（供测试对账与资产查询）
    std::optional<Account> get_account(std::uint64_t account_id) const;
    Position get_position(std::uint64_t account_id, const std::string& symbol) const;

    std::uint64_t committed_db_batches() const noexcept {
        return db_writer_.committed_batches();
    }
    std::uint64_t committed_db_events() const noexcept {
        return db_writer_.committed_events();
    }

private:
    // 内存幂等缓存项：保存 request_log 元数据与当次运行首次执行结果，热重放直接内存返回
    struct CachedRequest {
        RequestLog log;
        std::optional<SubmitResult> submit_result;
        std::optional<CancelResult> cancel_result;
    };

    enum class WorkerCmdType { Submit, Cancel };
    struct WorkerCommand {
        WorkerCmdType type{WorkerCmdType::Submit};
        std::string symbol;
        Order order;
        std::uint64_t cancel_order_id{0};
        std::string request_id;
        std::string client_order_id;
        SubmitCallback on_submit;
        CancelCallback on_cancel;
    };

    // 分片工作线程上下文：每个 Worker 拥有独立任务队列与若干专属 OrderBook（同品种串行无锁）
    struct SymbolWorker {
        std::mutex queue_mutex;
        std::condition_variable cv;
        std::deque<WorkerCommand> queue;
        bool stopping{false};
        std::unordered_map<std::string, std::unique_ptr<OrderBook>> books;
        std::thread thread;
    };

    void worker_loop(std::size_t worker_idx);

    void process_submit_on_worker(OrderBook& book,
                                  Order order,
                                  const std::string& request_id,
                                  const std::string& client_order_id,
                                  SubmitCallback callback);

    void process_cancel_on_worker(OrderBook& book,
                                  std::uint64_t order_id,
                                  const std::string& request_id,
                                  CancelCallback callback);

    SubmitResult replay_historical_submit(const RequestLog& log);
    CancelResult replay_historical_cancel(const RequestLog& log);

    std::string host_;
    std::string user_;
    std::string password_;
    std::string database_;
    DurabilityMode mode_;

    std::atomic<std::uint64_t> next_trade_id_{1};

    // 全局跨品种共享热状态（临界区仅含纯内存哈希操作与保序入队，耗时约 0.2 微秒）
    mutable std::mutex state_mutex_;
    Ledger ledger_;
    std::unordered_map<std::string, CachedRequest> requests_;
    std::unordered_set<std::uint64_t> known_order_ids_;
    std::unordered_set<std::string> known_client_orders_;

    AsyncDbWriter db_writer_;
    bool ok_{false};

    mutable std::mutex route_mutex_;
    std::unordered_map<std::string, std::size_t> symbol_to_worker_;
    std::vector<std::unique_ptr<SymbolWorker>> workers_;
};

} // namespace matching
