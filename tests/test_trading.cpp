// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/TradingService.h"

#include <iostream>

using matching::Ledger;
using matching::Order;
using matching::OrderBook;
using matching::OrderStatus;
using matching::Side;
using matching::TradingError;
using matching::TradingService;

static int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::cerr << "CHECK failed: " #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                          \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

static Order limit_order(std::uint64_t id,
                         std::uint64_t account_id,
                         Side side,
                         std::int64_t price,
                         std::int64_t quantity) {
    Order order;
    order.id = id;
    order.account_id = account_id;
    order.side = side;
    order.price_cents = price;
    order.quantity = quantity;
    return order;
}

static void test_buy_matches_resting_sell() {
    Ledger ledger;
    OrderBook book("BTC-CNY");
    TradingService service(book, ledger);

    CHECK(ledger.create_account(1, 100000));
    CHECK(ledger.create_account(2, 0));
    CHECK(ledger.deposit_position(2, "BTC-CNY", 10));

    auto sell = service.submit_limit_order(
        limit_order(1, 2, Side::Sell, 9000, 4));
    CHECK(sell.ok());
    CHECK(sell.order.status == OrderStatus::New);
    CHECK(ledger.get_position(2, "BTC-CNY").available == 6);
    CHECK(ledger.get_position(2, "BTC-CNY").frozen == 4);

    auto buy = service.submit_limit_order(
        limit_order(2, 1, Side::Buy, 10000, 5));
    CHECK(buy.ok());
    CHECK(buy.trades.size() == 1);
    CHECK(buy.order.status == OrderStatus::PartiallyFilled);
    CHECK(buy.order.filled == 4);
    CHECK(buy.order.remaining() == 1);

    const auto buyer = ledger.get_account(1);
    CHECK(buyer.has_value());
    if (buyer) {
        // 冻结 5*10000=50000；成交 4*9000=36000；
        // 价差 4*1000=4000 退回；剩余 1*10000 继续冻结。
        CHECK(buyer->cash_available == 54000);
        CHECK(buyer->cash_frozen == 10000);
    }

    const auto seller = ledger.get_account(2);
    CHECK(seller.has_value());
    if (seller) {
        CHECK(seller->cash_available == 36000);
        CHECK(seller->cash_frozen == 0);
    }

    const auto seller_position = ledger.get_position(2, "BTC-CNY");
    CHECK(seller_position.available == 6);
    CHECK(seller_position.frozen == 0);

    const auto buyer_position = ledger.get_position(1, "BTC-CNY");
    CHECK(buyer_position.available == 4);
    CHECK(buyer_position.frozen == 0);

    CHECK(book.best_bid().has_value());
    CHECK(book.best_bid().value() == 10000);
}

static void test_cancel_releases_freeze() {
    Ledger ledger;
    OrderBook book("BTC-CNY");
    TradingService service(book, ledger);

    CHECK(ledger.create_account(1, 100000));
    CHECK(ledger.create_account(2, 0));
    CHECK(ledger.deposit_position(2, "BTC-CNY", 10));

    auto buy = service.submit_limit_order(
        limit_order(1, 1, Side::Buy, 10000, 5));
    CHECK(buy.ok());
    CHECK(buy.order.status == OrderStatus::New);
    CHECK(ledger.get_account(1)->cash_available == 50000);
    CHECK(ledger.get_account(1)->cash_frozen == 50000);

    auto cancel_buy = service.cancel_order(1);
    CHECK(cancel_buy.ok());
    CHECK(cancel_buy.order.status == OrderStatus::Cancelled);
    CHECK(ledger.get_account(1)->cash_available == 100000);
    CHECK(ledger.get_account(1)->cash_frozen == 0);
    CHECK(book.find_order(1) != nullptr);
    CHECK(book.find_order(1)->status == OrderStatus::Cancelled);
    CHECK(book.active_order_count() == 0);

    auto sell = service.submit_limit_order(
        limit_order(2, 2, Side::Sell, 9000, 4));
    CHECK(sell.ok());
    CHECK(sell.order.status == OrderStatus::New);
    CHECK(ledger.get_position(2, "BTC-CNY").available == 6);
    CHECK(ledger.get_position(2, "BTC-CNY").frozen == 4);

    auto cancel_sell = service.cancel_order(2);
    CHECK(cancel_sell.ok());
    CHECK(cancel_sell.order.status == OrderStatus::Cancelled);
    CHECK(ledger.get_position(2, "BTC-CNY").available == 10);
    CHECK(ledger.get_position(2, "BTC-CNY").frozen == 0);
}

static void test_insufficient_funds_and_position() {
    Ledger ledger;
    OrderBook book("BTC-CNY");
    TradingService service(book, ledger);

    CHECK(ledger.create_account(1, 100));
    CHECK(ledger.create_account(2, 0));
    CHECK(ledger.deposit_position(2, "BTC-CNY", 1));

    auto buy = service.submit_limit_order(
        limit_order(1, 1, Side::Buy, 10000, 2));
    CHECK(!buy.ok());
    CHECK(buy.error == TradingError::InsufficientCash);
    CHECK(ledger.get_account(1)->cash_available == 100);
    CHECK(ledger.get_account(1)->cash_frozen == 0);
    CHECK(book.find_order(1) == nullptr);

    auto sell = service.submit_limit_order(
        limit_order(2, 2, Side::Sell, 9000, 2));
    CHECK(!sell.ok());
    CHECK(sell.error == TradingError::InsufficientPosition);
    CHECK(ledger.get_position(2, "BTC-CNY").available == 1);
    CHECK(ledger.get_position(2, "BTC-CNY").frozen == 0);
    CHECK(book.find_order(2) == nullptr);
}

static void test_self_trade_cancels_new_order() {
    Ledger ledger;
    OrderBook book("BTC-CNY");
    TradingService service(book, ledger);

    CHECK(ledger.create_account(1, 100000));
    CHECK(ledger.deposit_position(1, "BTC-CNY", 10));

    auto sell = service.submit_limit_order(
        limit_order(1, 1, Side::Sell, 9000, 2));
    CHECK(sell.ok());
    CHECK(sell.order.status == OrderStatus::New);
    CHECK(ledger.get_position(1, "BTC-CNY").frozen == 2);

    auto buy = service.submit_limit_order(
        limit_order(2, 1, Side::Buy, 10000, 3));
    CHECK(buy.ok());
    CHECK(buy.trades.empty());
    CHECK(buy.order.status == OrderStatus::Cancelled);

    // 新买单的冻结必须全部释放；旧卖单仍然有效。
    CHECK(ledger.get_account(1)->cash_available == 100000);
    CHECK(ledger.get_account(1)->cash_frozen == 0);
    CHECK(ledger.get_position(1, "BTC-CNY").frozen == 2);
    CHECK(book.find_order(1) != nullptr);
    CHECK(book.find_order(1)->status == OrderStatus::New);
}

static void test_invalid_and_duplicate_orders() {
    Ledger ledger;
    OrderBook book("BTC-CNY");
    TradingService service(book, ledger);

    CHECK(ledger.create_account(1, 100000));

    auto invalid_price = service.submit_limit_order(
        limit_order(1, 1, Side::Buy, 0, 1));
    CHECK(!invalid_price.ok());
    CHECK(invalid_price.error == TradingError::InvalidOrder);

    auto unknown_account = service.submit_limit_order(
        limit_order(1, 999, Side::Buy, 10000, 1));
    CHECK(!unknown_account.ok());
    CHECK(unknown_account.error == TradingError::AccountNotFound);

    auto first = service.submit_limit_order(
        limit_order(1, 1, Side::Buy, 10000, 1));
    CHECK(first.ok());

    auto duplicate = service.submit_limit_order(
        limit_order(1, 1, Side::Buy, 10000, 1));
    CHECK(!duplicate.ok());
    CHECK(duplicate.error == TradingError::DuplicateOrder);

    auto not_found = service.cancel_order(999);
    CHECK(!not_found.ok());
    CHECK(not_found.error == TradingError::OrderNotFound);
}

int main() {
    test_buy_matches_resting_sell();
    test_cancel_releases_freeze();
    test_insufficient_funds_and_position();
    test_self_trade_cancels_new_order();
    test_invalid_and_duplicate_orders();

    if (g_failures == 0) {
        std::cout << "ALL TRADING TESTS PASSED\n";
        return 0;
    }

    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}
