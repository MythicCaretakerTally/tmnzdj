#include "matching/repository/MysqlPositionRepository.h"

#include <string>

namespace matching {

MysqlPositionRepository::MysqlPositionRepository(MysqlConnection& conn)
    : conn_(conn) {}

std::optional<Position> MysqlPositionRepository::get_position(
    std::uint64_t account_id,
    const std::string& symbol) const {
    if (account_id == 0 || symbol.empty()) {
        return std::nullopt;
    }

    static const std::string kSql =
        "SELECT available, frozen "
        "FROM positions "
        "WHERE account_id = ? AND symbol = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return std::nullopt;
    }

    unsigned long long id = account_id;
    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());

    MYSQL_BIND params[2]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_STRING;
    params[1].buffer = const_cast<char*>(symbol.data());
    params[1].buffer_length = symbol_length;
    params[1].length = &symbol_length;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return std::nullopt;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return std::nullopt;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return std::nullopt;
    }
    MysqlStmtResultGuard result_guard(stmt);

    long long out_available = 0;
    long long out_frozen = 0;

    MYSQL_BIND result[2]{};
    result[0].buffer_type = MYSQL_TYPE_LONGLONG;
    result[0].buffer = &out_available;
    result[0].is_unsigned = false;

    result[1].buffer_type = MYSQL_TYPE_LONGLONG;
    result[1].buffer = &out_frozen;
    result[1].is_unsigned = false;

    if (mysql_stmt_bind_result(stmt, result) != 0) {
        return std::nullopt;
    }

    const int fetch_result = mysql_stmt_fetch(stmt);
    if (fetch_result == MYSQL_NO_DATA || fetch_result != 0) {
        return std::nullopt;
    }

    Position position;
    position.available = out_available;
    position.frozen = out_frozen;
    return position;
}

bool MysqlPositionRepository::upsert_position(
    std::uint64_t account_id,
    const std::string& symbol,
    std::int64_t available,
    std::int64_t frozen) {
    if (account_id == 0 || symbol.empty()) {
        return false;
    }
    if (available < 0 || frozen < 0) {
        return false;
    }

    static const std::string kSql =
        "INSERT INTO positions "
        "(account_id, symbol, available, frozen) "
        "VALUES (?, ?, ?, ?) AS new "
        "ON DUPLICATE KEY UPDATE "
        "available = new.available, "
        "frozen = new.frozen";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    unsigned long long id = account_id;
    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());
    long long available_value = available;
    long long frozen_value = frozen;

    MYSQL_BIND params[4]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_STRING;
    params[1].buffer = const_cast<char*>(symbol.data());
    params[1].buffer_length = symbol_length;
    params[1].length = &symbol_length;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &available_value;
    params[2].is_unsigned = false;

    params[3].buffer_type = MYSQL_TYPE_LONGLONG;
    params[3].buffer = &frozen_value;
    params[3].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    return mysql_stmt_execute(stmt) == 0;
}

bool MysqlPositionRepository::freeze_position(
    std::uint64_t account_id,
    const std::string& symbol,
    std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }

    static const std::string kSql =
        "UPDATE positions "
        "SET available = available - ?, "
        "    frozen = frozen + ? "
        "WHERE account_id = ? "
        "  AND symbol = ? "
        "  AND available >= ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    long long available_delta = quantity;
    long long frozen_delta = quantity;
    unsigned long long id = account_id;
    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());
    long long required = quantity;

    MYSQL_BIND params[5]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &available_delta;
    params[0].is_unsigned = false;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &frozen_delta;
    params[1].is_unsigned = false;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &id;
    params[2].is_unsigned = true;

    params[3].buffer_type = MYSQL_TYPE_STRING;
    params[3].buffer = const_cast<char*>(symbol.data());
    params[3].buffer_length = symbol_length;
    params[3].length = &symbol_length;

    params[4].buffer_type = MYSQL_TYPE_LONGLONG;
    params[4].buffer = &required;
    params[4].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return false;
    }

    return mysql_stmt_affected_rows(stmt) > 0;
}

bool MysqlPositionRepository::release_position(
    std::uint64_t account_id,
    const std::string& symbol,
    std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }

    static const std::string kSql =
        "UPDATE positions "
        "SET available = available + ?, "
        "    frozen = frozen - ? "
        "WHERE account_id = ? "
        "  AND symbol = ? "
        "  AND frozen >= ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    long long available_delta = quantity;
    long long frozen_delta = quantity;
    unsigned long long id = account_id;
    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());
    long long required = quantity;

    MYSQL_BIND params[5]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &available_delta;
    params[0].is_unsigned = false;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &frozen_delta;
    params[1].is_unsigned = false;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &id;
    params[2].is_unsigned = true;

    params[3].buffer_type = MYSQL_TYPE_STRING;
    params[3].buffer = const_cast<char*>(symbol.data());
    params[3].buffer_length = symbol_length;
    params[3].length = &symbol_length;

    params[4].buffer_type = MYSQL_TYPE_LONGLONG;
    params[4].buffer = &required;
    params[4].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return false;
    }

    return mysql_stmt_affected_rows(stmt) > 0;
}

// 项目意义：服务于 MysqlLedger::deposit_position（充持仓）和 MysqlLedger::settle_trade（买方拿到成交持仓）。
bool MysqlPositionRepository::add_available_position(
    std::uint64_t account_id,
    const std::string& symbol,
    std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }

    static const std::string kSql =
        "INSERT INTO positions "
        "(account_id, symbol, available, frozen) "
        "VALUES (?, ?, ?, 0) AS new "
        "ON DUPLICATE KEY UPDATE "
        "available = positions.available + new.available";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    unsigned long long id = account_id;
    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());
    long long available_delta = quantity;

    MYSQL_BIND params[3]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_STRING;
    params[1].buffer = const_cast<char*>(symbol.data());
    params[1].buffer_length = symbol_length;
    params[1].length = &symbol_length;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &available_delta;
    params[2].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    return mysql_stmt_execute(stmt) == 0;
}

// 项目意义：服务于 MysqlLedger::settle_trade 中的卖方持仓交割。
bool MysqlPositionRepository::consume_frozen_position(
    std::uint64_t account_id,
    const std::string& symbol,
    std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }

    static const std::string kSql =
        "UPDATE positions "
        "SET frozen = frozen - ? "
        "WHERE account_id = ? "
        "  AND symbol = ? "
        "  AND frozen >= ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    long long frozen_delta = quantity;
    unsigned long long id = account_id;
    unsigned long symbol_length =
        static_cast<unsigned long>(symbol.size());
    long long required = quantity;

    MYSQL_BIND params[4]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &frozen_delta;
    params[0].is_unsigned = false;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &id;
    params[1].is_unsigned = true;

    params[2].buffer_type = MYSQL_TYPE_STRING;
    params[2].buffer = const_cast<char*>(symbol.data());
    params[2].buffer_length = symbol_length;
    params[2].length = &symbol_length;

    params[3].buffer_type = MYSQL_TYPE_LONGLONG;
    params[3].buffer = &required;
    params[3].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return false;
    }

    return mysql_stmt_affected_rows(stmt) > 0;
}

std::vector<PositionRecord> MysqlPositionRepository::list_positions() const {
    std::vector<PositionRecord> records;

    static const std::string kSql =
        "SELECT account_id, symbol, available, frozen FROM positions";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return records;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return records;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return records;
    }
    MysqlStmtResultGuard result_guard(stmt);

    unsigned long long out_id = 0;
    char out_symbol[33]{};
    unsigned long out_symbol_len = 0;
    long long out_available = 0;
    long long out_frozen = 0;

    MYSQL_BIND result[4]{};
    result[0].buffer_type = MYSQL_TYPE_LONGLONG;
    result[0].buffer = &out_id;
    result[0].is_unsigned = true;

    result[1].buffer_type = MYSQL_TYPE_STRING;
    result[1].buffer = out_symbol;
    result[1].buffer_length = sizeof(out_symbol) - 1;
    result[1].length = &out_symbol_len;

    result[2].buffer_type = MYSQL_TYPE_LONGLONG;
    result[2].buffer = &out_available;
    result[2].is_unsigned = false;

    result[3].buffer_type = MYSQL_TYPE_LONGLONG;
    result[3].buffer = &out_frozen;
    result[3].is_unsigned = false;

    if (mysql_stmt_bind_result(stmt, result) != 0) {
        return records;
    }

    while (mysql_stmt_fetch(stmt) == 0) {
        PositionRecord rec;
        rec.account_id = out_id;
        rec.symbol.assign(out_symbol, out_symbol_len);
        rec.position.available = out_available;
        rec.position.frozen = out_frozen;
        records.push_back(std::move(rec));
    }

    return records;
}

} // namespace matching
