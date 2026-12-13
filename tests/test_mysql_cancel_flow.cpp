// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#include "matching/MysqlLedger.h"
#include "matching/MysqlTradingService.h"
#include "matching/OrderBook.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlRequestRepository.h"

#include <cstdlib>
#include <iostream>

using matching::CancelResult;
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

    const std::uint64_t buyer = 950001;
    const std::uint64_t seller = 950002;
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM request_log "
                "WHERE request_id IN ('req-sell-1', 'req-buy-1', 'req-cancel-1')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE buy_order_id = 750002 "
                "OR sell_order_id = 750001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (750001, 750002)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (950001, 950002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (950001, 950002)");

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

    Order sell;
    sell.id = 750001;
    sell.account_id = seller;
    sell.side = Side::Sell;
    sell.price_cents = 9000;
    sell.quantity = 4;

    CHECK(service.submit_limit_order(sell, "req-sell-1", "cli-sell-1").ok());

    Order buy;
    buy.id = 750002;
    buy.account_id = buyer;
    buy.side = Side::Buy;
    buy.price_cents = 10000;
    buy.quantity = 2;

    CHECK(service.submit_limit_order(buy, "req-buy-1", "cli-buy-1").ok());

    MysqlOrderRepository orders(conn);
    auto partial_sell = orders.get_order(750001);
    CHECK(partial_sell.has_value());
    if (partial_sell) {
        CHECK(partial_sell->order.filled == 2);
        CHECK(partial_sell->order.status == OrderStatus::PartiallyFilled);
    }

    const CancelResult cancel_result =
        service.cancel_order(750001, "req-cancel-1");

    CHECK(cancel_result.ok());
    if (cancel_result.ok()) {
        CHECK(cancel_result.order.status == OrderStatus::Cancelled);
        CHECK(cancel_result.order.filled == 2);
    }

    auto cancelled_sell = orders.get_order(750001);
    CHECK(cancelled_sell.has_value());
    if (cancelled_sell) {
        CHECK(cancelled_sell->order.status == OrderStatus::Cancelled);
        CHECK(cancelled_sell->order.filled == 2);
    }

    MysqlLedger ledger(conn);
    auto seller_position = ledger.get_position(seller, symbol);
    CHECK(seller_position.available == 8);
    CHECK(seller_position.frozen == 0);

    auto seller_account = ledger.get_account(seller);
    CHECK(seller_account.has_value());
    if (seller_account) {
        CHECK(seller_account->cash_available == 18000);
    }

    auto buyer_position = ledger.get_position(buyer, symbol);
    CHECK(buyer_position.available == 2);

    MysqlRequestRepository requests(conn);
    auto request = requests.get_request("req-cancel-1");
    CHECK(request.has_value());
    if (request) {
        CHECK(request->status == RequestStatus::Done);
        CHECK(request->order_id.has_value());
        if (request->order_id) {
            CHECK(*request->order_id == 750001);
        }
    }

    const CancelResult again =
        service.cancel_order(750001, "req-cancel-2");
    CHECK(!again.ok());
    CHECK(again.error == matching::TradingError::OrderNotActive);

    mysql_query(conn.handle(),
                "DELETE FROM request_log "
                "WHERE request_id IN ('req-sell-1', 'req-buy-1', 'req-cancel-1')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE buy_order_id = 750002 "
                "OR sell_order_id = 750001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (750001, 750002)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (950001, 950002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (950001, 950002)");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL CANCEL FLOW TESTS PASSED\n";
        return 0;
    }

    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}