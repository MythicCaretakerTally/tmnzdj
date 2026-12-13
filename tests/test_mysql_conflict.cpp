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
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    MysqlConnection conn("localhost", "matching", password, "matching");
    if (!conn.ok()) {
        return 1;
    }

    const std::uint64_t seller = 992001;
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id IN "
                "('req-a', 'req-b', 'req-c', 'req-d')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE sell_order_id IN "
                "(792001, 792002, 792003, 792004)");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN "
                "(792001, 792002, 792003, 792004)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id = 992001");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 992001");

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
    MysqlOrderRepository orders(conn);
    MysqlRequestRepository requests(conn);

    auto make_sell = [&](std::uint64_t id) {
        Order order;
        order.id = id;
        order.account_id = seller;
        order.side = Side::Sell;
        order.price_cents = 9000;
        order.quantity = 1;
        return order;
    };

    // Submit 冲突：同一个 request_id，换订单 ID。
    CHECK(service.submit_limit_order(
        make_sell(792001), "req-a", "cli-a").ok());

    const auto submit_conflict = service.submit_limit_order(
        make_sell(792002), "req-a", "cli-a-2");

    CHECK(!submit_conflict.ok());
    CHECK(submit_conflict.error == TradingError::RequestConflict);
    CHECK(book.find_order(792002) == nullptr);
    CHECK(!orders.get_order(792002).has_value());

    // 两个独立订单，用于 Cancel 冲突。
    CHECK(service.submit_limit_order(
        make_sell(792003), "req-b", "cli-b").ok());
    CHECK(service.submit_limit_order(
        make_sell(792004), "req-c", "cli-c").ok());

    CHECK(service.cancel_order(792003, "req-d").ok());

    const auto cancel_conflict = service.cancel_order(792004, "req-d");

    CHECK(!cancel_conflict.ok());
    CHECK(cancel_conflict.error == TradingError::RequestConflict);

    auto order4 = orders.get_order(792004);
    CHECK(order4.has_value());
    if (order4) {
        CHECK(order4->order.status == OrderStatus::New);
    }

    const Order* in_book = book.find_order(792004);
    CHECK(in_book != nullptr);
    if (in_book != nullptr) {
        CHECK(in_book->is_active());
    }

    auto request_d = requests.get_request("req-d");
    CHECK(request_d.has_value());
    if (request_d) {
        CHECK(request_d->status == RequestStatus::Done);
        CHECK(request_d->order_id.has_value());
        if (request_d->order_id) {
            CHECK(*request_d->order_id == 792003);
        }
    }

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id IN "
                "('req-a', 'req-b', 'req-c', 'req-d')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE sell_order_id IN "
                "(792001, 792002, 792003, 792004)");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN "
                "(792001, 792002, 792003, 792004)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id = 992001");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 992001");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL CONFLICT TESTS PASSED\n";
        return 0;
    }
    return 1;
}
