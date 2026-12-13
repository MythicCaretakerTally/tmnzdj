// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/MatchingEngine.h"
#include "matching/MysqlLedger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlTradeRepository.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

using matching::MatchingEngine;
using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlTradeRepository;
using matching::MysqlTransaction;
using matching::Order;
using matching::Side;

static int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::cerr << "CHECK failed: " #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                          \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

static void cleanup(MysqlConnection& conn) {
    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id LIKE 'req-d009-%'");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE symbol IN ('BTC-D009', 'ETH-D009')");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE symbol IN ('BTC-D009', 'ETH-D009')");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (970001, 970002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (970001, 970002)");
}

// 项目意义：端到端压测 MatchingEngine 多品种并发撮合的两大核心不变量：
// 1. 不同品种同时成交时，全局原子 next_trade_id_ 保证 trades 主键绝不冲突；
// 2. 同一对账户在两个品种上互换买卖角色高频吃单时，冻结前按 account_id 升序预加锁保证零死锁、总资产严格守恒。
int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    MysqlConnection conn("localhost", "matching", password, "matching");
    if (!conn.ok()) {
        std::cerr << "connect failed: " << conn.error() << "\n";
        return 1;
    }

    const std::uint64_t acc_a = 970001;
    const std::uint64_t acc_b = 970002;
    const char* btc = "BTC-D009";
    const char* eth = "ETH-D009";
    constexpr int kRounds = 15;

    cleanup(conn);

    {
        MysqlTransaction tx(conn);
        CHECK(tx.begin());
        MysqlLedger setup(conn);
        CHECK(setup.create_account(acc_a, 500000));
        CHECK(setup.create_account(acc_b, 500000));
        CHECK(setup.deposit_position(acc_a, eth, 20));
        CHECK(setup.deposit_position(acc_b, btc, 20));
        CHECK(tx.commit());
    }

    {
        MatchingEngine engine("localhost", "matching", password, "matching");
        CHECK(engine.add_symbol(btc));
        CHECK(engine.add_symbol(eth));

        std::atomic<bool> start{false};
        std::atomic<int> ready{0};
        std::atomic<int> thread_failures{0};

        // 线程 1（BTC-D009）：B 挂卖单 @ 9000 -> A 下买单 @ 10000 吃掉（买方=A, 卖方=B）
        std::thread t1([&]() {
            ready.fetch_add(1);
            while (!start.load()) {
                std::this_thread::yield();
            }
            for (int i = 0; i < kRounds; ++i) {
                Order sell{};
                sell.id = 770100 + static_cast<std::uint64_t>(i * 2);
                sell.account_id = acc_b;
                sell.side = Side::Sell;
                sell.price_cents = 9000;
                sell.quantity = 1;

                Order buy{};
                buy.id = 770100 + static_cast<std::uint64_t>(i * 2 + 1);
                buy.account_id = acc_a;
                buy.side = Side::Buy;
                buy.price_cents = 10000;
                buy.quantity = 1;

                const std::string idx = std::to_string(i);
                const auto r1 = engine.submit(
                    btc, sell, "req-d009-btc-s-" + idx, "cli-d009-btc-s-" + idx);
                const auto r2 = engine.submit(
                    btc, buy, "req-d009-btc-b-" + idx, "cli-d009-btc-b-" + idx);
                if (!r1.ok() || !r2.ok() || r2.trades.size() != 1) {
                    ++thread_failures;
                }
            }
        });

        // 线程 2（ETH-D009）：A 挂卖单 @ 8000 -> B 下买单 @ 10000 吃掉（买方=B, 卖方=A，角色完全反转！）
        std::thread t2([&]() {
            ready.fetch_add(1);
            while (!start.load()) {
                std::this_thread::yield();
            }
            for (int i = 0; i < kRounds; ++i) {
                Order sell{};
                sell.id = 770200 + static_cast<std::uint64_t>(i * 2);
                sell.account_id = acc_a;
                sell.side = Side::Sell;
                sell.price_cents = 8000;
                sell.quantity = 1;

                Order buy{};
                buy.id = 770200 + static_cast<std::uint64_t>(i * 2 + 1);
                buy.account_id = acc_b;
                buy.side = Side::Buy;
                buy.price_cents = 10000;
                buy.quantity = 1;

                const std::string idx = std::to_string(i);
                const auto r1 = engine.submit(
                    eth, sell, "req-d009-eth-s-" + idx, "cli-d009-eth-s-" + idx);
                const auto r2 = engine.submit(
                    eth, buy, "req-d009-eth-b-" + idx, "cli-d009-eth-b-" + idx);
                if (!r1.ok() || !r2.ok() || r2.trades.size() != 1) {
                    ++thread_failures;
                }
            }
        });

        while (ready.load() < 2) {
            std::this_thread::yield();
        }
        start.store(true);
        t1.join();
        t2.join();

        CHECK(thread_failures.load() == 0);
    }

    MysqlTradeRepository trade_repo(conn);
    CHECK(trade_repo.list_trades_by_symbol(btc).size() == kRounds);
    CHECK(trade_repo.list_trades_by_symbol(eth).size() == kRounds);

    MysqlLedger ledger(conn);
    const auto final_a = ledger.get_account(acc_a);
    const auto final_b = ledger.get_account(acc_b);
    CHECK(final_a.has_value() && final_b.has_value());
    if (final_a && final_b) {
        CHECK(final_a->cash_available == 485000 && final_a->cash_frozen == 0);
        CHECK(final_b->cash_available == 515000 && final_b->cash_frozen == 0);
        CHECK(final_a->cash_available + final_b->cash_available == 1000000);
    }

    const auto a_btc = ledger.get_position(acc_a, btc);
    const auto a_eth = ledger.get_position(acc_a, eth);
    const auto b_btc = ledger.get_position(acc_b, btc);
    const auto b_eth = ledger.get_position(acc_b, eth);
    CHECK(a_btc.available == 15 && a_btc.frozen == 0);
    CHECK(a_eth.available == 5 && a_eth.frozen == 0);
    CHECK(b_btc.available == 5 && b_btc.frozen == 0);
    CHECK(b_eth.available == 15 && b_eth.frozen == 0);

    // 重启恢复验证：新建 MatchingEngine 恢复两个品种后，全局 next_trade_id_ 应自动衔接，再成交不撞主键
    {
        MatchingEngine restarted("localhost", "matching", password, "matching");
        CHECK(restarted.add_symbol(btc));
        CHECK(restarted.add_symbol(eth));

        Order sell{};
        sell.id = 770901;
        sell.account_id = acc_b;
        sell.side = Side::Sell;
        sell.price_cents = 9000;
        sell.quantity = 1;

        Order buy{};
        buy.id = 770902;
        buy.account_id = acc_a;
        buy.side = Side::Buy;
        buy.price_cents = 9000;
        buy.quantity = 1;

        CHECK(restarted.submit(btc, sell, "req-d009-res-s", "cli-d009-res-s").ok());
        const auto res_buy =
            restarted.submit(btc, buy, "req-d009-res-b", "cli-d009-res-b");
        CHECK(res_buy.ok());
        CHECK(res_buy.trades.size() == 1);
    }

    cleanup(conn);

    if (g_failures == 0) {
        std::cout << "ALL MYSQL MULTI SYMBOL TRADING TESTS PASSED\n";
        return 0;
    }
    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}
