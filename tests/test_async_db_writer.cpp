// free signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/AsyncDbWriter.h"
#include "matching/db/MysqlConnection.h"
#include "matching/repository/MysqlAccountRepository.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlPositionRepository.h"
#include "matching/repository/MysqlRequestRepository.h"
#include "matching/repository/MysqlTradeRepository.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string>

using matching::Account;
using matching::AsyncDbWriter;
using matching::MysqlAccountRepository;
using matching::MysqlConnection;
using matching::MysqlOrderRepository;
using matching::MysqlPositionRepository;
using matching::MysqlRequestRepository;
using matching::MysqlTradeRepository;
using matching::OrderRecord;
using matching::OrderStatus;
using matching::PersistEvent;
using matching::Position;
using matching::PositionRecord;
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

static void cleanup_test_data(MysqlConnection& conn) {
    mysql_query(conn.handle(), "DELETE FROM request_log WHERE request_id LIKE 'adw-req-%'");
    mysql_query(conn.handle(), "DELETE FROM trades WHERE symbol = 'ADW-BTC'");
    mysql_query(conn.handle(), "DELETE FROM orders WHERE symbol = 'ADW-BTC'");
    mysql_query(conn.handle(), "DELETE FROM positions WHERE account_id IN (970001, 970002)");
    mysql_query(conn.handle(), "DELETE FROM accounts WHERE account_id IN (970001, 970002)");
}

int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    MysqlConnection verify_conn("localhost", "matching", password, "matching");
    if (!verify_conn.ok()) {
        std::cerr << "MySQL connect failed: " << verify_conn.error() << "\n";
        return 1;
    }
    cleanup_test_data(verify_conn);

    constexpr std::uint64_t kBuyer = 970001;
    constexpr std::uint64_t kSeller = 970002;
    const std::string kSymbol = "ADW-BTC";
    constexpr int kPairs = 100; // 100 对买卖 = 共 200 条事件

    std::int64_t buyer_cash = 1000000;
    std::int64_t seller_cash = 0;
    std::int64_t buyer_pos = 0;
    std::int64_t seller_pos = 1000;

    std::atomic<int> committed_callbacks{0};
    std::atomic<int> failed_callbacks{0};

    {
        AsyncDbWriter writer("localhost", "matching", password, "matching", 256);
        CHECK(writer.ok());

        for (int i = 0; i < kPairs; ++i) {
            const std::uint64_t sell_oid = 8700000 + i * 2;
            const std::uint64_t buy_oid = 8700000 + i * 2 + 1;
            const std::uint64_t trade_id = 7700000 + i;

            // 事件 1：卖方挂卖单（价格 100，数量 2），冻结 2 个持仓
            PersistEvent sell_ev;
            RequestLog sell_req;
            sell_req.request_id = "adw-req-s-" + std::to_string(i);
            sell_req.request_fingerprint = "fp-s-" + std::to_string(i);
            sell_req.account_id = kSeller;
            sell_req.command = RequestCommand::Submit;
            sell_req.order_id = sell_oid;
            sell_req.status = RequestStatus::Done;
            sell_req.response_code = 0;
            sell_ev.request = sell_req;

            OrderRecord sell_ord;
            sell_ord.order.id = sell_oid;
            sell_ord.order.account_id = kSeller;
            sell_ord.order.side = Side::Sell;
            sell_ord.order.price_cents = 100;
            sell_ord.order.quantity = 2;
            sell_ord.order.filled = 0;
            sell_ord.order.status = OrderStatus::New;
            sell_ord.order.sequence = static_cast<std::uint64_t>(i * 2 + 1);
            sell_ord.symbol = kSymbol;
            sell_ord.client_order_id = "adw-cli-s-" + std::to_string(i);
            sell_ev.new_order = sell_ord;

            seller_pos -= 2; // 临时转入冻结 2
            sell_ev.touched_accounts.push_back(Account{kSeller, seller_cash, 0});
            sell_ev.touched_positions.push_back(
                PositionRecord{kSeller, kSymbol, Position{seller_pos, 2}});
            sell_ev.on_committed = [&](bool ok) {
                if (ok) ++committed_callbacks;
                else ++failed_callbacks;
            };
            writer.enqueue(std::move(sell_ev));

            // 事件 2：买方下买单立即吃掉刚才的卖单（验证同批或跨批状态折叠！）
            PersistEvent buy_ev;
            RequestLog buy_req;
            buy_req.request_id = "adw-req-b-" + std::to_string(i);
            buy_req.request_fingerprint = "fp-b-" + std::to_string(i);
            buy_req.account_id = kBuyer;
            buy_req.command = RequestCommand::Submit;
            buy_req.order_id = buy_oid;
            buy_req.status = RequestStatus::Done;
            buy_req.response_code = 0;
            buy_ev.request = buy_req;

            OrderRecord buy_ord;
            buy_ord.order.id = buy_oid;
            buy_ord.order.account_id = kBuyer;
            buy_ord.order.side = Side::Buy;
            buy_ord.order.price_cents = 100;
            buy_ord.order.quantity = 2;
            buy_ord.order.filled = 2;
            buy_ord.order.status = OrderStatus::Filled;
            buy_ord.order.sequence = static_cast<std::uint64_t>(i * 2 + 2);
            buy_ord.symbol = kSymbol;
            buy_ord.client_order_id = "adw-cli-b-" + std::to_string(i);
            buy_ev.new_order = buy_ord;

            // 刚才那张卖单被完全成交（Filled）
            OrderRecord updated_sell = sell_ord;
            updated_sell.order.filled = 2;
            updated_sell.order.status = OrderStatus::Filled;
            buy_ev.updated_orders.push_back(updated_sell);

            TradeRecord tr;
            tr.trade.id = trade_id;
            tr.trade.buy_order_id = buy_oid;
            tr.trade.sell_order_id = sell_oid;
            tr.trade.buyer_account_id = kBuyer;
            tr.trade.seller_account_id = kSeller;
            tr.trade.price_cents = 100;
            tr.trade.quantity = 2;
            tr.symbol = kSymbol;
            buy_ev.trades.push_back(tr);

            buyer_cash -= 200;
            seller_cash += 200;
            buyer_pos += 2;

            buy_ev.touched_accounts.push_back(Account{kBuyer, buyer_cash, 0});
            buy_ev.touched_accounts.push_back(Account{kSeller, seller_cash, 0});
            buy_ev.touched_positions.push_back(
                PositionRecord{kBuyer, kSymbol, Position{buyer_pos, 0}});
            buy_ev.touched_positions.push_back(
                PositionRecord{kSeller, kSymbol, Position{seller_pos, 0}});
            buy_ev.on_committed = [&](bool ok) {
                if (ok) ++committed_callbacks;
                else ++failed_callbacks;
            };
            writer.enqueue(std::move(buy_ev));
        }

        writer.flush();

        CHECK(writer.committed_events() == 200);
        // 验证自然攒批生效：200 条事件绝不会跑 200 个独立事务（通常仅 2~10 个批次！）
        CHECK(writer.committed_batches() > 0);
        CHECK(writer.committed_batches() < 50);
    }

    CHECK(committed_callbacks.load() == 200);
    CHECK(failed_callbacks.load() == 0);

    // 去 MySQL 五张表逐项核对最终落盘结果
    MysqlAccountRepository acc_repo(verify_conn);
    const auto db_buyer = acc_repo.get_account(kBuyer);
    const auto db_seller = acc_repo.get_account(kSeller);
    CHECK(db_buyer.has_value());
    CHECK(db_seller.has_value());
    if (db_buyer && db_seller) {
        CHECK(db_buyer->cash_available == 1000000 - 100 * 200);
        CHECK(db_buyer->cash_frozen == 0);
        CHECK(db_seller->cash_available == 100 * 200);
        CHECK(db_seller->cash_frozen == 0);
    }

    MysqlPositionRepository pos_repo(verify_conn);
    const auto db_buyer_pos = pos_repo.get_position(kBuyer, kSymbol);
    const auto db_seller_pos = pos_repo.get_position(kSeller, kSymbol);
    CHECK(db_buyer_pos.has_value() && db_buyer_pos->available == 200 && db_buyer_pos->frozen == 0);
    CHECK(db_seller_pos.has_value() && db_seller_pos->available == 800 && db_seller_pos->frozen == 0);

    MysqlOrderRepository ord_repo(verify_conn);
    const auto first_sell = ord_repo.get_order(8700000);
    const auto last_sell = ord_repo.get_order(8700000 + 99 * 2);
    CHECK(first_sell.has_value() && first_sell->order.status == OrderStatus::Filled && first_sell->order.filled == 2);
    CHECK(last_sell.has_value() && last_sell->order.status == OrderStatus::Filled && last_sell->order.filled == 2);
    CHECK(ord_repo.list_orders_by_symbol(kSymbol).size() == 200);

    MysqlTradeRepository tr_repo(verify_conn);
    CHECK(tr_repo.list_trades_by_symbol(kSymbol).size() == 100);

    MysqlRequestRepository req_repo(verify_conn);
    const auto sample_req = req_repo.get_request("adw-req-b-99");
    CHECK(sample_req.has_value() && sample_req->status == RequestStatus::Done);

    cleanup_test_data(verify_conn);

    if (g_failures == 0) {
        std::cout << "ALL ASYNC DB WRITER TESTS PASSED\n";
        return 0;
    }
    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}
