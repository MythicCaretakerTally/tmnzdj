#include "matching/MatchingEngine.h"
#include "matching/MysqlLedger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlRequestRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MatchingEngine;
using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlOrderRepository;
using matching::MysqlRequestRepository;
using matching::MysqlTransaction;
using matching::Order;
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

    MysqlConnection setup_conn(
        "localhost", "matching", password, "matching");

    if (!setup_conn.ok()) {
        return 1;
    }

    const std::uint64_t seller = 996001;
    const char* btc = "BTC-MULTI";
    const char* eth = "ETH-MULTI";

    mysql_query(setup_conn.handle(),
                "DELETE FROM request_log WHERE request_id IN "
                "('req-multi-btc', 'req-multi-eth', 'req-wrong')");
    mysql_query(setup_conn.handle(),
                "DELETE FROM trades WHERE sell_order_id IN (796001, 796002)");
    mysql_query(setup_conn.handle(),
                "DELETE FROM orders WHERE order_id IN (796001, 796002)");
    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id = 996001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id = 996001");

    {
        MysqlTransaction tx(setup_conn);
        CHECK(tx.begin());

        MysqlLedger setup(setup_conn);
        CHECK(setup.create_account(seller, 0));
        CHECK(setup.deposit_position(seller, btc, 10));
        CHECK(setup.deposit_position(seller, eth, 10));

        CHECK(tx.commit());
    }

    MatchingEngine engine(
        "localhost", "matching", password, "matching");

    CHECK(engine.add_symbol(btc));
    CHECK(engine.add_symbol(eth));
    CHECK(!engine.add_symbol(btc));
    CHECK(!engine.add_symbol(""));
    CHECK(engine.has_symbol(btc));
    CHECK(engine.has_symbol(eth));
    CHECK(!engine.has_symbol("DOGE-MULTI"));

    auto make_sell = [&](std::uint64_t id, const char* symbol) {
        (void)symbol;
        Order order;
        order.id = id;
        order.account_id = seller;
        order.side = Side::Sell;
        order.price_cents = 9000;
        order.quantity = 1;
        return order;
    };

    const auto btc_result = engine.submit(
        btc, make_sell(796001, btc), "req-multi-btc", "cli-multi-btc");
    CHECK(btc_result.ok());

    const auto eth_result = engine.submit(
        eth, make_sell(796002, eth), "req-multi-eth", "cli-multi-eth");
    CHECK(eth_result.ok());

    const auto unknown = engine.submit(
        "DOGE-MULTI",
        make_sell(796003, "DOGE-MULTI"),
        "req-unknown",
        "cli-unknown");
    CHECK(!unknown.ok());
    CHECK(unknown.error == TradingError::InvalidOrder);

    const auto wrong_cancel = engine.cancel(eth, 796001, "req-wrong");
    CHECK(!wrong_cancel.ok());
    CHECK(wrong_cancel.error == TradingError::OrderNotFound);

    const auto btc_cancel = engine.cancel(
        btc, 796001, "req-multi-cancel-btc");
    CHECK(btc_cancel.ok());
    CHECK(btc_cancel.order.status == OrderStatus::Cancelled);

    MysqlOrderRepository orders(setup_conn);
    auto stored_btc = orders.get_order(796001);
    auto stored_eth = orders.get_order(796002);

    CHECK(stored_btc.has_value());
    CHECK(stored_eth.has_value());

    if (stored_btc) {
        CHECK(stored_btc->order.status == OrderStatus::Cancelled);
    }
    if (stored_eth) {
        CHECK(stored_eth->order.status == OrderStatus::New);
    }

    const auto eth_cancel = engine.cancel(
        eth, 796002, "req-multi-cancel-eth");
    CHECK(eth_cancel.ok());
    CHECK(eth_cancel.order.status == OrderStatus::Cancelled);

    MysqlRequestRepository requests(setup_conn);
    auto btc_request = requests.get_request("req-multi-btc");
    auto eth_request = requests.get_request("req-multi-eth");
    CHECK(btc_request.has_value());
    CHECK(eth_request.has_value());
    if (btc_request) {
        CHECK(btc_request->status == RequestStatus::Done);
    }
    if (eth_request) {
        CHECK(eth_request->status == RequestStatus::Done);
    }
    CHECK(!requests.get_request("req-wrong").has_value());

    mysql_query(setup_conn.handle(),
                "DELETE FROM request_log WHERE request_id IN "
                "('req-multi-btc', 'req-multi-eth', 'req-wrong', "
                "'req-multi-cancel-btc', 'req-multi-cancel-eth')");
    mysql_query(setup_conn.handle(),
                "DELETE FROM trades WHERE sell_order_id IN (796001, 796002)");
    mysql_query(setup_conn.handle(),
                "DELETE FROM orders WHERE order_id IN (796001, 796002)");
    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id = 996001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id = 996001");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL MULTI SYMBOL TESTS PASSED\n";
        return 0;
    }
    return 1;
}
