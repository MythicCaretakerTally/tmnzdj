// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/MysqlLedger.h"
#include "matching/MysqlTradingService.h"
#include "matching/OrderBook.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlRequestRepository.h"
#include "matching/repository/MysqlTradeRepository.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>

using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlOrderRepository;
using matching::MysqlRequestRepository;
using matching::MysqlTradeRepository;
using matching::MysqlTradingService;
using matching::MysqlTransaction;
using matching::Order;
using matching::OrderBook;
using matching::RequestStatus;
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

int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    MysqlConnection setup_conn("localhost", "matching", password, "matching");
    if (!setup_conn.ok()) {
        return 1;
    }

    const std::uint64_t seller = 997001;
    const char* symbol = "BTC-CONC";

    mysql_query(setup_conn.handle(),
                "DELETE FROM request_log WHERE request_id = 'req-concurrent'");
    mysql_query(setup_conn.handle(),
                "DELETE FROM trades WHERE sell_order_id = 797001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM orders WHERE order_id = 797001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id = 997001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id = 997001");

    {
        MysqlTransaction tx(setup_conn);
        CHECK(tx.begin());
        MysqlLedger setup(setup_conn);
        CHECK(setup.create_account(seller, 0));
        CHECK(setup.deposit_position(seller, symbol, 10));
        CHECK(tx.commit());
    }

    MysqlConnection service_conn("localhost", "matching", password, "matching");
    if (!service_conn.ok()) {
        return 1;
    }

    OrderBook book(symbol);
    MysqlTradingService service(book, service_conn);

    Order order;
    order.id = 797001;
    order.account_id = seller;
    order.side = Side::Sell;
    order.price_cents = 9000;
    order.quantity = 1;

    std::atomic<bool> go{false};
    matching::SubmitResult first;
    matching::SubmitResult second;

    std::thread t1([&] {
        while (!go.load()) {
        }
        first = service.submit_limit_order(
            order, "req-concurrent", "cli-concurrent");
    });

    std::thread t2([&] {
        while (!go.load()) {
        }
        second = service.submit_limit_order(
            order, "req-concurrent", "cli-concurrent");
    });

    go.store(true);
    t1.join();
    t2.join();

    CHECK(first.ok());
    CHECK(second.ok());
    CHECK(first.order.id == 797001);
    CHECK(second.order.id == 797001);
    CHECK(book.active_order_count() == 1);

    MysqlOrderRepository orders(setup_conn);
    MysqlTradeRepository trades(setup_conn);
    MysqlRequestRepository requests(setup_conn);
    MysqlLedger ledger(setup_conn);

    CHECK(orders.get_order(797001).has_value());
    CHECK(trades.list_trades_by_order(797001).empty());

    const auto request = requests.get_request("req-concurrent");
    CHECK(request.has_value());
    if (request) {
        CHECK(request->status == RequestStatus::Done);
    }

    const auto position = ledger.get_position(seller, symbol);
    CHECK(position.available == 9);
    CHECK(position.frozen == 1);

    mysql_query(setup_conn.handle(),
                "DELETE FROM request_log WHERE request_id = 'req-concurrent'");
    mysql_query(setup_conn.handle(),
                "DELETE FROM trades WHERE sell_order_id = 797001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM orders WHERE order_id = 797001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id = 997001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id = 997001");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL CONCURRENCY TESTS PASSED\n";
        return 0;
    }
    return 1;
}
