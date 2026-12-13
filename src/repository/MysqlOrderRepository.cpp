// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/repository/MysqlOrderRepository.h"

#include <string>

namespace matching {

namespace {

struct OrderRow {
    unsigned long long order_id = 0;
    unsigned long long account_id = 0;
    char client_order_id[65]{};
    unsigned long client_order_id_length = 0;
    char symbol[33]{};
    unsigned long symbol_length = 0;
    signed char side = 0;
    long long price_cents = 0;
    long long quantity = 0;
    long long filled = 0;
    signed char status = 0;
    unsigned long long sequence = 0;

    MYSQL_BIND result[10]{};

    void bind_result(MYSQL_STMT* stmt) {
        result[0].buffer_type = MYSQL_TYPE_LONGLONG;
        result[0].buffer = &order_id;
        result[0].is_unsigned = true;

        result[1].buffer_type = MYSQL_TYPE_LONGLONG;
        result[1].buffer = &account_id;
        result[1].is_unsigned = true;

        result[2].buffer_type = MYSQL_TYPE_STRING;
        result[2].buffer = client_order_id;
        result[2].buffer_length = sizeof(client_order_id) - 1;
        result[2].length = &client_order_id_length;

        result[3].buffer_type = MYSQL_TYPE_STRING;
        result[3].buffer = symbol;
        result[3].buffer_length = sizeof(symbol) - 1;
        result[3].length = &symbol_length;

        result[4].buffer_type = MYSQL_TYPE_TINY;
        result[4].buffer = &side;
        result[4].is_unsigned = false;

        result[5].buffer_type = MYSQL_TYPE_LONGLONG;
        result[5].buffer = &price_cents;
        result[5].is_unsigned = false;

        result[6].buffer_type = MYSQL_TYPE_LONGLONG;
        result[6].buffer = &quantity;
        result[6].is_unsigned = false;

        result[7].buffer_type = MYSQL_TYPE_LONGLONG;
        result[7].buffer = &filled;
        result[7].is_unsigned = false;

        result[8].buffer_type = MYSQL_TYPE_TINY;
        result[8].buffer = &status;
        result[8].is_unsigned = false;

        result[9].buffer_type = MYSQL_TYPE_LONGLONG;
        result[9].buffer = &sequence;
        result[9].is_unsigned = true;

        mysql_stmt_bind_result(stmt, result);
    }

    OrderRecord to_record() const {
        OrderRecord record;
        record.order.id = order_id;
        record.order.account_id = account_id;
        record.order.side = static_cast<Side>(side);
        record.order.price_cents = price_cents;
        record.order.quantity = quantity;
        record.order.filled = filled;
        record.order.status = static_cast<OrderStatus>(status);
        record.order.sequence = sequence;
        record.client_order_id.assign(client_order_id, client_order_id_length);
        record.symbol.assign(symbol, symbol_length);
        return record;
    }
};

const char* kOrderColumns =
    "order_id, account_id, client_order_id, symbol, side, "
    "price_cents, quantity, filled, status, sequence";

} // namespace

MysqlOrderRepository::MysqlOrderRepository(MysqlConnection& conn)
    : conn_(conn) {}

bool MysqlOrderRepository::insert_order(const OrderRecord& record) {
    if (record.order.id == 0 ||
        record.order.account_id == 0 ||
        record.symbol.empty() ||
        record.client_order_id.empty() ||
        record.order.price_cents <= 0 ||
        record.order.quantity <= 0 ||
        record.order.filled < 0 ||
        record.order.filled > record.order.quantity ||
        record.order.sequence == 0) {
        return false;
    }

    static const std::string kSql =
        "INSERT INTO orders "
        "(order_id, account_id, client_order_id, symbol, side, "
        "price_cents, quantity, filled, status, sequence) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    unsigned long long order_id = record.order.id;
    unsigned long long account_id = record.order.account_id;
    unsigned long client_order_id_length =
        static_cast<unsigned long>(record.client_order_id.size());
    unsigned long symbol_length =
        static_cast<unsigned long>(record.symbol.size());
    signed char side = static_cast<signed char>(record.order.side);
    long long price_cents = record.order.price_cents;
    long long quantity = record.order.quantity;
    long long filled = record.order.filled;
    signed char status = static_cast<signed char>(record.order.status);
    unsigned long long sequence = record.order.sequence;

    MYSQL_BIND params[10]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &order_id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &account_id;
    params[1].is_unsigned = true;

    params[2].buffer_type = MYSQL_TYPE_STRING;
    params[2].buffer = const_cast<char*>(record.client_order_id.data());
    params[2].buffer_length = client_order_id_length;
    params[2].length = &client_order_id_length;

    params[3].buffer_type = MYSQL_TYPE_STRING;
    params[3].buffer = const_cast<char*>(record.symbol.data());
    params[3].buffer_length = symbol_length;
    params[3].length = &symbol_length;

    params[4].buffer_type = MYSQL_TYPE_TINY;
    params[4].buffer = &side;
    params[4].is_unsigned = false;

    params[5].buffer_type = MYSQL_TYPE_LONGLONG;
    params[5].buffer = &price_cents;
    params[5].is_unsigned = false;

    params[6].buffer_type = MYSQL_TYPE_LONGLONG;
    params[6].buffer = &quantity;
    params[6].is_unsigned = false;

    params[7].buffer_type = MYSQL_TYPE_LONGLONG;
    params[7].buffer = &filled;
    params[7].is_unsigned = false;

    params[8].buffer_type = MYSQL_TYPE_TINY;
    params[8].buffer = &status;
    params[8].is_unsigned = false;

    params[9].buffer_type = MYSQL_TYPE_LONGLONG;
    params[9].buffer = &sequence;
    params[9].is_unsigned = true;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    return mysql_stmt_execute(stmt) == 0;
}

std::optional<OrderRecord> MysqlOrderRepository::get_order(
    std::uint64_t order_id) const {
    static const std::string kSql =
        std::string("SELECT ") + kOrderColumns +
        " FROM orders WHERE order_id = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return std::nullopt;
    }

    unsigned long long id = order_id;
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

    OrderRow row;
    row.bind_result(stmt);

    if (mysql_stmt_fetch(stmt) != 0) {
        return std::nullopt;
    }

    return row.to_record();
}

bool MysqlOrderRepository::update_order(const OrderRecord& record) {
    if (record.order.id == 0 ||
        record.order.filled < 0 ||
        record.order.filled > record.order.quantity) {
        return false;
    }

    static const std::string kSql =
        "UPDATE orders "
        "SET filled = ?, status = ? "
        "WHERE order_id = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    long long filled = record.order.filled;
    signed char status = static_cast<signed char>(record.order.status);
    unsigned long long order_id = record.order.id;

    MYSQL_BIND params[3]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &filled;
    params[0].is_unsigned = false;

    params[1].buffer_type = MYSQL_TYPE_TINY;
    params[1].buffer = &status;
    params[1].is_unsigned = false;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &order_id;
    params[2].is_unsigned = true;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return false;
    }

    return mysql_stmt_affected_rows(stmt) > 0;
}

std::vector<OrderRecord> MysqlOrderRepository::list_active_orders(
    const std::string& symbol) const {
    std::vector<OrderRecord> records;
    if (symbol.empty()) {
        return records;
    }

    static const std::string kSql =
        std::string("SELECT ") + kOrderColumns +
        " FROM orders "
        "WHERE symbol = ? AND status IN (0, 1) "
        "ORDER BY sequence";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return records;
    }

    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());

    MYSQL_BIND param{};
    param.buffer_type = MYSQL_TYPE_STRING;
    param.buffer = const_cast<char*>(symbol.data());
    param.buffer_length = symbol_length;
    param.length = &symbol_length;

    if (mysql_stmt_bind_param(stmt, &param) != 0) {
        return records;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return records;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return records;
    }
    MysqlStmtResultGuard result_guard(stmt);

    OrderRow row;
    row.bind_result(stmt);

    while (mysql_stmt_fetch(stmt) == 0) {
        records.push_back(row.to_record());
    }

    return records;
}

std::uint64_t MysqlOrderRepository::next_sequence(
    const std::string& symbol) const {
    if (symbol.empty()) {
        return 0;
    }

    static const std::string kSql =
        "SELECT COALESCE(MAX(sequence),0) + 1 "
        "FROM orders WHERE symbol = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return 0;
    }

    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());

    MYSQL_BIND param{};
    param.buffer_type = MYSQL_TYPE_STRING;
    param.buffer = const_cast<char*>(symbol.data());
    param.buffer_length = symbol_length;
    param.length = &symbol_length;

    if (mysql_stmt_bind_param(stmt, &param) != 0) {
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

std::vector<OrderRecord> MysqlOrderRepository::list_orders_by_symbol(
    const std::string& symbol) const {
    std::vector<OrderRecord> records;
    if (symbol.empty()) {
        return records;
    }

    static const std::string kSql =
        std::string("SELECT ") + kOrderColumns +
        " FROM orders WHERE symbol = ? ORDER BY sequence";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return records;
    }

    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());

    MYSQL_BIND param{};
    param.buffer_type = MYSQL_TYPE_STRING;
    param.buffer = const_cast<char*>(symbol.data());
    param.buffer_length = symbol_length;
    param.length = &symbol_length;

    if (mysql_stmt_bind_param(stmt, &param) != 0) {
        return records;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return records;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return records;
    }
    MysqlStmtResultGuard result_guard(stmt);

    OrderRow row;
    row.bind_result(stmt);

    while (mysql_stmt_fetch(stmt) == 0) {
        records.push_back(row.to_record());
    }

    return records;
}

std::vector<std::string> MysqlOrderRepository::list_distinct_symbols() const {
    std::vector<std::string> symbols;
    static const std::string kSql =
        "SELECT symbol FROM orders "
        "UNION "
        "SELECT symbol FROM positions "
        "ORDER BY symbol";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return symbols;
    }
    if (mysql_stmt_execute(stmt) != 0) {
        return symbols;
    }
    if (mysql_stmt_store_result(stmt) != 0) {
        return symbols;
    }
    MysqlStmtResultGuard result_guard(stmt);

    char sym_buf[64]{};
    unsigned long sym_len = 0;
    bool is_null = false;

    MYSQL_BIND bind{};
    bind.buffer_type = MYSQL_TYPE_STRING;
    bind.buffer = sym_buf;
    bind.buffer_length = sizeof(sym_buf);
    bind.length = &sym_len;
    bind.is_null = &is_null;

    if (mysql_stmt_bind_result(stmt, &bind) != 0) {
        return symbols;
    }

    while (mysql_stmt_fetch(stmt) == 0) {
        if (!is_null && sym_len > 0U) {
            symbols.emplace_back(sym_buf, sym_len);
        }
    }
    return symbols;
}

} // namespace matching
