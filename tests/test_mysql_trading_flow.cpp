// free signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/MysqlLedger.h"
#include "matching/MysqlTradingService.h"
#include "matching/OrderBook.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlRequestRepository.h"
#include "matching/repository/MysqlTradeRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlOrderRepository;
using matching::MysqlRequestRepository;
using matching::MysqlTradeRepository;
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

    const std::uint64_t buyer = 940001;
    const std::uint64_t seller = 940002;
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM request_log "
                "WHERE request_id IN ('req-sell-1', 'req-buy-1', 'req-bad')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE buy_order_id = 740002 "
                "OR sell_order_id = 740001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (740001, 740002, 740003)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (940001, 940002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (940001, 940002)");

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
    sell.id = 740001;
    sell.account_id = seller;
    sell.side = Side::Sell;
    sell.price_cents = 9000;
    sell.quantity = 4;

    const auto sell_result =
        service.submit_limit_order(sell, "req-sell-1", "cli-sell-1");

    CHECK(sell_result.ok());
    if (sell_result.ok()) {
        CHECK(sell_result.order.status == OrderStatus::New);
        CHECK(sell_result.order.filled == 0);
        CHECK(sell_result.trades.empty());
    }

    Order buy;
    buy.id = 740002;
    buy.account_id = buyer;
    buy.side = Side::Buy;
    buy.price_cents = 10000;
    buy.quantity = 5;

    const auto buy_result =
        service.submit_limit_order(buy, "req-buy-1", "cli-buy-1");

    CHECK(buy_result.ok());
    if (buy_result.ok()) {
        CHECK(buy_result.order.status == OrderStatus::PartiallyFilled);
        CHECK(buy_result.order.filled == 4);
        CHECK(buy_result.trades.size() == 1);
        if (buy_result.trades.size() == 1) {
            CHECK(buy_result.trades[0].id != 0);
            CHECK(buy_result.trades[0].price_cents == 9000);
            CHECK(buy_result.trades[0].quantity == 4);
        }
    }

    std::uint64_t trade_id = 0;
    if (buy_result.ok() && buy_result.trades.size() == 1) {
        trade_id = buy_result.trades[0].id;
    }
    CHECK(trade_id != 0);

    MysqlOrderRepository orders(conn);
    auto stored_sell = orders.get_order(740001);
    CHECK(stored_sell.has_value());
    if (stored_sell) {
        CHECK(stored_sell->order.status == OrderStatus::Filled);
        CHECK(stored_sell->order.filled == 4);
    }

    auto stored_buy = orders.get_order(740002);
    CHECK(stored_buy.has_value());
    if (stored_buy) {
        CHECK(stored_buy->order.status == OrderStatus::PartiallyFilled);
        CHECK(stored_buy->order.filled == 4);
        CHECK(stored_buy->client_order_id == "cli-buy-1");
    }

    MysqlTradeRepository trades(conn);
    auto stored_trade = trades.get_trade(trade_id);
    CHECK(stored_trade.has_value());
    if (stored_trade) {
        CHECK(stored_trade->trade.buy_order_id == 740002);
        CHECK(stored_trade->trade.sell_order_id == 740001);
        CHECK(stored_trade->trade.quantity == 4);
        CHECK(stored_trade->trade.price_cents == 9000);
    }

    MysqlLedger ledger(conn);
    auto buyer_account = ledger.get_account(buyer);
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

    auto seller_position = ledger.get_position(seller, symbol);
    CHECK(seller_position.available == 6);
    CHECK(seller_position.frozen == 0);

    MysqlRequestRepository requests(conn);
    auto request = requests.get_request("req-buy-1");
    CHECK(request.has_value());
    if (request) {
        CHECK(request->status == RequestStatus::Done);
        CHECK(request->order_id.has_value());
        if (request->order_id) {
            CHECK(*request->order_id == 740002);
        }
    }

    // 资金不足：不产生订单和成交，request_log 也回滚。
    Order bad;
    bad.id = 740003;
    bad.account_id = buyer;
    bad.side = Side::Buy;
    bad.price_cents = 10000;
    bad.quantity = 100;

    const auto bad_result =
        service.submit_limit_order(bad, "req-bad", "cli-bad");

    CHECK(!bad_result.ok());
    CHECK(bad_result.error == matching::TradingError::InsufficientCash);
    CHECK(!orders.get_order(740003).has_value());

    // 失败请求现在会单独写入 Failed。
    auto bad_request = requests.get_request("req-bad");
    CHECK(bad_request.has_value());
    if (bad_request) {
        CHECK(bad_request->status == RequestStatus::Failed);
        CHECK(bad_request->response_code == 3);
    }

    mysql_query(conn.handle(),
                "DELETE FROM request_log "
                "WHERE request_id IN ('req-sell-1', 'req-buy-1', 'req-bad')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE buy_order_id = 740002 "
                "OR sell_order_id = 740001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (740001, 740002, 740003)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (940001, 940002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (940001, 940002)");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL TRADING FLOW TESTS PASSED\n";
        return 0;
    }

    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}