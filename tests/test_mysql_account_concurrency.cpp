// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#include "matching/MatchingEngine.h"
#include "matching/MysqlLedger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlRequestRepository.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>

using matching::MatchingEngine;
using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlOrderRepository;
using matching::MysqlRequestRepository;
using matching::MysqlTransaction;
using matching::Order;
using matching::RequestStatus;
using matching::Side;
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

int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        return 1;
    }

    MysqlConnection setup_conn("localhost", "matching", password, "matching");
    if (!setup_conn.ok()) {
        return 1;
    }

    const std::uint64_t buyer = 998001;

    mysql_query(setup_conn.handle(),
                "DELETE FROM request_log WHERE request_id IN "
                "('req-atomic-btc', 'req-atomic-eth')");
    mysql_query(setup_conn.handle(),
                "DELETE FROM orders WHERE order_id IN (798001, 798002)");
    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id = 998001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id = 998001");

    {
        MysqlTransaction tx(setup_conn);
        CHECK(tx.begin());
        MysqlLedger setup(setup_conn);
        CHECK(setup.create_account(buyer, 100));
        CHECK(tx.commit());
    }

    MatchingEngine engine(
        "localhost", "matching", password, "matching");

    CHECK(engine.add_symbol("BTC-ATOMIC"));
    CHECK(engine.add_symbol("ETH-ATOMIC"));

    Order btc;
    btc.id = 798001;
    btc.account_id = buyer;
    btc.side = Side::Buy;
    btc.price_cents = 80;
    btc.quantity = 1;

    Order eth = btc;
    eth.id = 798002;

    std::atomic<bool> go{false};
    matching::SubmitResult btc_result;
    matching::SubmitResult eth_result;

    std::thread t1([&] {
        while (!go.load()) {
        }
        btc_result = engine.submit(
            "BTC-ATOMIC", btc, "req-atomic-btc", "cli-atomic-btc");
    });

    std::thread t2([&] {
        while (!go.load()) {
        }
        eth_result = engine.submit(
            "ETH-ATOMIC", eth, "req-atomic-eth", "cli-atomic-eth");
    });

    go.store(true);
    t1.join();
    t2.join();

    CHECK(btc_result.ok() != eth_result.ok());

    if (!btc_result.ok()) {
        CHECK(btc_result.error == TradingError::InsufficientCash);
    }
    if (!eth_result.ok()) {
        CHECK(eth_result.error == TradingError::InsufficientCash);
    }

    MysqlLedger ledger(setup_conn);
    const auto account = ledger.get_account(buyer);
    CHECK(account.has_value());
    if (account) {
        CHECK(account->cash_available == 20);
        CHECK(account->cash_frozen == 80);
    }

    MysqlOrderRepository orders(setup_conn);
    const bool btc_exists = orders.get_order(798001).has_value();
    const bool eth_exists = orders.get_order(798002).has_value();
    CHECK(btc_exists != eth_exists);

    MysqlRequestRepository requests(setup_conn);
    const auto btc_log = requests.get_request("req-atomic-btc");
    const auto eth_log = requests.get_request("req-atomic-eth");
    CHECK(btc_log.has_value());
    CHECK(eth_log.has_value());

    int done = 0;
    int failed = 0;
    if (btc_log) {
        done += btc_log->status == RequestStatus::Done;
        failed += btc_log->status == RequestStatus::Failed;
    }
    if (eth_log) {
        done += eth_log->status == RequestStatus::Done;
        failed += eth_log->status == RequestStatus::Failed;
    }
    CHECK(done == 1);
    CHECK(failed == 1);

    mysql_query(setup_conn.handle(),
                "DELETE FROM request_log WHERE request_id IN "
                "('req-atomic-btc', 'req-atomic-eth')");
    mysql_query(setup_conn.handle(),
                "DELETE FROM orders WHERE order_id IN (798001, 798002)");
    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id = 998001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id = 998001");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL ACCOUNT CONCURRENCY TESTS PASSED\n";
        return 0;
    }
    return 1;
}
