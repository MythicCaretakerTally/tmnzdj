#include "matching/MysqlLedger.h"
#include "matching/MysqlTradingService.h"
#include "matching/OrderBook.h"
#include "matching/OrderBookRecovery.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlTradeRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlOrderRepository;
using matching::MysqlTradeRepository;
using matching::MysqlTradingService;
using matching::MysqlTransaction;
using matching::Order;
using matching::OrderBook;
using matching::OrderStatus;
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

    MysqlConnection conn(
        "localhost", "matching", password, "matching");

    if (!conn.ok()) {
        std::cerr << "connect failed: " << conn.error() << "\n";
        return 1;
    }

    const std::uint64_t buyer = 960001;
    const std::uint64_t seller = 960002;
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM request_log "
                "WHERE request_id IN ('req-sell-1', 'req-buy-1', 'req-buy-2')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE buy_order_id IN (760002, 760003) "
                "OR sell_order_id = 760001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (760001, 760002, 760003)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (960001, 960002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (960001, 960002)");

    {
        MysqlTransaction tx(conn);
        CHECK(tx.begin());

        MysqlLedger setup(conn);
        CHECK(setup.create_account(buyer, 100000));
        CHECK(setup.create_account(seller, 0));
        CHECK(setup.deposit_position(seller, symbol, 10));

        CHECK(tx.commit());
    }

    {
        OrderBook book(symbol);
        MysqlTradingService service(book, conn);

        Order sell;
        sell.id = 760001;
        sell.account_id = seller;
        sell.side = Side::Sell;
        sell.price_cents = 9000;
        sell.quantity = 4;

        CHECK(service.submit_limit_order(sell, "req-sell-1", "cli-sell-1").ok());

        Order buy;
        buy.id = 760002;
        buy.account_id = buyer;
        buy.side = Side::Buy;
        buy.price_cents = 10000;
        buy.quantity = 2;

        CHECK(service.submit_limit_order(buy, "req-buy-1", "cli-buy-1").ok());
    }

    OrderBook restored(symbol);
    CHECK(matching::recover_order_book(restored, conn, symbol));

    CHECK(restored.active_order_count() == 1);
    CHECK(restored.best_ask().has_value());
    if (restored.best_ask()) {
        CHECK(*restored.best_ask() == 9000);
    }
    CHECK(restored.next_sequence() > 2);
    CHECK(restored.next_trade_id() > 1);
    const std::uint64_t expected_trade_id = restored.next_trade_id();

    MysqlTradingService service(restored, conn);

    Order buy;
    buy.id = 760003;
    buy.account_id = buyer;
    buy.side = Side::Buy;
    buy.price_cents = 10000;
    buy.quantity = 2;

    const auto result =
        service.submit_limit_order(buy, "req-buy-2", "cli-buy-2");

    CHECK(result.ok());
    if (result.ok()) {
        CHECK(result.order.status == OrderStatus::Filled);
        CHECK(result.order.filled == 2);
        CHECK(result.trades.size() == 1);
        if (result.trades.size() == 1) {
            CHECK(result.trades[0].id == expected_trade_id);
            CHECK(result.trades[0].quantity == 2);
        }
        CHECK(result.order.sequence > 2);
    }

    MysqlOrderRepository orders(conn);
    auto stored_sell = orders.get_order(760001);
    CHECK(stored_sell.has_value());
    if (stored_sell) {
        CHECK(stored_sell->order.status == OrderStatus::Filled);
        CHECK(stored_sell->order.filled == 4);
    }

    MysqlTradeRepository trades(conn);
    CHECK(trades.list_trades_by_order(760001).size() == 2);

    mysql_query(conn.handle(),
                "DELETE FROM request_log "
                "WHERE request_id IN ('req-sell-1', 'req-buy-1', 'req-buy-2')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE buy_order_id IN (760002, 760003) "
                "OR sell_order_id = 760001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (760001, 760002, 760003)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (960001, 960002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (960001, 960002)");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL RECOVERY TESTS PASSED\n";
        return 0;
    }

    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}
