// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/repository/MysqlTradeRepository.h"

#include <string>

namespace matching {

namespace {

struct TradeRow {
    unsigned long long trade_id = 0;
    unsigned long long buy_order_id = 0;
    unsigned long long sell_order_id = 0;
    unsigned long long buyer_account_id = 0;
    unsigned long long seller_account_id = 0;
    char symbol[33]{};
    unsigned long symbol_length = 0;
    long long price_cents = 0;
    long long quantity = 0;

    MYSQL_BIND result[8]{};

    void bind_result(MYSQL_STMT* stmt) {
        result[0].buffer_type = MYSQL_TYPE_LONGLONG;
        result[0].buffer = &trade_id;
        result[0].is_unsigned = true;

        result[1].buffer_type = MYSQL_TYPE_LONGLONG;
        result[1].buffer = &buy_order_id;
        result[1].is_unsigned = true;

        result[2].buffer_type = MYSQL_TYPE_LONGLONG;
        result[2].buffer = &sell_order_id;
        result[2].is_unsigned = true;

        result[3].buffer_type = MYSQL_TYPE_LONGLONG;
        result[3].buffer = &buyer_account_id;
        result[3].is_unsigned = true;

        result[4].buffer_type = MYSQL_TYPE_LONGLONG;
        result[4].buffer = &seller_account_id;
        result[4].is_unsigned = true;

        result[5].buffer_type = MYSQL_TYPE_STRING;
        result[5].buffer = symbol;
        result[5].buffer_length = sizeof(symbol) - 1;
        result[5].length = &symbol_length;

        result[6].buffer_type = MYSQL_TYPE_LONGLONG;
        result[6].buffer = &price_cents;
        result[6].is_unsigned = false;

        result[7].buffer_type = MYSQL_TYPE_LONGLONG;
        result[7].buffer = &quantity;
        result[7].is_unsigned = false;

        mysql_stmt_bind_result(stmt, result);
    }

    TradeRecord to_record() const {
        TradeRecord record;
        record.trade.id = trade_id;
        record.trade.buy_order_id = buy_order_id;
        record.trade.sell_order_id = sell_order_id;
        record.trade.buyer_account_id = buyer_account_id;
        record.trade.seller_account_id = seller_account_id;
        record.trade.price_cents = price_cents;
        record.trade.quantity = quantity;
        record.symbol.assign(symbol, symbol_length);
        return record;
    }
};

const char* kTradeColumns =
    "trade_id, buy_order_id, sell_order_id, "
    "buyer_account_id, seller_account_id, symbol, "
    "price_cents, quantity";

std::vector<TradeRecord> fetch_all(MYSQL_STMT* stmt) {
    std::vector<TradeRecord> records;

    if (mysql_stmt_execute(stmt) != 0) {
        return records;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return records;
    }
    MysqlStmtResultGuard result_guard(stmt);

    TradeRow row;
    row.bind_result(stmt);

    while (mysql_stmt_fetch(stmt) == 0) {
        records.push_back(row.to_record());
    }

    return records;
}

} // namespace

MysqlTradeRepository::MysqlTradeRepository(MysqlConnection& conn)
    : conn_(conn) {}

bool MysqlTradeRepository::insert_trade(const TradeRecord& record) {
    if (record.trade.id == 0 ||
        record.trade.buy_order_id == 0 ||
        record.trade.sell_order_id == 0 ||
        record.trade.buyer_account_id == 0 ||
        record.trade.seller_account_id == 0 ||
        record.symbol.empty() ||
        record.trade.price_cents <= 0 ||
        record.trade.quantity <= 0) {
        return false;
    }

    static const std::string kSql =
        "INSERT INTO trades "
        "(trade_id, buy_order_id, sell_order_id, "
        "buyer_account_id, seller_account_id, symbol, "
        "price_cents, quantity) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?)";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    unsigned long long trade_id = record.trade.id;
    unsigned long long buy_order_id = record.trade.buy_order_id;
    unsigned long long sell_order_id = record.trade.sell_order_id;
    unsigned long long buyer_account_id = record.trade.buyer_account_id;
    unsigned long long seller_account_id = record.trade.seller_account_id;
    unsigned long symbol_length =
        static_cast<unsigned long>(record.symbol.size());
    long long price_cents = record.trade.price_cents;
    long long quantity = record.trade.quantity;

    MYSQL_BIND params[8]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &trade_id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &buy_order_id;
    params[1].is_unsigned = true;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &sell_order_id;
    params[2].is_unsigned = true;

    params[3].buffer_type = MYSQL_TYPE_LONGLONG;
    params[3].buffer = &buyer_account_id;
    params[3].is_unsigned = true;

    params[4].buffer_type = MYSQL_TYPE_LONGLONG;
    params[4].buffer = &seller_account_id;
    params[4].is_unsigned = true;

    params[5].buffer_type = MYSQL_TYPE_STRING;
    params[5].buffer = const_cast<char*>(record.symbol.data());
    params[5].buffer_length = symbol_length;
    params[5].length = &symbol_length;

    params[6].buffer_type = MYSQL_TYPE_LONGLONG;
    params[6].buffer = &price_cents;
    params[6].is_unsigned = false;

    params[7].buffer_type = MYSQL_TYPE_LONGLONG;
    params[7].buffer = &quantity;
    params[7].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    return mysql_stmt_execute(stmt) == 0;
}

std::optional<TradeRecord> MysqlTradeRepository::get_trade(
    std::uint64_t trade_id) const {
    static const std::string kSql =
        std::string("SELECT ") + kTradeColumns +
        " FROM trades WHERE trade_id = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return std::nullopt;
    }

    unsigned long long id = trade_id;
    MYSQL_BIND param{};
    param.buffer_type = MYSQL_TYPE_LONGLONG;
    param.buffer = &id;
    param.is_unsigned = true;

    if (mysql_stmt_bind_param(stmt, &param) != 0) {
        return std::nullopt;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return std::nullopt;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return std::nullopt;
    }
    MysqlStmtResultGuard result_guard(stmt);

    TradeRow row;
    row.bind_result(stmt);

    if (mysql_stmt_fetch(stmt) != 0) {
        return std::nullopt;
    }

    return row.to_record();
}

std::vector<TradeRecord> MysqlTradeRepository::list_trades_by_order(
    std::uint64_t order_id) const {
    static const std::string kSql =
        std::string("SELECT ") + kTradeColumns +
        " FROM trades "
        "WHERE buy_order_id = ? OR sell_order_id = ? "
        "ORDER BY trade_id";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return {};
    }

    unsigned long long id = order_id;
    MYSQL_BIND params[2]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &id;
    params[1].is_unsigned = true;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return {};
    }

    return fetch_all(stmt);
}

std::vector<TradeRecord> MysqlTradeRepository::list_trades_by_account(
    std::uint64_t account_id) const {
    static const std::string kSql =
        std::string("SELECT ") + kTradeColumns +
        " FROM trades "
        "WHERE buyer_account_id = ? OR seller_account_id = ? "
        "ORDER BY trade_id";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return {};
    }

    unsigned long long id = account_id;
    MYSQL_BIND params[2]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &id;
    params[1].is_unsigned = true;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return {};
    }

    return fetch_all(stmt);
}

std::vector<TradeRecord> MysqlTradeRepository::list_trades_by_symbol(
    const std::string& symbol) const {
    if (symbol.empty()) {
        return {};
    }

    static const std::string kSql =
        std::string("SELECT ") + kTradeColumns +
        " FROM trades WHERE symbol = ? ORDER BY trade_id";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return {};
    }

    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());

    MYSQL_BIND param{};
    param.buffer_type = MYSQL_TYPE_STRING;
    param.buffer = const_cast<char*>(symbol.data());
    param.buffer_length = symbol_length;
    param.length = &symbol_length;

    if (mysql_stmt_bind_param(stmt, &param) != 0) {
        return {};
    }

    return fetch_all(stmt);
}

std::uint64_t MysqlTradeRepository::next_trade_id() const {
    static const std::string kSql =
        "SELECT COALESCE(MAX(trade_id), 0) + 1 FROM trades";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return 0;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return 0;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return 0;
    }
    MysqlStmtResultGuard result_guard(stmt);

    unsigned long long next = 0;

    MYSQL_BIND result{};
    result.buffer_type = MYSQL_TYPE_LONGLONG;
    result.buffer = &next;
    result.is_unsigned = true;

    if (mysql_stmt_bind_result(stmt, &result) != 0) {
        return 0;
    }

    if (mysql_stmt_fetch(stmt) != 0) {
        return 0;
    }

    return next;
}

} // namespace matching
