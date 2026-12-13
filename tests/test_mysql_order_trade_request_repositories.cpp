// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/db/MysqlConnection.h"
#include "matching/repository/MysqlAccountRepository.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlRequestRepository.h"
#include "matching/repository/MysqlTradeRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlAccountRepository;
using matching::MysqlConnection;
using matching::MysqlOrderRepository;
using matching::MysqlRequestRepository;
using matching::MysqlTradeRepository;
using matching::OrderRecord;
using matching::OrderStatus;
using matching::RequestCommand;
using matching::RequestLog;
using matching::RequestStatus;
using matching::Side;
using matching::TradeRecord;

static int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::cerr << "CHECK failed: " #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                          \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

static OrderRecord make_order(std::uint64_t id,
                              std::uint64_t account_id,
                              Side side,
                              std::int64_t price,
                              std::int64_t quantity,
                              std::uint64_t sequence,
                              const char* client_order_id) {
    OrderRecord record;
    record.order.id = id;
    record.order.account_id = account_id;
    record.order.side = side;
    record.order.price_cents = price;
    record.order.quantity = quantity;
    record.order.sequence = sequence;
    record.symbol = "BTC-CNY";
    record.client_order_id = client_order_id;
    return record;
}

int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    MysqlConnection conn(
        "localhost",
        "matching",
        password,
        "matching");

    if (!conn.ok()) {
        std::cerr << "connect failed: " << conn.error() << "\n";
        return 1;
    }

    MysqlAccountRepository account_repo(conn);
    MysqlOrderRepository order_repo(conn);
    MysqlTradeRepository trade_repo(conn);
    MysqlRequestRepository request_repo(conn);

    const std::uint64_t buyer = 910001;
    const std::uint64_t seller = 910002;
    const std::uint64_t buy_order = 710001;
    const std::uint64_t sell_order = 710002;
    const std::uint64_t trade_id = 810001;
    const char* request_id = "req-910001-1";
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id = 'req-910001-1'");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE trade_id = 810001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (710001, 710002)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (910001, 910002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (910001, 910002)");

    CHECK(account_repo.create_account(buyer, 100000));
    CHECK(account_repo.create_account(seller, 0));

    auto buy = make_order(buy_order, buyer, Side::Buy, 10000, 5, 1, "cli-710001");
    auto sell = make_order(sell_order, seller, Side::Sell, 9000, 4, 2, "cli-710002");

    CHECK(order_repo.insert_order(buy));
    CHECK(order_repo.insert_order(sell));
    CHECK(!order_repo.insert_order(buy));

    auto stored_buy = order_repo.get_order(buy_order);
    CHECK(stored_buy.has_value());
    if (stored_buy) {
        CHECK(stored_buy->order.account_id == buyer);
        CHECK(stored_buy->symbol == symbol);
        CHECK(stored_buy->client_order_id == "cli-710001");
        CHECK(stored_buy->order.status == OrderStatus::New);
        CHECK(stored_buy->order.filled == 0);
    }

    buy.order.filled = 4;
    buy.order.status = OrderStatus::PartiallyFilled;
    CHECK(order_repo.update_order(buy));

    stored_buy = order_repo.get_order(buy_order);
    CHECK(stored_buy.has_value());
    if (stored_buy) {
        CHECK(stored_buy->order.filled == 4);
        CHECK(stored_buy->order.status == OrderStatus::PartiallyFilled);
    }

    const auto active = order_repo.list_active_orders(symbol);
    CHECK(active.size() == 2);

    TradeRecord trade;
    trade.trade.id = trade_id;
    trade.trade.buy_order_id = buy_order;
    trade.trade.sell_order_id = sell_order;
    trade.trade.buyer_account_id = buyer;
    trade.trade.seller_account_id = seller;
    trade.trade.price_cents = 9000;
    trade.trade.quantity = 4;
    trade.symbol = symbol;

    CHECK(trade_repo.insert_trade(trade));
    CHECK(!trade_repo.insert_trade(trade));

    auto stored_trade = trade_repo.get_trade(trade_id);
    CHECK(stored_trade.has_value());
    if (stored_trade) {
        CHECK(stored_trade->trade.buy_order_id == buy_order);
        CHECK(stored_trade->trade.sell_order_id == sell_order);
        CHECK(stored_trade->symbol == symbol);
        CHECK(stored_trade->trade.price_cents == 9000);
        CHECK(stored_trade->trade.quantity == 4);
    }

    CHECK(trade_repo.list_trades_by_order(buy_order).size() == 1);
    CHECK(trade_repo.list_trades_by_order(sell_order).size() == 1);
    CHECK(trade_repo.list_trades_by_account(buyer).size() == 1);
    CHECK(trade_repo.list_trades_by_account(seller).size() == 1);
    CHECK(trade_repo.list_trades_by_symbol(symbol).size() == 1);

    RequestLog request;
    request.request_id = request_id;
    request.account_id = buyer;
    request.command = RequestCommand::Submit;
    request.order_id = std::nullopt;
    request.status = RequestStatus::Pending;
    request.response_code = 0;

    CHECK(request_repo.insert_request(request));
    CHECK(!request_repo.insert_request(request));

    auto stored_request = request_repo.get_request(request_id);
    CHECK(stored_request.has_value());
    if (stored_request) {
        CHECK(!stored_request->order_id.has_value());
        CHECK(stored_request->status == RequestStatus::Pending);
    }

    request.order_id = buy_order;
    request.status = RequestStatus::Done;
    CHECK(request_repo.update_request(request));

    stored_request = request_repo.get_request(request_id);
    CHECK(stored_request.has_value());
    if (stored_request) {
        CHECK(stored_request->order_id.has_value());
        CHECK(*stored_request->order_id == buy_order);
        CHECK(stored_request->status == RequestStatus::Done);
    }

    // 验证终态订单仍能被 list_orders_by_symbol 查回，且 list_requests 能查回幂等记录
    sell.order.status = OrderStatus::Cancelled;
    CHECK(order_repo.update_order(sell));
    bool found_buy_all = false;
    bool found_sell_all = false;
    for (const auto& ord : order_repo.list_orders_by_symbol(symbol)) {
        if (ord.order.id == buy_order) {
            found_buy_all = true;
        }
        if (ord.order.id == sell_order) {
            found_sell_all = true;
            CHECK(ord.order.status == OrderStatus::Cancelled);
        }
    }
    CHECK(found_buy_all);
    CHECK(found_sell_all);

    bool found_req_in_list = false;
    for (const auto& req : request_repo.list_requests()) {
        if (req.request_id == request_id) {
            found_req_in_list = true;
            CHECK(req.status == RequestStatus::Done);
        }
    }
    CHECK(found_req_in_list);

    mysql_query(conn.handle(),
                "DELETE FROM request_log WHERE request_id = 'req-910001-1'");
    mysql_query(conn.handle(),
                "DELETE FROM trades WHERE trade_id = 810001");
    mysql_query(conn.handle(),
                "DELETE FROM orders WHERE order_id IN (710001, 710002)");
    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id IN (910001, 910002)");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id IN (910001, 910002)");

    if (g_failures == 0) {
        std::cout << "ALL ORDER/TRADE/REQUEST REPOSITORY TESTS PASSED\n";
        return 0;
    }

    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}
