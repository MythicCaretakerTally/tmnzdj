// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/OrderBookRecovery.h"

#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlTradeRepository.h"

namespace matching {

bool recover_order_book(OrderBook& book,
                        MysqlConnection& conn,
                        const std::string& symbol) {
    if (symbol.empty() || symbol != book.symbol()) {
        return false;
    }

    MysqlOrderRepository orders(conn);
    MysqlTradeRepository trades(conn);

    const std::vector<OrderRecord> active =
        orders.list_active_orders(symbol);

    for (const OrderRecord& record : active) {
        if (!book.restore_order(record.order)) {
            return false;
        }
    }

    const std::uint64_t next_sequence = orders.next_sequence(symbol);
    const std::uint64_t next_trade_id = trades.next_trade_id();

    if (next_sequence == 0 || next_trade_id == 0) {
        return false;
    }

    book.set_next_sequence(next_sequence);
    book.set_next_trade_id(next_trade_id);
    return true;
}

} // namespace matching