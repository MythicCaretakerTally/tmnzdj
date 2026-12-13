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

    MysqlConnection conn("localhost", "matching", password, "matching");
    if (!conn.ok()) {
        return 1;
    }

    const std::uint64_t buyer = 990001;
    const std::uint64_t seller = 990002;
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id = 'req-submit-replay'");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE sell_order_id = 790001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id = 790001");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (990001, 990002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (990001, 990002)");

    {
        MysqlTransaction tx(conn);
        CHECK(tx.begin());
        MysqlLedger setup(conn);
        CHECK(setup.create_account(buyer, 100000));
        CHECK(setup.create_account(seller, 0));
        CHECK(setup.deposit_position(seller, symbol, 10));
        CHECK(tx.commit());
    }

    OrderBook book(symbol);
    MysqlTradingService service(book, conn);

    Order order;
    order.id = 790001;
    order.account_id = seller;
    order.side = Side::Sell;
    order.price_cents = 9000;
    order.quantity = 4;

    const auto first = service.submit_limit_order(
        order, "req-submit-replay", "cli-submit-replay");
    CHECK(first.ok());

    const auto second = service.submit_limit_order(
        order, "req-submit-replay", "cli-submit-replay");
    CHECK(second.ok());
    CHECK(second.order.id == first.order.id);
    CHECK(second.order.status == first.order.status);
    CHECK(second.order.filled == first.order.filled);
    CHECK(second.trades.empty());

    CHECK(book.active_order_count() == 1);

    MysqlOrderRepository orders(conn);
    auto stored = orders.get_order(790001);
    CHECK(stored.has_value());

    MysqlRequestRepository requests(conn);
    auto request = requests.get_request("req-submit-replay");
    CHECK(request.has_value());
    if (request) {
        CHECK(request->status == RequestStatus::Done);
        CHECK(request->response_code == 0);
        CHECK(request->order_id.has_value());
        if (request->order_id) {
            CHECK(*request->order_id == 790001);
        }
    }

    MysqlLedger ledger(conn);
    const auto position = ledger.get_position(seller, symbol);
    CHECK(position.available == 6);
    CHECK(position.frozen == 4);

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id = 'req-submit-replay'");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE sell_order_id = 790001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id = 790001");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (990001, 990002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (990001, 990002)");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL SUBMIT REPLAY TESTS PASSED\n";
        return 0;
    }
    return 1;
}
