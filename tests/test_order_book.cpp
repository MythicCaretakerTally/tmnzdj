// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/OrderBook.h"

#include <iostream>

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

static void test_self_trade_sell_hits_own_buy() {
    OrderBook book("TEST");

    Order buy = make_order(1, 1001, Side::Buy, 10000, 1);
    book.add_limit_order(buy);

    Order sell = make_order(2, 1001, Side::Sell, 9000, 1);
    auto trades = book.add_limit_order(sell);

    CHECK(trades.empty());
    CHECK(sell.status == OrderStatus::Cancelled);
    CHECK(sell.filled == 0);
    CHECK(sell.remaining() == 1);

    CHECK(book.best_bid().has_value());
    CHECK(*book.best_bid() == 10000);
    CHECK(!book.best_ask().has_value());

    const Order* resting = book.find_order(1);
    CHECK(resting != nullptr);
    CHECK(resting->status == OrderStatus::New);
    CHECK(resting->filled == 0);
}

static void test_self_trade_buy_hits_own_sell() {
    OrderBook book("TEST");

    Order sell = make_order(1, 1001, Side::Sell, 9000, 1);
    book.add_limit_order(sell);

    Order buy = make_order(2, 1001, Side::Buy, 10000, 1);
    auto trades = book.add_limit_order(buy);

    CHECK(trades.empty());
    CHECK(buy.status == OrderStatus::Cancelled);
    CHECK(buy.filled == 0);
    CHECK(buy.remaining() == 1);

    CHECK(book.best_ask().has_value());
    CHECK(*book.best_ask() == 9000);
    CHECK(!book.best_bid().has_value());

    const Order* resting = book.find_order(1);
    CHECK(resting != nullptr);
    CHECK(resting->status == OrderStatus::New);
}

static void test_self_trade_after_partial_fill() {
    OrderBook book("TEST");

    // 其他账户的卖单：90 元 2 份
    Order other_sell = make_order(1, 2002, Side::Sell, 9000, 2);
    book.add_limit_order(other_sell);

    // 自己的卖单：95 元 3 份
    Order own_sell = make_order(2, 1001, Side::Sell, 9500, 3);
    book.add_limit_order(own_sell);

    // 自己买 5 份：先吃 90 的 2 份，再撞到自己的 95，取消剩余 3 份
    Order buy = make_order(3, 1001, Side::Buy, 10000, 5);
    auto trades = book.add_limit_order(buy);

    CHECK(trades.size() == 1);
    CHECK(trades[0].buy_order_id == 3);
    CHECK(trades[0].sell_order_id == 1);
    CHECK(trades[0].price_cents == 9000);
    CHECK(trades[0].quantity == 2);

    CHECK(buy.filled == 2);
    CHECK(buy.remaining() == 3);
    CHECK(buy.status == OrderStatus::Cancelled);

    // 自己的旧卖单不能被撞掉
    const Order* own = book.find_order(2);
    CHECK(own != nullptr);
    CHECK(own->status == OrderStatus::New);
    CHECK(own->filled == 0);

    CHECK(book.best_ask().has_value());
    CHECK(*book.best_ask() == 9500);
    CHECK(!book.best_bid().has_value());
}

static void test_buy_matches_sell() {
    OrderBook book("TEST");

    Order sell = make_order(1, 1001, Side::Sell, 9000, 4);
    auto trades = book.add_limit_order(sell);

    CHECK(trades.empty());
    CHECK(sell.status == OrderStatus::New);
    CHECK(book.best_ask().has_value());
    CHECK(*book.best_ask() == 9000);

    Order buy = make_order(2, 1002, Side::Buy, 10000, 5);
    trades = book.add_limit_order(buy);

    CHECK(trades.size() == 1);
    CHECK(trades[0].buy_order_id == 2);
    CHECK(trades[0].sell_order_id == 1);
    CHECK(trades[0].price_cents == 9000);
    CHECK(trades[0].quantity == 4);

    CHECK(buy.status == OrderStatus::PartiallyFilled);
    CHECK(buy.filled == 4);
    CHECK(buy.remaining() == 1);

    CHECK(!book.best_ask().has_value());
    CHECK(book.best_bid().has_value());
    CHECK(*book.best_bid() == 10000);

    const Order* resting = book.find_order(1);
    CHECK(resting != nullptr);
    CHECK(resting->status == OrderStatus::Filled);
    CHECK(resting->filled == 4);
}

static void test_partial_fill_no_overfill() {
    OrderBook book("TEST");

    Order sell = make_order(1, 1001, Side::Sell, 9000, 4);
    auto trades = book.add_limit_order(sell);
    CHECK(trades.empty());

    Order buy1 = make_order(2, 1002, Side::Buy, 10000, 3);
    trades = book.add_limit_order(buy1);

    CHECK(trades.size() == 1);
    CHECK(trades[0].buy_order_id == 2);
    CHECK(trades[0].sell_order_id == 1);
    CHECK(trades[0].price_cents == 9000);
    CHECK(trades[0].quantity == 3);

    CHECK(buy1.status == OrderStatus::Filled);
    CHECK(buy1.filled == 3);

    const Order* sell_after_first = book.find_order(1);
    CHECK(sell_after_first != nullptr);
    CHECK(sell_after_first->filled == 3);
    CHECK(sell_after_first->remaining() == 1);
    CHECK(sell_after_first->status == OrderStatus::PartiallyFilled);

    Order buy2 = make_order(3, 1002, Side::Buy, 10000, 3);
    trades = book.add_limit_order(buy2);

    CHECK(trades.size() == 1);
    CHECK(trades[0].buy_order_id == 3);
    CHECK(trades[0].sell_order_id == 1);
    CHECK(trades[0].price_cents == 9000);
    CHECK(trades[0].quantity == 1);

    CHECK(buy2.status == OrderStatus::PartiallyFilled);
    CHECK(buy2.filled == 1);
    CHECK(buy2.remaining() == 2);

    const Order* sell_after_second = book.find_order(1);
    CHECK(sell_after_second != nullptr);
    CHECK(sell_after_second->filled == 4);
    CHECK(sell_after_second->remaining() == 0);
    CHECK(sell_after_second->status == OrderStatus::Filled);

    CHECK(!book.best_ask().has_value());
    CHECK(book.best_bid().has_value());
    CHECK(*book.best_bid() == 10000);
}

static void test_o1_cancel_middle_head_tail_preserves_fifo() {
    OrderBook book("TEST");

    // 同一买价 10000 连续挂入 5 笔买单：#1 -> #2 -> #3 -> #4 -> #5
    for (std::uint64_t id = 1; id <= 5; ++id) {
        Order b = make_order(id, 1000 + id, Side::Buy, 10000, 2);
        auto tr = book.add_limit_order(b);
        CHECK(tr.empty());
    }
    CHECK(book.active_order_count() == 5);

    Order out;
    // 依次乱序撤掉中间 #3、队尾 #5、队首 #1，剩余队列必须严格保持 #2 -> #4
    CHECK(book.cancel_order(3, out));
    CHECK(out.id == 3 && out.status == OrderStatus::Cancelled);
    CHECK(book.cancel_order(5, out));
    CHECK(out.id == 5 && out.status == OrderStatus::Cancelled);
    CHECK(book.cancel_order(1, out));
    CHECK(out.id == 1 && out.status == OrderStatus::Cancelled);
    CHECK(book.active_order_count() == 2);

    // 重复撤已撤订单必须失败
    CHECK(!book.cancel_order(3, out));

    // 发一笔 3 份的卖单：先吃光 #2（2 份），再吃 #4（1 份，#4 剩 1 份变 PartiallyFilled）
    Order sell = make_order(10, 2000, Side::Sell, 10000, 3);
    auto trades = book.add_limit_order(sell);
    CHECK(trades.size() == 2);
    if (trades.size() == 2) {
        CHECK(trades[0].buy_order_id == 2 && trades[0].quantity == 2);
        CHECK(trades[1].buy_order_id == 4 && trades[1].quantity == 1);
    }
    // #2 完全成交自动从 queue_iters_ 摘除，仅剩 #4 一笔活跃挂单
    CHECK(book.active_order_count() == 1);

    // 再将部分成交后的 #4 撤单，盘口彻底清空
    CHECK(book.cancel_order(4, out));
    CHECK(out.status == OrderStatus::Cancelled && out.filled == 1 && out.remaining() == 1);
    CHECK(book.active_order_count() == 0);
    CHECK(!book.best_bid().has_value());
}

int main() {
    test_buy_matches_sell();
    test_partial_fill_no_overfill();
    test_self_trade_sell_hits_own_buy();
    test_self_trade_buy_hits_own_sell();
    test_self_trade_after_partial_fill();
    test_o1_cancel_middle_head_tail_preserves_fifo();
    // 原来的挂单/撤单测试
    OrderBook book("TEST");
    CHECK(book.add_order(make_order(1, 1001, Side::Buy, 9000, 10)));
    CHECK(book.add_order(make_order(2, 1002, Side::Sell, 10000, 10)));

    CHECK(book.best_bid().has_value());
    CHECK(*book.best_bid() == 9000);
    CHECK(book.best_ask().has_value());
    CHECK(*book.best_ask() == 10000);
    CHECK(book.active_order_count() == 2);

    Order out;
    CHECK(book.cancel_order(1, out));
    CHECK(out.status == OrderStatus::Cancelled);
    CHECK(!book.best_bid().has_value());
    CHECK(book.best_ask().has_value());
    CHECK(*book.best_ask() == 10000);
    CHECK(book.active_order_count() == 1);

    CHECK(!book.cancel_order(1, out));

    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        return 0;
    }
    return 1;
}