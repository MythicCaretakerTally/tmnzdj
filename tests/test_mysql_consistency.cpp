#include "matching/MysqlLedger.h"
#include "matching/MysqlTradingService.h"
#include "matching/OrderBook.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlPositionRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlOrderRepository;
using matching::MysqlPositionRepository;
using matching::MysqlTradingService;
using matching::MysqlTransaction;
using matching::Order;
using matching::OrderBook;
using matching::OrderStatus;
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

static void cleanup(MysqlConnection& conn) {
    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id IN "
                "('req-cons-sell', 'req-cons-bid1', 'req-cons-dup-cli', "
                "'req-cons-buy-ok', 'req-cons-cancel-fail')");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE buy_order_id IN (760002, 760003, 760004) "
                "OR sell_order_id = 760001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (760001, 760002, 760003, 760004)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (960001, 960002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (960001, 960002)");
}

// 项目意义：验证当数据库事务在中途失败回滚时，内存 OrderBook 绝不会被提前改脏。
int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    MysqlConnection conn("localhost", "matching", password, "matching");
    if (!conn.ok()) {
        std::cerr << "connect failed: " << conn.error() << "\n";
        return 1;
    }

    const std::uint64_t buyer = 960001;
    const std::uint64_t seller = 960002;
    const char* symbol = "BTC-CONS";

    cleanup(conn);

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

    // 1. 卖方挂卖单：4 股 @ 9000
    Order sell{};
    sell.id = 760001;
    sell.account_id = seller;
    sell.side = Side::Sell;
    sell.price_cents = 9000;
    sell.quantity = 4;
    CHECK(service.submit_limit_order(sell, "req-cons-sell", "cli-sell-1").ok());

    // 2. 买方先挂一笔低价买单：1 股 @ 8000，占用 client_order_id = "cli-dup"
    Order low_bid{};
    low_bid.id = 760002;
    low_bid.account_id = buyer;
    low_bid.side = Side::Buy;
    low_bid.price_cents = 8000;
    low_bid.quantity = 1;
    CHECK(service.submit_limit_order(low_bid, "req-cons-bid1", "cli-dup").ok());

    // 3. 场景一：买方发高价买单（4 股 @ 10000，本会吃光卖单 760001），但误用了重复的 "cli-dup"！
    // insert_order 会因 uk_orders_account_client 唯一键冲突失败回滚。
    Order bad_buy{};
    bad_buy.id = 760003;
    bad_buy.account_id = buyer;
    bad_buy.side = Side::Buy;
    bad_buy.price_cents = 10000;
    bad_buy.quantity = 4;
    const auto failed_submit =
        service.submit_limit_order(bad_buy, "req-cons-dup-cli", "cli-dup");
    CHECK(!failed_submit.ok());
    CHECK(failed_submit.error == TradingError::SettlementFailed);

    // 关键一致性断言：内存盘口中的卖单 760001 必须完好无损（未被吃掉）！
    CHECK(book.best_ask().has_value() && *book.best_ask() == 9000);
    CHECK(book.best_bid().has_value() && *book.best_bid() == 8000);
    CHECK(book.active_order_count() == 2);
    const Order* mem_sell = book.find_order(760001);
    CHECK(mem_sell != nullptr);
    if (mem_sell != nullptr) {
        CHECK(mem_sell->status == OrderStatus::New);
        CHECK(mem_sell->filled == 0);
    }
    CHECK(book.find_order(760003) == nullptr);

    // 买方余额也必须保持仅冻结了 low_bid 的 8000（高价买单的 40000 已回滚）
    MysqlLedger ledger(conn);
    const auto buyer_after_fail = ledger.get_account(buyer);
    CHECK(buyer_after_fail.has_value());
    if (buyer_after_fail) {
        CHECK(buyer_after_fail->cash_available == 92000);
        CHECK(buyer_after_fail->cash_frozen == 8000);
    }

    // 4. 场景二：测试撤单中途 DB 解冻失败回滚时，内存挂单不被提前删掉
    // 人为将卖方数据库冻结持仓临时清零以触发 release_freeze 失败
    MysqlPositionRepository pos_repo(conn);
    CHECK(pos_repo.upsert_position(seller, symbol, 6, 0));

    const auto failed_cancel =
        service.cancel_order(760001, "req-cons-cancel-fail");
    CHECK(!failed_cancel.ok());
    CHECK(failed_cancel.error == TradingError::SettlementFailed);

    // 关键一致性断言：DB 已回滚，内存里的卖单 760001 也必须依然是 New 且挂在 best_ask 上！
    MysqlOrderRepository order_repo(conn);
    const auto db_sell = order_repo.get_order(760001);
    mem_sell = book.find_order(760001);
    CHECK(db_sell.has_value() && db_sell->order.status == OrderStatus::New);
    CHECK(mem_sell != nullptr && mem_sell->status == OrderStatus::New);
    CHECK(book.best_ask().has_value() && *book.best_ask() == 9000);

    // 恢复卖方正确的冻结持仓后，买方换用合法的 client_order_id 重新发单，应正常吃掉 760001 成交！
    CHECK(pos_repo.upsert_position(seller, symbol, 6, 4));

    Order good_buy = bad_buy;
    good_buy.id = 760004;
    const auto ok_submit =
        service.submit_limit_order(good_buy, "req-cons-buy-ok", "cli-buy-ok");
    CHECK(ok_submit.ok());
    CHECK(ok_submit.trades.size() == 1);
    CHECK(!book.best_ask().has_value());
    mem_sell = book.find_order(760001);
    CHECK(mem_sell != nullptr && mem_sell->status == OrderStatus::Filled);

    cleanup(conn);

    if (g_failures == 0) {
        std::cout << "ALL MYSQL CONSISTENCY TESTS PASSED\n";
        return 0;
    }
    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}
