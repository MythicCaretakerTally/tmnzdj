// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/MysqlLedger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>

using matching::Ledger;
using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlTransaction;

static int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::cerr << "CHECK failed: " #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                          \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

// 项目意义：模拟 MatchingEngine 多品种并发结算时最极端的热点冲突场景——
// 账户 A 与账户 B 在两个品种（BTC-CNY、ETH-CNY）上同时互为买卖方连续交割 20 次：
//   - 若仍然是旧版“先 SELECT 再覆盖写”，双方余额必然因并发覆盖而少钱（丢失更新）；
//   - 若未按 account_id 升序更新，两个线程（A买B vs B买A）会触发 InnoDB AB-BA 死锁；
// 本测试要求 40 个事务全部一次成功，且最终总资金（400000）与双方持仓精确守恒。
static void test_concurrent_opposite_settlements(const char* password) {
    MysqlConnection setup_conn("localhost", "matching", password, "matching");
    CHECK(setup_conn.ok());
    if (!setup_conn.ok()) {
        return;
    }

    const std::uint64_t acc_a = 920011;
    const std::uint64_t acc_b = 920012;
    const char* btc = "BTC-CNY";
    const char* eth = "ETH-CNY";
    constexpr int kIterations = 20;

    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id IN (920011, 920012)");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (920011, 920012)");

    MysqlLedger setup_ledger(setup_conn);
    {
        MysqlTransaction tx(setup_conn);
        CHECK(tx.begin());
        CHECK(setup_ledger.create_account(acc_a, 200000));
        CHECK(setup_ledger.create_account(acc_b, 200000));
        CHECK(setup_ledger.freeze_cash(acc_a, 200000));
        CHECK(setup_ledger.freeze_cash(acc_b, 200000));

        CHECK(setup_ledger.deposit_position(acc_a, eth, kIterations));
        CHECK(setup_ledger.deposit_position(acc_b, btc, kIterations));
        CHECK(setup_ledger.freeze_position(acc_a, eth, kIterations));
        CHECK(setup_ledger.freeze_position(acc_b, btc, kIterations));
        CHECK(tx.commit());
    }

    // 负向验证：卖方冻结持仓不足（请求交割 21 个，实际只冻结了 20 个）时，
    // 即使买方现金（acc_a < acc_b）先执行了更新，外层事务 rollback 后买方资金也必须原封不动。
    {
        MysqlTransaction tx(setup_conn);
        CHECK(tx.begin());
        CHECK(!setup_ledger.settle_trade(
            acc_a, acc_b, btc, 9000, 10000, kIterations + 1));
        CHECK(tx.rollback());

        auto a_after_rollback = setup_ledger.get_account(acc_a);
        CHECK(a_after_rollback.has_value());
        if (a_after_rollback) {
            CHECK(a_after_rollback->cash_frozen == 200000);
            CHECK(a_after_rollback->cash_available == 0);
        }
    }

    std::atomic<bool> start{false};
    std::atomic<int> ready{0};
    std::atomic<int> thread_failures{0};

    // 线程 1：A 买 B 的 BTC-CNY（buyer=920011, seller=920012）
    std::thread t1([&]() {
        MysqlConnection conn1("localhost", "matching", password, "matching");
        if (!conn1.ok()) {
            ++thread_failures;
            return;
        }
        MysqlLedger ledger1(conn1);
        ready.fetch_add(1);
        while (!start.load()) {
            std::this_thread::yield();
        }
        for (int i = 0; i < kIterations; ++i) {
            MysqlTransaction tx(conn1);
            if (!tx.begin() ||
                !ledger1.settle_trade(acc_a, acc_b, btc, 9000, 10000, 1) ||
                !tx.commit()) {
                ++thread_failures;
            }
        }
    });

    // 线程 2：B 买 A 的 ETH-CNY（buyer=920012, seller=920011，买卖角色与线程 1 完全相反）
    std::thread t2([&]() {
        MysqlConnection conn2("localhost", "matching", password, "matching");
        if (!conn2.ok()) {
            ++thread_failures;
            return;
        }
        MysqlLedger ledger2(conn2);
        ready.fetch_add(1);
        while (!start.load()) {
            std::this_thread::yield();
        }
        for (int i = 0; i < kIterations; ++i) {
            MysqlTransaction tx(conn2);
            if (!tx.begin() ||
                !ledger2.settle_trade(acc_b, acc_a, eth, 8000, 10000, 1) ||
                !tx.commit()) {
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

    const auto final_a = setup_ledger.get_account(acc_a);
    const auto final_b = setup_ledger.get_account(acc_b);
    CHECK(final_a.has_value());
    CHECK(final_b.has_value());
    if (final_a && final_b) {
        CHECK(final_a->cash_frozen == 0);
        CHECK(final_a->cash_available == 180000);
        CHECK(final_b->cash_frozen == 0);
        CHECK(final_b->cash_available == 220000);
        // 资金守恒断言：180000 + 220000 == 初始总投入 400000
        CHECK(final_a->cash_available + final_b->cash_available == 400000);
    }

    const auto a_btc = setup_ledger.get_position(acc_a, btc);
    const auto a_eth = setup_ledger.get_position(acc_a, eth);
    const auto b_btc = setup_ledger.get_position(acc_b, btc);
    const auto b_eth = setup_ledger.get_position(acc_b, eth);
    CHECK(a_btc.available == kIterations && a_btc.frozen == 0);
    CHECK(a_eth.available == 0 && a_eth.frozen == 0);
    CHECK(b_btc.available == 0 && b_btc.frozen == 0);
    CHECK(b_eth.available == kIterations && b_eth.frozen == 0);

    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id IN (920011, 920012)");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (920011, 920012)");
}

int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    MysqlConnection conn(
        "localhost",
        "matching",
        password,
        "matching");

    if (!conn.ok()) {
        std::cerr << "connect failed: " << conn.error() << "\n";
        return 1;
    }

    MysqlLedger ledger(conn);
    Ledger& base = ledger;

    const std::uint64_t buyer = 920001;
    const std::uint64_t seller = 920002;
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (920001, 920002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (920001, 920002)");

    {
        MysqlTransaction tx(conn);
        CHECK(tx.begin());

        CHECK(ledger.create_account(buyer, 100000));
        CHECK(ledger.create_account(seller, 0));
        CHECK(!ledger.create_account(buyer, 50000));

        CHECK(ledger.deposit_position(seller, symbol, 10));

        CHECK(ledger.freeze_cash(buyer, 50000));

        auto buyer_account = base.get_account(buyer);
        CHECK(buyer_account.has_value());
        if (buyer_account) {
            CHECK(buyer_account->cash_available == 50000);
            CHECK(buyer_account->cash_frozen == 50000);
        }

        CHECK(ledger.freeze_position(seller, symbol, 4));

        auto seller_position = base.get_position(seller, symbol);
        CHECK(seller_position.available == 6);
        CHECK(seller_position.frozen == 4);

        CHECK(ledger.settle_trade(
            buyer, seller, symbol, 9000, 10000, 4));

        buyer_account = ledger.get_account(buyer);
        CHECK(buyer_account.has_value());
        if (buyer_account) {
            CHECK(buyer_account->cash_available == 54000);
            CHECK(buyer_account->cash_frozen == 10000);
        }

        auto seller_account = ledger.get_account(seller);
        CHECK(seller_account.has_value());
        if (seller_account) {
            CHECK(seller_account->cash_available == 36000);
            CHECK(seller_account->cash_frozen == 0);
        }

        auto buyer_position = ledger.get_position(buyer, symbol);
        CHECK(buyer_position.available == 4);
        CHECK(buyer_position.frozen == 0);

        seller_position = ledger.get_position(seller, symbol);
        CHECK(seller_position.available == 6);
        CHECK(seller_position.frozen == 0);

        CHECK(tx.commit());
        CHECK(!tx.active());
    }

    // 提交后数据仍在。
    auto buyer_account = ledger.get_account(buyer);
    CHECK(buyer_account.has_value());
    if (buyer_account) {
        CHECK(buyer_account->cash_available == 54000);
        CHECK(buyer_account->cash_frozen == 10000);
    }

    // 回滚验证。
    {
        MysqlTransaction tx(conn);
        CHECK(tx.begin());
        CHECK(ledger.deposit_cash(buyer, 1000));

        auto during = ledger.get_account(buyer);
        CHECK(during.has_value());
        if (during) {
            CHECK(during->cash_available == 55000);
        }

        CHECK(tx.rollback());
        CHECK(!tx.active());
    }

    buyer_account = ledger.get_account(buyer);
    CHECK(buyer_account.has_value());
    if (buyer_account) {
        CHECK(buyer_account->cash_available == 54000);
    }

    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (920001, 920002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (920001, 920002)");

    test_concurrent_opposite_settlements(password);

    if (g_failures == 0) {
        std::cout << "ALL MYSQL LEDGER TESTS PASSED\n";
        return 0;
    }

    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}
