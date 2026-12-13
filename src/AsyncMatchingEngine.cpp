// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/AsyncMatchingEngine.h"

#include "matching/OrderBookRecovery.h"
#include "matching/db/MysqlConnection.h"
#include "matching/repository/MysqlAccountRepository.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlPositionRepository.h"
#include "matching/repository/MysqlRequestRepository.h"
#include "matching/repository/MysqlTradeRepository.h"

#include <set>
#include <utility>

namespace matching {

namespace {

bool is_valid_order(const Order& order) {
    return order.id != 0 &&
           order.account_id != 0 &&
           order.price_cents > 0 &&
           order.quantity > 0 &&
           order.filled == 0;
}

SubmitResult make_submit_fail(TradingError error, const Order& order) {
    SubmitResult res;
    res.error = error;
    res.order = order;
    return res;
}

CancelResult make_cancel_fail(TradingError error, const Order& order) {
    CancelResult res;
    res.error = error;
    res.order = order;
    return res;
}

int error_to_code(TradingError error) {
    switch (error) {
    case TradingError::None:                 return 0;
    case TradingError::InvalidOrder:         return 1;
    case TradingError::AccountNotFound:      return 2;
    case TradingError::InsufficientCash:     return 3;
    case TradingError::InsufficientPosition: return 4;
    case TradingError::DuplicateOrder:       return 5;
    case TradingError::OrderNotFound:        return 6;
    case TradingError::OrderNotActive:       return 7;
    case TradingError::SettlementFailed:     return 8;
    case TradingError::RequestPending:       return 9;
    case TradingError::RequestConflict:      return 10;
    }
    return 8;
}

TradingError code_to_error(int code) {
    switch (code) {
    case 0:  return TradingError::None;
    case 1:  return TradingError::InvalidOrder;
    case 2:  return TradingError::AccountNotFound;
    case 3:  return TradingError::InsufficientCash;
    case 4:  return TradingError::InsufficientPosition;
    case 5:  return TradingError::DuplicateOrder;
    case 6:  return TradingError::OrderNotFound;
    case 7:  return TradingError::OrderNotActive;
    case 8:  return TradingError::SettlementFailed;
    case 9:  return TradingError::RequestPending;
    case 10: return TradingError::RequestConflict;
    default: return TradingError::SettlementFailed;
    }
}

void append_field(std::string& out, const std::string& value) {
    out += std::to_string(value.size());
    out += ':';
    out += value;
    out += ';';
}

// 将下单核心参数编码为无歧义“长度:内容;”指纹串，用于拦截同名 request_id 篡改参数的冲突请求
std::string make_submit_fingerprint(const Order& order,
                                    const std::string& symbol,
                                    const std::string& client_order_id) {
    std::string out = "v1;submit;";
    append_field(out, std::to_string(order.account_id));
    append_field(out, std::to_string(order.id));
    append_field(out, symbol);
    append_field(out, std::to_string(static_cast<int>(order.side)));
    append_field(out, std::to_string(order.price_cents));
    append_field(out, std::to_string(order.quantity));
    append_field(out, client_order_id);
    return out;
}

std::string make_cancel_fingerprint(std::uint64_t order_id) {
    std::string out = "v1;cancel;";
    append_field(out, std::to_string(order_id));
    return out;
}

std::string make_client_order_key(std::uint64_t account_id,
                                  const std::string& client_order_id) {
    return std::to_string(account_id) + ":" + client_order_id;
}

bool submit_request_matches(const RequestLog& request,
                            const Order& order,
                            const std::string& symbol,
                            const std::string& client_order_id) {
    if (request.command != RequestCommand::Submit) {
        return false;
    }
    if (request.account_id != order.account_id) {
        return false;
    }
    if (request.order_id && *request.order_id != order.id) {
        return false;
    }
    if (!request.request_fingerprint.empty()) {
        return request.request_fingerprint ==
               make_submit_fingerprint(order, symbol, client_order_id);
    }
    return true;
}

bool cancel_request_matches(const RequestLog& request,
                            std::uint64_t order_id) {
    if (request.command != RequestCommand::Cancel) {
        return false;
    }
    if (!request.order_id.has_value() || *request.order_id != order_id) {
        return false;
    }
    if (!request.request_fingerprint.empty()) {
        return request.request_fingerprint == make_cancel_fingerprint(order_id);
    }
    return true;
}

} // namespace

AsyncMatchingEngine::AsyncMatchingEngine(std::string host,
                                         std::string user,
                                         std::string password,
                                         std::string database,
                                         std::size_t worker_count,
                                         std::size_t db_batch_size,
                                         DurabilityMode mode)
    : host_(std::move(host)),
      user_(std::move(user)),
      password_(std::move(password)),
      database_(std::move(database)),
      mode_(mode),
      db_writer_(host_, user_, password_, database_, db_batch_size) {
    if (!db_writer_.ok()) {
        return;
    }

    // 开机预热（调用 D-013a 接口）：一次性把账户、持仓、成交号、历史幂等表装入内存
    MysqlConnection boot_conn(host_, user_, password_, database_);
    if (!boot_conn.ok()) {
        return;
    }

    MysqlAccountRepository accounts_repo(boot_conn);
    for (const Account& acc : accounts_repo.list_accounts()) {
        ledger_.restore_account(acc);
    }

    MysqlPositionRepository positions_repo(boot_conn);
    for (const PositionRecord& pos : positions_repo.list_positions()) {
        ledger_.restore_position(pos.account_id, pos.symbol, pos.position);
    }

    MysqlTradeRepository trades_repo(boot_conn);
    const std::uint64_t next_tid = trades_repo.next_trade_id();
    if (next_tid == 0) {
        return;
    }
    next_trade_id_.store(next_tid);

    MysqlRequestRepository requests_repo(boot_conn);
    for (RequestLog& log : requests_repo.list_requests()) {
        CachedRequest cached;
        std::string req_id = log.request_id;
        cached.log = std::move(log);
        requests_.emplace(std::move(req_id), std::move(cached));
    }

    // 启动分片 SymbolWorker 线程组：先建好全部槽位，再逐个启动线程（确保线程一跑起来就能安全读取 workers_[i]）
    const std::size_t n_workers = (worker_count == 0) ? 1 : worker_count;
    workers_.reserve(n_workers);
    for (std::size_t i = 0; i < n_workers; ++i) {
        workers_.push_back(std::make_unique<SymbolWorker>());
    }
    for (std::size_t i = 0; i < n_workers; ++i) {
        workers_[i]->thread = std::thread(&AsyncMatchingEngine::worker_loop, this, i);
    }

    ok_ = true;
}

AsyncMatchingEngine::~AsyncMatchingEngine() {
    // 1. 先关停所有前台 SymbolWorker，确保不再往 AsyncDbWriter 投递新事件
    for (auto& worker : workers_) {
        {
            std::lock_guard<std::mutex> lock(worker->queue_mutex);
            worker->stopping = true;
        }
        worker->cv.notify_all();
    }
    for (auto& worker : workers_) {
        if (worker->thread.joinable()) {
            worker->thread.join();
        }
    }
    // 2. 再排空并刷盘 AsyncDbWriter
    db_writer_.stop();
}

bool AsyncMatchingEngine::add_symbol(const std::string& symbol) {
    if (!ok_ || symbol.empty()) {
        return false;
    }

    std::lock_guard<std::mutex> route_lock(route_mutex_);
    if (symbol_to_worker_.count(symbol) != 0) {
        return false;
    }

    MysqlConnection conn(host_, user_, password_, database_);
    if (!conn.ok()) {
        return false;
    }

    auto book = std::make_unique<OrderBook>(symbol, &next_trade_id_);
    if (!recover_order_book(*book, conn, symbol)) {
        return false;
    }

    // 加载该品种历史全状态订单的 order_id 和 client_order_id 进内存唯一集合，防唯一键撞车
    MysqlOrderRepository orders_repo(conn);
    const std::vector<OrderRecord> all_orders =
        orders_repo.list_orders_by_symbol(symbol);
    {
        std::lock_guard<std::mutex> state_lock(state_mutex_);
        for (const OrderRecord& rec : all_orders) {
            known_order_ids_.insert(rec.order.id);
            known_client_orders_.insert(
                make_client_order_key(rec.order.account_id, rec.client_order_id));
        }
    }

    const std::size_t worker_idx = symbol_to_worker_.size() % workers_.size();
    SymbolWorker& worker = *workers_[worker_idx];
    {
        std::lock_guard<std::mutex> qlock(worker.queue_mutex);
        worker.books.emplace(symbol, std::move(book));
    }
    symbol_to_worker_.emplace(symbol, worker_idx);
    return true;
}

bool AsyncMatchingEngine::has_symbol(const std::string& symbol) const {
    std::lock_guard<std::mutex> route_lock(route_mutex_);
    return symbol_to_worker_.count(symbol) != 0;
}

bool AsyncMatchingEngine::recover_all() {
    if (!ok_) {
        return false;
    }
    MysqlConnection boot_conn(host_, user_, password_, database_);
    if (!boot_conn.ok()) {
        return false;
    }
    MysqlOrderRepository orders_repo(boot_conn);
    for (const std::string& sym : orders_repo.list_distinct_symbols()) {
        if (!has_symbol(sym)) {
            if (!add_symbol(sym)) {
                return false;
            }
        }
    }
    return true;
}

void AsyncMatchingEngine::submit_async(const std::string& symbol,
                                       Order order,
                                       std::string request_id,
                                       std::string client_order_id,
                                       SubmitCallback callback) {
    std::size_t worker_idx = 0;
    {
        std::lock_guard<std::mutex> route_lock(route_mutex_);
        auto it = symbol_to_worker_.find(symbol);
        if (it == symbol_to_worker_.end()) {
            if (callback != nullptr) {
                callback(make_submit_fail(TradingError::InvalidOrder, order));
            }
            return;
        }
        worker_idx = it->second;
    }

    WorkerCommand cmd;
    cmd.type = WorkerCmdType::Submit;
    cmd.symbol = symbol;
    cmd.order = order;
    cmd.request_id = std::move(request_id);
    cmd.client_order_id = std::move(client_order_id);
    cmd.on_submit = std::move(callback);

    SymbolWorker& worker = *workers_[worker_idx];
    {
        std::lock_guard<std::mutex> qlock(worker.queue_mutex);
        if (worker.stopping) {
            if (cmd.on_submit != nullptr) {
                cmd.on_submit(make_submit_fail(TradingError::SettlementFailed, order));
            }
            return;
        }
        worker.queue.push_back(std::move(cmd));
    }
    worker.cv.notify_one();
}

void AsyncMatchingEngine::cancel_async(const std::string& symbol,
                                       std::uint64_t order_id,
                                       std::string request_id,
                                       CancelCallback callback) {
    std::size_t worker_idx = 0;
    {
        std::lock_guard<std::mutex> route_lock(route_mutex_);
        auto it = symbol_to_worker_.find(symbol);
        if (it == symbol_to_worker_.end()) {
            if (callback != nullptr) {
                callback(make_cancel_fail(TradingError::InvalidOrder, Order{}));
            }
            return;
        }
        worker_idx = it->second;
    }

    WorkerCommand cmd;
    cmd.type = WorkerCmdType::Cancel;
    cmd.symbol = symbol;
    cmd.cancel_order_id = order_id;
    cmd.request_id = std::move(request_id);
    cmd.on_cancel = std::move(callback);

    SymbolWorker& worker = *workers_[worker_idx];
    {
        std::lock_guard<std::mutex> qlock(worker.queue_mutex);
        if (worker.stopping) {
            if (cmd.on_cancel != nullptr) {
                cmd.on_cancel(make_cancel_fail(TradingError::SettlementFailed, Order{}));
            }
            return;
        }
        worker.queue.push_back(std::move(cmd));
    }
    worker.cv.notify_one();
}

SubmitResult AsyncMatchingEngine::submit(const std::string& symbol,
                                         Order order,
                                         const std::string& request_id,
                                         const std::string& client_order_id) {
    std::mutex done_mtx;
    std::condition_variable done_cv;
    bool finished = false;
    SubmitResult out;

    submit_async(symbol, order, request_id, client_order_id,
                 [&](SubmitResult res) {
                     {
                         std::lock_guard<std::mutex> lk(done_mtx);
                         out = std::move(res);
                         finished = true;
                     }
                     done_cv.notify_one();
                 });

    std::unique_lock<std::mutex> lk(done_mtx);
    done_cv.wait(lk, [&] { return finished; });
    return out;
}

CancelResult AsyncMatchingEngine::cancel(const std::string& symbol,
                                         std::uint64_t order_id,
                                         const std::string& request_id) {
    std::mutex done_mtx;
    std::condition_variable done_cv;
    bool finished = false;
    CancelResult out;

    cancel_async(symbol, order_id, request_id,
                 [&](CancelResult res) {
                     {
                         std::lock_guard<std::mutex> lk(done_mtx);
                         out = std::move(res);
                         finished = true;
                     }
                     done_cv.notify_one();
                 });

    std::unique_lock<std::mutex> lk(done_mtx);
    done_cv.wait(lk, [&] { return finished; });
    return out;
}

void AsyncMatchingEngine::flush() {
    db_writer_.flush();
}

std::optional<Account> AsyncMatchingEngine::get_account(
    std::uint64_t account_id) const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return ledger_.get_account(account_id);
}

Position AsyncMatchingEngine::get_position(std::uint64_t account_id,
                                           const std::string& symbol) const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return ledger_.get_position(account_id, symbol);
}

void AsyncMatchingEngine::worker_loop(std::size_t worker_idx) {
    SymbolWorker& worker = *workers_[worker_idx];
    std::deque<WorkerCommand> local_batch;

    while (true) {
        {
            std::unique_lock<std::mutex> qlock(worker.queue_mutex);
            worker.cv.wait(qlock, [&] {
                return worker.stopping || !worker.queue.empty();
            });
            if (worker.queue.empty() && worker.stopping) {
                break;
            }
            // O(1) 指针互换整批端走队列，最小化 queue_mutex 持锁时间
            local_batch.swap(worker.queue);
        }

        while (!local_batch.empty()) {
            WorkerCommand cmd = std::move(local_batch.front());
            local_batch.pop_front();

            auto book_it = worker.books.find(cmd.symbol);
            if (book_it == worker.books.end()) {
                if (cmd.type == WorkerCmdType::Submit && cmd.on_submit != nullptr) {
                    cmd.on_submit(make_submit_fail(TradingError::InvalidOrder, cmd.order));
                } else if (cmd.type == WorkerCmdType::Cancel && cmd.on_cancel != nullptr) {
                    cmd.on_cancel(make_cancel_fail(TradingError::InvalidOrder, Order{}));
                }
                continue;
            }

            OrderBook& book = *book_it->second;
            if (cmd.type == WorkerCmdType::Submit) {
                process_submit_on_worker(
                    book, cmd.order, cmd.request_id, cmd.client_order_id,
                    std::move(cmd.on_submit));
            } else {
                process_cancel_on_worker(
                    book, cmd.cancel_order_id, cmd.request_id,
                    std::move(cmd.on_cancel));
            }
        }
    }
}

void AsyncMatchingEngine::process_submit_on_worker(
    OrderBook& book,
    Order order,
    const std::string& request_id,
    const std::string& client_order_id,
    SubmitCallback callback) {
    const std::string& symbol = book.symbol();
    const std::string fingerprint =
        make_submit_fingerprint(order, symbol, client_order_id);

    // 统一结果投递助手：
    // - Async 模式：立即执行 callback 返回给客户端，事件异步入队；
    // - GroupCommit 模式：把 callback 移动捕获到 ev->on_committed 上，等后台 COMMIT 刷盘成功后再通知客户端！
    auto finish_with_event = [&](SubmitResult res, std::optional<PersistEvent> ev) {
        if (!ev.has_value()) {
            if (callback != nullptr) {
                callback(std::move(res));
            }
            return;
        }
        if (mode_ == DurabilityMode::GroupCommit && callback != nullptr) {
            ev->on_committed = [cb = std::move(callback), res = std::move(res)](bool ok) mutable {
                if (!ok) {
                    cb(make_submit_fail(TradingError::SettlementFailed, res.order));
                } else {
                    cb(std::move(res));
                }
            };
            db_writer_.enqueue(std::move(*ev));
        } else {
            db_writer_.enqueue(std::move(*ev));
            if (callback != nullptr) {
                callback(std::move(res));
            }
        }
    };

    // 第 1 阶段（无锁并行）：在当前 Worker 专属的 OrderBook 上只读预演撮合
    bool stateless_ok = is_valid_order(order) &&
                        !request_id.empty() &&
                        !client_order_id.empty();
    MatchPlan plan;
    std::vector<std::int64_t> trade_buy_limits;

    if (stateless_ok) {
        plan = book.plan_limit_order(order);
        if (!plan.rejected) {
            trade_buy_limits.reserve(plan.trades.size());
            for (const Trade& tr : plan.trades) {
                if (order.side == Side::Buy) {
                    trade_buy_limits.push_back(order.price_cents);
                } else {
                    const Order* resting_buy = book.find_order(tr.buy_order_id);
                    if (resting_buy == nullptr) {
                        stateless_ok = false;
                        break;
                    }
                    trade_buy_limits.push_back(resting_buy->price_cents);
                }
            }
        }
    }

    // 第 2 阶段（微秒级加锁审判）：幂等检查 + 唯一键检查 + 内存账本冻结交割 + 严格保序入队
    std::optional<RequestLog> cold_replay_log;
    SubmitResult immediate_result;
    bool has_immediate_result = false;

    {
        std::lock_guard<std::mutex> lock(state_mutex_);

        if (!request_id.empty()) {
            auto req_it = requests_.find(request_id);
            if (req_it != requests_.end()) {
                const RequestLog& existing = req_it->second.log;
                if (!submit_request_matches(existing, order, symbol, client_order_id)) {
                    immediate_result = make_submit_fail(TradingError::RequestConflict, order);
                    has_immediate_result = true;
                } else if (existing.status == RequestStatus::Failed) {
                    immediate_result = make_submit_fail(
                        code_to_error(existing.response_code), order);
                    has_immediate_result = true;
                } else if (existing.status == RequestStatus::Done && existing.response_code == 0) {
                    if (req_it->second.submit_result.has_value()) {
                        immediate_result = *req_it->second.submit_result;
                        has_immediate_result = true;
                    } else {
                        cold_replay_log = existing;
                    }
                } else {
                    immediate_result = make_submit_fail(TradingError::RequestPending, order);
                    has_immediate_result = true;
                }
            }
        }

        if (!has_immediate_result && !cold_replay_log.has_value()) {
            auto make_fail_event = [&](TradingError err) -> std::optional<PersistEvent> {
                if (request_id.empty() || order.account_id == 0) {
                    return std::nullopt;
                }
                RequestLog log;
                log.request_id = request_id;
                log.request_fingerprint = fingerprint;
                log.account_id = order.account_id;
                log.command = RequestCommand::Submit;
                log.status = RequestStatus::Failed;
                log.response_code = error_to_code(err);

                CachedRequest cached;
                cached.log = log;
                cached.submit_result = make_submit_fail(err, order);
                requests_.emplace(request_id, std::move(cached));

                PersistEvent ev;
                ev.request = std::move(log);
                return ev;
            };

            const std::string client_key =
                make_client_order_key(order.account_id, client_order_id);

            if (!stateless_ok) {
                finish_with_event(make_submit_fail(TradingError::InvalidOrder, order),
                                  make_fail_event(TradingError::InvalidOrder));
                return;
            }
            if (known_order_ids_.count(order.id) != 0 ||
                known_client_orders_.count(client_key) != 0) {
                finish_with_event(make_submit_fail(TradingError::DuplicateOrder, order),
                                  make_fail_event(TradingError::DuplicateOrder));
                return;
            }
            if (plan.rejected) {
                finish_with_event(make_submit_fail(TradingError::InvalidOrder, order),
                                  make_fail_event(TradingError::InvalidOrder));
                return;
            }
            if (!ledger_.get_account(order.account_id).has_value()) {
                finish_with_event(make_submit_fail(TradingError::AccountNotFound, order),
                                  make_fail_event(TradingError::AccountNotFound));
                return;
            }

            if (order.side == Side::Buy) {
                const std::int64_t amount = order.price_cents * order.quantity;
                if (!ledger_.freeze_cash(order.account_id, amount)) {
                    finish_with_event(make_submit_fail(TradingError::InsufficientCash, order),
                                      make_fail_event(TradingError::InsufficientCash));
                    return;
                }
            } else {
                if (!ledger_.freeze_position(order.account_id, symbol, order.quantity)) {
                    finish_with_event(make_submit_fail(TradingError::InsufficientPosition, order),
                                      make_fail_event(TradingError::InsufficientPosition));
                    return;
                }
            }

            // 全部校验通过：执行内存成交交割与自成交剩余解冻
            std::set<std::uint64_t> touched_acc_ids;
            touched_acc_ids.insert(order.account_id);

            for (std::size_t i = 0; i < plan.trades.size(); ++i) {
                const Trade& tr = plan.trades[i];
                touched_acc_ids.insert(tr.buyer_account_id);
                touched_acc_ids.insert(tr.seller_account_id);

                ledger_.settle_trade(
                    tr.buyer_account_id,
                    tr.seller_account_id,
                    symbol,
                    tr.price_cents,
                    trade_buy_limits[i],
                    tr.quantity);
            }

            if (plan.incoming_order.status == OrderStatus::Cancelled &&
                plan.incoming_order.remaining() > 0) {
                if (order.side == Side::Buy) {
                    ledger_.release_cash(
                        order.account_id,
                        order.price_cents * plan.incoming_order.remaining());
                } else {
                    ledger_.release_position(
                        order.account_id, symbol, plan.incoming_order.remaining());
                }
            }

            known_order_ids_.insert(order.id);
            known_client_orders_.insert(client_key);

            SubmitResult success_res;
            success_res.error = TradingError::None;
            success_res.order = plan.incoming_order;
            success_res.trades = plan.trades;

            RequestLog req_log;
            req_log.request_id = request_id;
            req_log.request_fingerprint = fingerprint;
            req_log.account_id = order.account_id;
            req_log.command = RequestCommand::Submit;
            req_log.order_id = plan.incoming_order.id;
            req_log.status = RequestStatus::Done;
            req_log.response_code = 0;

            CachedRequest cached;
            cached.log = req_log;
            cached.submit_result = success_res;
            requests_.emplace(request_id, std::move(cached));

            PersistEvent ev;
            ev.request = std::move(req_log);

            OrderRecord new_rec;
            new_rec.order = plan.incoming_order;
            new_rec.symbol = symbol;
            new_rec.client_order_id = client_order_id;
            ev.new_order = std::move(new_rec);

            ev.updated_orders.reserve(plan.resting_updates.size());
            for (const RestingOrderUpdate& item : plan.resting_updates) {
                OrderRecord upd_rec;
                upd_rec.order = item.updated_order;
                upd_rec.symbol = symbol;
                ev.updated_orders.push_back(std::move(upd_rec));
            }

            ev.trades.reserve(plan.trades.size());
            for (const Trade& tr : plan.trades) {
                TradeRecord tr_rec;
                tr_rec.trade = tr;
                tr_rec.symbol = symbol;
                ev.trades.push_back(std::move(tr_rec));
            }

            const bool position_changed = (order.side == Side::Sell) || !plan.trades.empty();
            for (std::uint64_t acc_id : touched_acc_ids) {
                if (auto acc = ledger_.get_account(acc_id)) {
                    ev.touched_accounts.push_back(*acc);
                }
                if (position_changed) {
                    PositionRecord pos_rec;
                    pos_rec.account_id = acc_id;
                    pos_rec.symbol = symbol;
                    pos_rec.position = ledger_.get_position(acc_id, symbol);
                    ev.touched_positions.push_back(std::move(pos_rec));
                }
            }

            // 更新本 Worker 专属 OrderBook，并在 state_mutex_ 保护下将事件保序送入 AsyncDbWriter
            book.apply_match_plan(plan);
            finish_with_event(std::move(success_res), std::move(ev));
            return;
        }
    }

    if (has_immediate_result) {
        if (callback != nullptr) {
            callback(std::move(immediate_result));
        }
        return;
    }

    SubmitResult cold_res = replay_historical_submit(*cold_replay_log);
    if (callback != nullptr) {
        callback(std::move(cold_res));
    }
}

void AsyncMatchingEngine::process_cancel_on_worker(
    OrderBook& book,
    std::uint64_t order_id,
    const std::string& request_id,
    CancelCallback callback) {
    const std::string& symbol = book.symbol();
    const std::string fingerprint = make_cancel_fingerprint(order_id);

    const Order* found = (order_id != 0) ? book.find_order(order_id) : nullptr;
    const std::uint64_t owner_account = (found != nullptr) ? found->account_id : 0;

    auto finish_cancel = [&](CancelResult res, std::optional<PersistEvent> ev) {
        if (!ev.has_value()) {
            if (callback != nullptr) {
                callback(std::move(res));
            }
            return;
        }
        if (mode_ == DurabilityMode::GroupCommit && callback != nullptr) {
            ev->on_committed = [cb = std::move(callback), res = std::move(res)](bool ok) mutable {
                if (!ok) {
                    cb(make_cancel_fail(TradingError::SettlementFailed, res.order));
                } else {
                    cb(std::move(res));
                }
            };
            db_writer_.enqueue(std::move(*ev));
        } else {
            db_writer_.enqueue(std::move(*ev));
            if (callback != nullptr) {
                callback(std::move(res));
            }
        }
    };

    std::optional<RequestLog> cold_replay_log;
    CancelResult immediate_result;
    bool has_immediate_result = false;

    {
        std::lock_guard<std::mutex> lock(state_mutex_);

        if (!request_id.empty()) {
            auto req_it = requests_.find(request_id);
            if (req_it != requests_.end()) {
                const RequestLog& existing = req_it->second.log;
                if (!cancel_request_matches(existing, order_id)) {
                    immediate_result = make_cancel_fail(TradingError::RequestConflict, Order{});
                    has_immediate_result = true;
                } else if (existing.status == RequestStatus::Failed) {
                    immediate_result = make_cancel_fail(
                        code_to_error(existing.response_code), Order{});
                    has_immediate_result = true;
                } else if (existing.status == RequestStatus::Done && existing.response_code == 0) {
                    if (req_it->second.cancel_result.has_value()) {
                        immediate_result = *req_it->second.cancel_result;
                        has_immediate_result = true;
                    } else {
                        cold_replay_log = existing;
                    }
                } else {
                    immediate_result = make_cancel_fail(TradingError::RequestPending, Order{});
                    has_immediate_result = true;
                }
            }
        }

        if (!has_immediate_result && !cold_replay_log.has_value()) {
            auto make_cancel_fail_event = [&](TradingError err, const Order& snap)
                -> std::optional<PersistEvent> {
                if (request_id.empty() || owner_account == 0) {
                    return std::nullopt;
                }
                RequestLog log;
                log.request_id = request_id;
                log.request_fingerprint = fingerprint;
                log.account_id = owner_account;
                log.command = RequestCommand::Cancel;
                log.order_id = order_id;
                log.status = RequestStatus::Failed;
                log.response_code = error_to_code(err);

                CachedRequest cached;
                cached.log = log;
                cached.cancel_result = make_cancel_fail(err, snap);
                requests_.emplace(request_id, std::move(cached));

                PersistEvent ev;
                ev.request = std::move(log);
                return ev;
            };

            if (order_id == 0 || request_id.empty()) {
                finish_cancel(make_cancel_fail(TradingError::InvalidOrder, Order{}),
                              make_cancel_fail_event(TradingError::InvalidOrder, Order{}));
                return;
            }
            if (found == nullptr) {
                finish_cancel(make_cancel_fail(TradingError::OrderNotFound, Order{}),
                              make_cancel_fail_event(TradingError::OrderNotFound, Order{}));
                return;
            }
            if (!found->is_active() || found->remaining() <= 0) {
                finish_cancel(make_cancel_fail(TradingError::OrderNotActive, *found),
                              make_cancel_fail_event(TradingError::OrderNotActive, *found));
                return;
            }

            const std::int64_t rem = found->remaining();
            bool released = false;
            if (found->side == Side::Buy) {
                released = ledger_.release_cash(
                    found->account_id, found->price_cents * rem);
            } else {
                released = ledger_.release_position(
                    found->account_id, symbol, rem);
            }
            if (!released) {
                finish_cancel(make_cancel_fail(TradingError::SettlementFailed, *found),
                              make_cancel_fail_event(TradingError::SettlementFailed, *found));
                return;
            }

            Order cancelled;
            book.cancel_order(order_id, cancelled);

            CancelResult success_res;
            success_res.error = TradingError::None;
            success_res.order = cancelled;

            RequestLog req_log;
            req_log.request_id = request_id;
            req_log.request_fingerprint = fingerprint;
            req_log.account_id = cancelled.account_id;
            req_log.command = RequestCommand::Cancel;
            req_log.order_id = order_id;
            req_log.status = RequestStatus::Done;
            req_log.response_code = 0;

            CachedRequest cached;
            cached.log = req_log;
            cached.cancel_result = success_res;
            requests_.emplace(request_id, std::move(cached));

            PersistEvent ev;
            ev.request = std::move(req_log);

            OrderRecord upd_rec;
            upd_rec.order = cancelled;
            upd_rec.symbol = symbol;
            ev.updated_orders.push_back(std::move(upd_rec));

            if (auto acc = ledger_.get_account(cancelled.account_id)) {
                ev.touched_accounts.push_back(*acc);
            }
            if (cancelled.side == Side::Sell) {
                PositionRecord pos_rec;
                pos_rec.account_id = cancelled.account_id;
                pos_rec.symbol = symbol;
                pos_rec.position = ledger_.get_position(cancelled.account_id, symbol);
                ev.touched_positions.push_back(std::move(pos_rec));
            }

            finish_cancel(std::move(success_res), std::move(ev));
            return;
        }
    }

    if (has_immediate_result) {
        if (callback != nullptr) {
            callback(std::move(immediate_result));
        }
        return;
    }

    CancelResult cold_res = replay_historical_cancel(*cold_replay_log);
    if (callback != nullptr) {
        callback(std::move(cold_res));
    }
}

SubmitResult AsyncMatchingEngine::replay_historical_submit(const RequestLog& log) {
    // 读写一致性屏障：先确保队列中可能关联该历史订单的新近变更全部落盘，再查询 MySQL
    db_writer_.flush();
    if (!log.order_id.has_value()) {
        return make_submit_fail(TradingError::SettlementFailed, Order{});
    }
    MysqlConnection conn(host_, user_, password_, database_);
    if (!conn.ok()) {
        return make_submit_fail(TradingError::SettlementFailed, Order{});
    }
    MysqlOrderRepository orders_repo(conn);
    auto ord = orders_repo.get_order(*log.order_id);
    if (!ord.has_value()) {
        return make_submit_fail(TradingError::SettlementFailed, Order{});
    }
    SubmitResult res;
    res.error = TradingError::None;
    res.order = ord->order;

    MysqlTradeRepository trades_repo(conn);
    for (const TradeRecord& tr : trades_repo.list_trades_by_order(*log.order_id)) {
        res.trades.push_back(tr.trade);
    }
    return res;
}

CancelResult AsyncMatchingEngine::replay_historical_cancel(const RequestLog& log) {
    db_writer_.flush();
    if (!log.order_id.has_value()) {
        return make_cancel_fail(TradingError::SettlementFailed, Order{});
    }
    MysqlConnection conn(host_, user_, password_, database_);
    if (!conn.ok()) {
        return make_cancel_fail(TradingError::SettlementFailed, Order{});
    }
    MysqlOrderRepository orders_repo(conn);
    auto ord = orders_repo.get_order(*log.order_id);
    if (!ord.has_value()) {
        return make_cancel_fail(TradingError::SettlementFailed, Order{});
    }
    CancelResult res;
    res.error = TradingError::None;
    res.order = ord->order;
    return res;
}

} // namespace matching
