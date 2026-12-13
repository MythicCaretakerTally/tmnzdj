// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/MysqlLedger.h"
#include "matching/MysqlTradingService.h"
#include "matching/OrderBook.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlRequestRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlOrderRepository;
using matching::MysqlRequestRepository;
using matching::MysqlTradingService;
using matching::MysqlTransaction;
using matching::Order;
using matching::OrderBook;
using matching::OrderStatus;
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

    MysqlConnection conn("localhost", "matching", password, "matching");
    if (!conn.ok()) {
        return 1;
    }

    const std::uint64_t seller = 995001;
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id = 'req-fp-conflict'");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE sell_order_id = 795001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id = 795001");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id = 995001");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 995001");

    {
        MysqlTransaction tx(conn);
        CHECK(tx.begin());
        MysqlLedger setup(conn);
        CHECK(setup.create_account(seller, 0));
        CHECK(setup.deposit_position(seller, symbol, 10));
        CHECK(tx.commit());
    }

    OrderBook book(symbol);
    MysqlTradingService service(book, conn);

    Order order;
    order.id = 795001;
    order.account_id = seller;
    order.side = Side::Sell;
    order.price_cents = 9000;
    order.quantity = 1;

    CHECK(service.submit_limit_order(
        order, "req-fp-conflict", "cli-fp-conflict").ok());

    Order changed = order;
    changed.price_cents = 9100;

    const auto conflict = service.submit_limit_order(
        changed, "req-fp-conflict", "cli-fp-conflict");

    CHECK(!conflict.ok());
    CHECK(conflict.error == TradingError::RequestConflict);

    MysqlOrderRepository orders(conn);
    auto stored = orders.get_order(795001);
    CHECK(stored.has_value());
    if (stored) {
        CHECK(stored->order.price_cents == 9000);
        CHECK(stored->order.status == OrderStatus::New);
    }

    MysqlRequestRepository requests(conn);
    auto log = requests.get_request("req-fp-conflict");
    CHECK(log.has_value());
    if (log) {
        CHECK(log->status == RequestStatus::Done);
        CHECK(!log->request_fingerprint.empty());
    }

    const auto replay = service.submit_limit_order(
        order, "req-fp-conflict", "cli-fp-conflict");
    CHECK(replay.ok());
    CHECK(replay.order.id == 795001);
    CHECK(replay.order.price_cents == 9000);

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id = 'req-fp-conflict'");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE sell_order_id = 795001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id = 795001");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id = 995001");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 995001");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL FINGERPRINT CONFLICT TESTS PASSED\n";
        return 0;
    }
    return 1;
}
