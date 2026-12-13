#include "matching/AsyncMatchingEngine.h"
#include "matching/MysqlLedger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlAccountRepository.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlPositionRepository.h"
#include "matching/repository/MysqlRequestRepository.h"
#include "matching/repository/MysqlTradeRepository.h"

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using matching::Account;
using matching::AsyncMatchingEngine;
using matching::CancelResult;
using matching::DurabilityMode;
using matching::MysqlAccountRepository;
using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlOrderRepository;
using matching::MysqlPositionRepository;
using matching::MysqlRequestRepository;
using matching::MysqlTradeRepository;
using matching::MysqlTransaction;
using matching::Order;
using matching::OrderStatus;
using matching::Position;
using matching::Side;
using matching::SubmitResult;
using matching::TradingError;

static int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::cerr << "CHECK failed: " #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                          \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

static void cleanup_ame_db(MysqlConnection& conn) {
    mysql_query(conn.handle(), "DELETE FROM request_log WHERE request_id LIKE 'ame-%'");
    mysql_query(conn.handle(), "DELETE FROM trades WHERE symbol LIKE 'AME-%'");
    mysql_query(conn.handle(), "DELETE FROM orders WHERE symbol LIKE 'AME-%'");
    mysql_query(conn.handle(), "DELETE FROM positions WHERE account_id BETWEEN 991001 AND 991010");
    mysql_query(conn.handle(), "DELETE FROM accounts WHERE account_id BETWEEN 991001 AND 991010");
}

static Order make_order(std::uint64_t id,
                        std::uint64_t account_id,
                        Side side,
                        std::int64_t price_cents,
                        std::int64_t qty) {
    Order o{};
    o.id = id;
    o.account_id = account_id;
    o.side = side;
    o.price_cents = price_cents;
    o.quantity = qty;
    return o;
}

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
    cleanup_ame_db(verify_conn);

    // 准备测试账户与初始资金/持仓（专用账号段 991001~991005，与其余 23 项测试零交叉）：
    // - 991001：共享现金竞争账号（仅充值 10,000 分，只够挂 1 笔 10*1000 买单）
    // - 991002 ~ 991005：4 个多品种并发交易账号
    const std::vector<std::string> symbols = {
        "AME-BTC", "AME-ETH", "AME-SOL", "AME-BNB", "AME-REBOOT"
    };
    std::int64_t expected_total_cash = 0;
    constexpr std::int64_t kInitPosPerAcc = 10000;

    {
        MysqlTransaction tx(verify_conn);
        CHECK(tx.begin());
        MysqlLedger setup_ledger(verify_conn);

        CHECK(setup_ledger.create_account(991001, 10000));
        expected_total_cash += 10000;

        for (std::uint64_t acc = 991002; acc <= 991005; ++acc) {
            CHECK(setup_ledger.create_account(acc, 50000000));
            expected_total_cash += 50000000;
            for (const std::string& sym : symbols) {
                CHECK(setup_ledger.deposit_position(acc, sym, kInitPosPerAcc));
            }
        }
        CHECK(tx.commit());
    }

    // =========================================================================
    // 场景 1 & 2：跨品种共享现金防超卖 + 多品种并发撮合/撤单 + 幂等热重放/冲突 + 五表守恒对账
    // =========================================================================
    SubmitResult first_replay_snapshot;
    {
        AsyncMatchingEngine engine("localhost", "matching", password, "matching",
                                   4, 128, DurabilityMode::Async);
        CHECK(engine.ok());
        for (const std::string& sym : symbols) {
            CHECK(engine.add_symbol(sym));
            CHECK(engine.has_symbol(sym));
        }

        // 1) 跨品种共享现金竞争：账号 991001 只有 10,000 分，同时向 AME-BTC 和 AME-ETH 各发 10*1000=10,000 分远端买单，必有且仅有 1 笔成功
        SubmitResult r_btc, r_eth;
        std::thread t1([&]() {
            r_btc = engine.submit("AME-BTC", make_order(8600001, 991001, Side::Buy, 10, 1000),
                                  "ame-shared-btc", "cli-shared-btc");
        });
        std::thread t2([&]() {
            r_eth = engine.submit("AME-ETH", make_order(8600002, 991001, Side::Buy, 10, 1000),
                                  "ame-shared-eth", "cli-shared-eth");
        });
        t1.join();
        t2.join();

        const int ok_cnt = (r_btc.ok() ? 1 : 0) + (r_eth.ok() ? 1 : 0);
        CHECK(ok_cnt == 1);
        if (!r_btc.ok()) {
            CHECK(r_btc.error == TradingError::InsufficientCash);
        } else {
            CHECK(r_eth.error == TradingError::InsufficientCash);
        }
        auto acc_shared = engine.get_account(991001);
        CHECK(acc_shared.has_value());
        if (acc_shared.has_value()) {
            CHECK(acc_shared->cash_available == 0);
            CHECK(acc_shared->cash_frozen == 10000);
        }

        // 2) 幂等热重放与篡改冲突校验 + 重复单号拦截
        const auto s_maker = engine.submit(
            "AME-BTC", make_order(8600010, 991002, Side::Sell, 95, 10),
            "ame-idem-sell", "cli-idem-sell");
        CHECK(s_maker.ok());

        first_replay_snapshot = engine.submit(
            "AME-BTC", make_order(8600011, 991003, Side::Buy, 100, 6),
            "ame-idem-buy", "cli-idem-buy");
        CHECK(first_replay_snapshot.ok());
        CHECK(first_replay_snapshot.trades.size() == 1);
        CHECK(first_replay_snapshot.order.filled == 6);

        const auto acc991003_before = engine.get_account(991003);
        // 原样重发相同 request_id -> 内存热重放原样返回，余额绝不二次扣减
        const auto hot_replay = engine.submit(
            "AME-BTC", make_order(8600011, 991003, Side::Buy, 100, 6),
            "ame-idem-buy", "cli-idem-buy");
        CHECK(hot_replay.ok());
        CHECK(hot_replay.order.id == first_replay_snapshot.order.id);
        CHECK(hot_replay.trades.size() == 1);
        const auto acc991003_after = engine.get_account(991003);
        CHECK(acc991003_before->cash_available == acc991003_after->cash_available);

        // 同 request_id 篡改数量 -> RequestConflict
        const auto conflict_res = engine.submit(
            "AME-BTC", make_order(8600011, 991003, Side::Buy, 100, 99),
            "ame-idem-buy", "cli-idem-buy");
        CHECK(conflict_res.error == TradingError::RequestConflict);

        // 新 request_id 但复用已有 order_id -> DuplicateOrder
        const auto dup_oid = engine.submit(
            "AME-BTC", make_order(8600011, 991003, Side::Buy, 100, 2),
            "ame-dup-oid", "cli-brand-new");
        CHECK(dup_oid.error == TradingError::DuplicateOrder);

        // 3) 4 线程在前 4 个品种上并发混合下单 + 撤单（每品种 100 单，注意 5 个品种映射到 4 个 Worker 还能顺带验证多品种共享同一 Worker！）
        std::vector<std::thread> workers;
        for (std::size_t s = 0; s < 4; ++s) {
            workers.emplace_back([&, s]() {
                const std::string& sym = symbols[s];
                const std::uint64_t base_oid = 8610000 + s * 1000;
                for (std::size_t i = 0; i < 100; ++i) {
                    const std::uint64_t acc = 991002 + (i % 4);
                    const Side side = (i % 2 == 0) ? Side::Sell : Side::Buy;
                    const std::int64_t price = 200 + static_cast<std::int64_t>(i % 5) * 10;
                    const std::uint64_t oid = base_oid + i;
                    const auto res = engine.submit(
                        sym, make_order(oid, acc, side, price, 3),
                        "ame-conc-" + std::to_string(s) + "-" + std::to_string(i),
                        "cli-conc-" + std::to_string(s) + "-" + std::to_string(i));
                    CHECK(res.ok());

                    // 每隔 5 单若仍有未成交挂单余额，立即发起撤单
                    if (i % 5 == 0 && res.order.is_active()) {
                        const auto cres = engine.cancel(
                            sym, oid,
                            "ame-canc-" + std::to_string(s) + "-" + std::to_string(i));
                        CHECK(cres.ok());
                    }
                }
            });
        }
        for (auto& th : workers) {
            th.join();
        }

        // 在第 5 个品种 AME-REBOOT（与 AME-BTC 共享 0 号 Worker）留一笔明确活跃买单，供重启恢复吃单验证
        const auto rest_buy = engine.submit(
            "AME-REBOOT", make_order(8690001, 991004, Side::Buy, 500, 5),
            "ame-rest-buy", "cli-rest-buy");
        CHECK(rest_buy.ok());
        CHECK(rest_buy.order.status == OrderStatus::New);

        // 4) flush() 后校验内存与 MySQL 五张表资产 100% 守恒与一致
        engine.flush();
        CHECK(engine.committed_db_batches() > 0);

        MysqlAccountRepository acc_repo(verify_conn);
        MysqlPositionRepository pos_repo(verify_conn);
        std::int64_t db_total_cash = 0;
        for (std::uint64_t acc_id = 991001; acc_id <= 991005; ++acc_id) {
            const auto mem_acc = engine.get_account(acc_id);
            const auto db_acc = acc_repo.get_account(acc_id);
            CHECK(mem_acc.has_value() && db_acc.has_value());
            if (mem_acc.has_value() && db_acc.has_value()) {
                CHECK(mem_acc->cash_available == db_acc->cash_available);
                CHECK(mem_acc->cash_frozen == db_acc->cash_frozen);
                db_total_cash += db_acc->cash_available + db_acc->cash_frozen;
            }
        }
        CHECK(db_total_cash == expected_total_cash);

        for (const std::string& sym : symbols) {
            std::int64_t sym_total_pos = 0;
            for (std::uint64_t acc_id = 991001; acc_id <= 991005; ++acc_id) {
                const Position mem_pos = engine.get_position(acc_id, sym);
                const Position db_pos = pos_repo.get_position(acc_id, sym).value_or(Position{});
                CHECK(mem_pos.available == db_pos.available);
                CHECK(mem_pos.frozen == db_pos.frozen);
                sym_total_pos += db_pos.available + db_pos.frozen;
            }
            CHECK(sym_total_pos == 4 * kInitPosPerAcc);
        }
    }

    // =========================================================================
    // 场景 3：验证 DurabilityMode::GroupCommit（回包即物理落盘 + 并发拼车组提交）
    // =========================================================================
    {
        AsyncMatchingEngine gc_engine("localhost", "matching", password, "matching",
                                      4, 256, DurabilityMode::GroupCommit);
        CHECK(gc_engine.ok());
        CHECK(gc_engine.add_symbol("AME-BTC"));

        // 同步调 submit，故意【不调用 flush()】，返回瞬间用独立连接查 MySQL 必须已落盘！
        const auto gc_res = gc_engine.submit(
            "AME-BTC", make_order(8691001, 991002, Side::Buy, 120, 2),
            "ame-gc-single", "cli-gc-single");
        CHECK(gc_res.ok());

        MysqlOrderRepository ord_repo(verify_conn);
        MysqlRequestRepository req_repo(verify_conn);
        const auto db_ord = ord_repo.get_order(8691001);
        const auto db_req = req_repo.get_request("ame-gc-single");
        CHECK(db_ord.has_value());
        CHECK(db_req.has_value());

        // 并发流水线投递 80 笔 GroupCommit 订单，验证拼车效果（提交批次数远小于 80）
        const std::uint64_t batches_before = gc_engine.committed_db_batches();
        constexpr int kGcBurst = 80;
        std::mutex done_mtx;
        std::condition_variable done_cv;
        int done_count = 0;

        for (int i = 0; i < kGcBurst; ++i) {
            const std::uint64_t oid = 8692000 + i;
            const std::uint64_t acc = 991002 + (i % 4);
            const Side side = (i % 2 == 0) ? Side::Sell : Side::Buy;
            gc_engine.submit_async(
                "AME-BTC", make_order(oid, acc, side, 150, 1),
                "ame-gc-burst-" + std::to_string(i),
                "cli-gc-burst-" + std::to_string(i),
                [&](SubmitResult r) {
                    CHECK(r.ok());
                    {
                        std::lock_guard<std::mutex> lk(done_mtx);
                        ++done_count;
                    }
                    done_cv.notify_one();
                });
        }
        {
            std::unique_lock<std::mutex> lk(done_mtx);
            done_cv.wait(lk, [&] { return done_count == kGcBurst; });
        }
        const std::uint64_t batches_used = gc_engine.committed_db_batches() - batches_before;
        CHECK(batches_used >= 1 && batches_used < static_cast<std::uint64_t>(kGcBurst));
    }

    // =========================================================================
    // 场景 4：停机重启恢复（冻结余额保留 + 盘口挂单续撮合 + 跨重启冷请求幂等重放 + 历史单号防重）
    // =========================================================================
    {
        AsyncMatchingEngine rebooted("localhost", "matching", password, "matching",
                                     2, 128, DurabilityMode::Async);
        CHECK(rebooted.ok());
        for (const std::string& sym : symbols) {
            CHECK(rebooted.add_symbol(sym));
        }

        // 1) 重启后 991001 的冻结现金 10,000 分完整保留
        const auto acc991001 = rebooted.get_account(991001);
        CHECK(acc991001.has_value());
        if (acc991001.has_value()) {
            CHECK(acc991001->cash_available == 0);
            CHECK(acc991001->cash_frozen == 10000);
        }

        // 2) 跨重启冷请求重放（触发 replay_historical_submit 从 MySQL 捞回原订单与成交明细）
        const auto cold_replay = rebooted.submit(
            "AME-BTC", make_order(8600011, 991003, Side::Buy, 100, 6),
            "ame-idem-buy", "cli-idem-buy");
        CHECK(cold_replay.ok());
        CHECK(cold_replay.order.id == 8600011);
        CHECK(cold_replay.trades.size() == first_replay_snapshot.trades.size());

        // 3) 历史已使用过的 client_order_id 被内存集合直接拦截
        const auto dup_cli = rebooted.submit(
            "AME-BTC", make_order(8699001, 991003, Side::Buy, 100, 1),
            "ame-reboot-dup-cli", "cli-idem-buy");
        CHECK(dup_cli.error == TradingError::DuplicateOrder);

        // 4) 发卖单吃掉重启前留在 AME-REBOOT 盘口上的买单 8690001（价格 500，数量 5）
        const auto eat_resting = rebooted.submit(
            "AME-REBOOT", make_order(8699002, 991005, Side::Sell, 500, 5),
            "ame-eat-resting", "cli-eat-resting");
        CHECK(eat_resting.ok());
        CHECK(eat_resting.trades.size() == 1);
        if (eat_resting.trades.size() == 1) {
            CHECK(eat_resting.trades[0].buy_order_id == 8690001);
            CHECK(eat_resting.trades[0].quantity == 5);
        }

        rebooted.flush();
    }

    cleanup_ame_db(verify_conn);

    if (g_failures == 0) {
        std::cout << "All AsyncMatchingEngine tests passed!\n";
        return 0;
    }
    std::cerr << g_failures << " checks failed!\n";
    return 1;
}
