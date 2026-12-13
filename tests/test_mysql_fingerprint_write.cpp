#include "matching/MysqlLedger.h"
#include "matching/MysqlTradingService.h"
#include "matching/OrderBook.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlRequestRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlConnection;
using matching::MysqlLedger;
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

    const std::uint64_t seller = 994001;
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id IN "
                "('req-fp-submit', 'req-fp-cancel', 'req-fp-fail')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE sell_order_id IN (794001, 794002)");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (794001, 794002)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id = 994001");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 994001");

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
    MysqlRequestRepository requests(conn);

    Order sell;
    sell.id = 794001;
    sell.account_id = seller;
    sell.side = Side::Sell;
    sell.price_cents = 9000;
    sell.quantity = 1;

    CHECK(service.submit_limit_order(
        sell, "req-fp-submit", "cli-fp-submit").ok());

    auto submit_log = requests.get_request("req-fp-submit");
    CHECK(submit_log.has_value());
    if (submit_log) {
        CHECK(submit_log->status == RequestStatus::Done);
        CHECK(!submit_log->request_fingerprint.empty());
        CHECK(submit_log->request_fingerprint.rfind("v1;submit;", 0) == 0);
    }

    CHECK(service.cancel_order(794001, "req-fp-cancel").ok());

    auto cancel_log = requests.get_request("req-fp-cancel");
    CHECK(cancel_log.has_value());
    if (cancel_log) {
        CHECK(cancel_log->status == RequestStatus::Done);
        CHECK(!cancel_log->request_fingerprint.empty());
        CHECK(cancel_log->request_fingerprint.rfind("v1;cancel;", 0) == 0);
    }

    Order bad;
    bad.id = 794002;
    bad.account_id = seller;
    bad.side = Side::Sell;
    bad.price_cents = 9000;
    bad.quantity = 100;

    const auto bad_result =
        service.submit_limit_order(bad, "req-fp-fail", "cli-fp-fail");
    CHECK(!bad_result.ok());

    auto failed_log = requests.get_request("req-fp-fail");
    CHECK(failed_log.has_value());
    if (failed_log) {
        CHECK(failed_log->status == RequestStatus::Failed);
        CHECK(!failed_log->request_fingerprint.empty());
        CHECK(failed_log->request_fingerprint.rfind("v1;submit;", 0) == 0);
    }

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id IN "
                "('req-fp-submit', 'req-fp-cancel', 'req-fp-fail')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE sell_order_id IN (794001, 794002)");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (794001, 794002)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id = 994001");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 994001");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL FINGERPRINT WRITE TESTS PASSED\n";
        return 0;
    }
    return 1;
}
