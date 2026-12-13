#include "matching/Ledger.h"
#include "matching/OrderBook.h"
#include "matching/TradingService.h"

#include <cstdint>
#include <iostream>

using matching::Ledger;
using matching::Order;
using matching::OrderBook;
using matching::OrderStatus;
using matching::Position;
using matching::Side;
using matching::TradingError;
using matching::TradingService;

static Order make_order(std::uint64_t id,
                        std::uint64_t account_id,
                        Side side,
                        std::int64_t price_cents,
                        std::int64_t quantity) {
    Order order;
    order.id = id;
    order.account_id = account_id;
    order.side = side;
    order.price_cents = price_cents;
    order.quantity = quantity;
    return order;
}

static const char* error_name(TradingError error) {
    switch (error) {
    case TradingError::None:
        return "None";
    case TradingError::InvalidOrder:
        return "InvalidOrder";
    case TradingError::AccountNotFound:
        return "AccountNotFound";
    case TradingError::InsufficientCash:
        return "InsufficientCash";
    case TradingError::InsufficientPosition:
        return "InsufficientPosition";
    case TradingError::DuplicateOrder:
        return "DuplicateOrder";
    case TradingError::OrderNotFound:
        return "OrderNotFound";
    case TradingError::OrderNotActive:
        return "OrderNotActive";
    case TradingError::SettlementFailed:
        return "SettlementFailed"; 
    case TradingError::RequestPending:
        return "RequestPending";
    case TradingError::RequestConflict:
        return "RequestConflict";
    }
   
    return "Unknown";
}

static const char* status_name(OrderStatus status) {
    switch (status) {
    case OrderStatus::New:
        return "New";
    case OrderStatus::PartiallyFilled:
        return "PartiallyFilled";
    case OrderStatus::Filled:
        return "Filled";
    case OrderStatus::Cancelled:
        return "Cancelled";
    case OrderStatus::Rejected:
        return "Rejected";
    }
    return "Unknown";
}

static void print_account(const Ledger& ledger, std::uint64_t account_id) {
    const auto account = ledger.get_account(account_id);
    if (!account) {
        std::cout << "account " << account_id << ": not found\n";
        return;
    }

    std::cout << "account " << account_id
              << ": available=" << account->cash_available
              << " frozen=" << account->cash_frozen << "\n";
}

static void print_position(const Ledger& ledger,
                           std::uint64_t account_id,
                           const std::string& symbol) {
    const Position position = ledger.get_position(account_id, symbol);
    std::cout << "account " << account_id << " " << symbol
              << ": available=" << position.available
              << " frozen=" << position.frozen << "\n";
}

static void print_submit(const char* title,
                         const matching::SubmitResult& result) {
    std::cout << title << "\n";
    std::cout << "  error=" << error_name(result.error)
              << " status=" << status_name(result.order.status)
              << " filled=" << result.order.filled
              << "/" << result.order.quantity
              << " trades=" << result.trades.size() << "\n";

    for (const auto& trade : result.trades) {
        std::cout << "  trade " << trade.id
                  << ": " << trade.quantity
                  << " @ " << trade.price_cents << "\n";
    }
}

int main() {
    OrderBook book("BTC-CNY");
    Ledger ledger;
    TradingService service(book, ledger);

    if (!ledger.create_account(1, 100000)) {
        std::cerr << "create account 1 failed\n";
        return 1;
    }
    if (!ledger.create_account(2, 0)) {
        std::cerr << "create account 2 failed\n";
        return 1;
    }
    if (!ledger.deposit_position(2, "BTC-CNY", 10)) {
        std::cerr << "deposit position failed\n";
        return 1;
    }

    std::cout << "=== initial ===\n";
    print_account(ledger, 1);
    print_account(ledger, 2);
    print_position(ledger, 2, "BTC-CNY");

    const auto sell = service.submit_limit_order(
        make_order(1, 2, Side::Sell, 9000, 4));
    print_submit("\n=== sell 4 @ 9000 ===", sell);
    print_account(ledger, 2);
    print_position(ledger, 2, "BTC-CNY");

    const auto buy = service.submit_limit_order(
        make_order(2, 1, Side::Buy, 10000, 5));
    print_submit("\n=== buy 5 @ 10000 ===", buy);
    print_account(ledger, 1);
    print_position(ledger, 1, "BTC-CNY");
    print_account(ledger, 2);
    print_position(ledger, 2, "BTC-CNY");

    if (const auto bid = book.best_bid()) {
        std::cout << "best bid=" << *bid << "\n";
    }
    if (const auto ask = book.best_ask()) {
        std::cout << "best ask=" << *ask << "\n";
    }
    std::cout << "active orders=" << book.active_order_count() << "\n";

    const auto cancel = service.cancel_order(2);
    std::cout << "\n=== cancel buy 2 ===\n";
    std::cout << "  error=" << error_name(cancel.error)
              << " status=" << status_name(cancel.order.status) << "\n";
    print_account(ledger, 1);
    print_position(ledger, 1, "BTC-CNY");
    std::cout << "active orders=" << book.active_order_count() << "\n";

    const auto cancel_filled = service.cancel_order(1);
    std::cout << "\n=== cancel filled sell 1 ===\n";
    std::cout << "  error=" << error_name(cancel_filled.error)
              << " status=" << status_name(cancel_filled.order.status)
              << "\n";

    return 0;
}
