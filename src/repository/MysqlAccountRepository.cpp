// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#include "matching/repository/MysqlAccountRepository.h"

#include <cstdint>
#include <string>

namespace matching {

MysqlAccountRepository::MysqlAccountRepository(MysqlConnection& conn)
    : conn_(conn) {}

bool MysqlAccountRepository::create_account(std::uint64_t account_id,
                                            std::int64_t initial_cash) {
    if (account_id == 0 || initial_cash < 0) {
        return false;
    }

    static const std::string kSql =
        "INSERT INTO accounts "
        "(account_id, cash_available, cash_frozen) "
        "VALUES (?, ?, 0)";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    unsigned long long id = account_id;
    long long cash = initial_cash;

    MYSQL_BIND params[2]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &cash;
    params[1].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    return mysql_stmt_execute(stmt) == 0;
}

std::optional<Account> MysqlAccountRepository::get_account(
    std::uint64_t account_id) const {
    static const std::string kSql =
        "SELECT account_id,cash_available,cash_frozen "
        "FROM accounts WHERE account_id = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return std::nullopt;
    }

    unsigned long long id = account_id;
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

    unsigned long long out_id = 0;
    long long out_available = 0;
    long long out_frozen = 0;

    MYSQL_BIND result[3]{};
    result[0].buffer_type = MYSQL_TYPE_LONGLONG;
    result[0].buffer = &out_id;
    result[0].is_unsigned = true;

    result[1].buffer_type = MYSQL_TYPE_LONGLONG;
    result[1].buffer = &out_available;
    result[1].is_unsigned = false;

    result[2].buffer_type = MYSQL_TYPE_LONGLONG;
    result[2].buffer = &out_frozen;
    result[2].is_unsigned = false;

    if (mysql_stmt_bind_result(stmt, result) != 0) {
        return std::nullopt;
    }

    const int fetch_result = mysql_stmt_fetch(stmt);
    if (fetch_result == MYSQL_NO_DATA || fetch_result != 0) {
        return std::nullopt;
    }

    Account account;
    account.id = out_id;
    account.cash_available = out_available;
    account.cash_frozen = out_frozen;
    return account;
}

bool MysqlAccountRepository::update_cash(std::uint64_t account_id,
                                         std::int64_t cash_available,
                                         std::int64_t cash_frozen) {
    if (cash_available < 0 || cash_frozen < 0) {
        return false;
    }

    static const std::string kSql =
        "UPDATE accounts "
        "SET cash_available = ?, cash_frozen = ? "
        "WHERE account_id = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    long long available = cash_available;
    long long frozen = cash_frozen;
    unsigned long long id = account_id;

    MYSQL_BIND params[3]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &available;
    params[0].is_unsigned = false;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &frozen;
    params[1].is_unsigned = false;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &id;
    params[2].is_unsigned = true;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return false;
    }

    return mysql_stmt_affected_rows(stmt) > 0;
}

bool MysqlAccountRepository::freeze_cash(std::uint64_t account_id,
                                         std::int64_t amount) {
    if (account_id == 0 || amount <= 0) {
        return false;
    }

    static const std::string kSql =
        "UPDATE accounts "
        "SET cash_available = cash_available - ?, "
        "    cash_frozen = cash_frozen + ? "
        "WHERE account_id = ? "
        "  AND cash_available >= ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    long long available_delta = amount;
    long long frozen_delta = amount;
    unsigned long long id = account_id;
    long long required = amount;

    MYSQL_BIND params[4]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &available_delta;
    params[0].is_unsigned = false;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &frozen_delta;
    params[1].is_unsigned = false;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &id;
    params[2].is_unsigned = true;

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

bool MysqlAccountRepository::release_cash(std::uint64_t account_id,
                                          std::int64_t amount) {
    if (account_id == 0 || amount <= 0) {
        return false;
    }

    static const std::string kSql =
        "UPDATE accounts "
        "SET cash_available = cash_available + ?, "
        "    cash_frozen = cash_frozen - ? "
        "WHERE account_id = ? "
        "  AND cash_frozen >= ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    long long available_delta = amount;
    long long frozen_delta = amount;
    unsigned long long id = account_id;
    long long required = amount;

    MYSQL_BIND params[4]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &available_delta;
    params[0].is_unsigned = false;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &frozen_delta;
    params[1].is_unsigned = false;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &id;
    params[2].is_unsigned = true;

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

// 项目意义：服务于 MysqlLedger::deposit_cash（充值）和 MysqlLedger::settle_trade（卖方收款）。
// 直接让 MySQL 执行 cash_available = cash_available + ?，利用 InnoDB 行级排他锁保证多品种并发入账不丢钱。
bool MysqlAccountRepository::add_cash(std::uint64_t account_id,
                                      std::int64_t amount) {
    if (account_id == 0 || amount <= 0) {
        return false;
    }

    static const std::string kSql =
        "UPDATE accounts "
        "SET cash_available = cash_available + ? "
        "WHERE account_id = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    long long delta = amount;
    unsigned long long id = account_id;

    MYSQL_BIND params[2]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &delta;
    params[0].is_unsigned = false;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &id;
    params[1].is_unsigned = true;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return false;
    }

    return mysql_stmt_affected_rows(stmt) > 0;
}

// 项目意义：服务于 MysqlLedger::settle_trade 中的买方资金交割。
// 通过 WHERE cash_frozen >= ? 在同一条原子 UPDATE 中完成校验、核销冻结款和退差价。
bool MysqlAccountRepository::settle_buyer_cash(
    std::uint64_t account_id,
    std::int64_t reserved_cash,
    std::int64_t price_improvement) {
    if (account_id == 0 || reserved_cash <= 0 || price_improvement < 0) {
        return false;
    }

    static const std::string kSql =
        "UPDATE accounts "
        "SET cash_frozen = cash_frozen - ?, "
        "    cash_available = cash_available + ? "
        "WHERE account_id = ? "
        "  AND cash_frozen >= ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    long long frozen_delta = reserved_cash;
    long long available_delta = price_improvement;
    unsigned long long id = account_id;
    long long required_frozen = reserved_cash;

    MYSQL_BIND params[4]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &frozen_delta;
    params[0].is_unsigned = false;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &available_delta;
    params[1].is_unsigned = false;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &id;
    params[2].is_unsigned = true;

    params[3].buffer_type = MYSQL_TYPE_LONGLONG;
    params[3].buffer = &required_frozen;
    params[3].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return false;
    }

    return mysql_stmt_affected_rows(stmt) > 0;
}

// 项目意义：在事务最开始按固定升序对本次成交涉及的全部账户加 InnoDB 排他行锁（X 锁）。
bool MysqlAccountRepository::lock_account(std::uint64_t account_id) {
    if (account_id == 0) {
        return false;
    }

    static const std::string kSql =
        "SELECT account_id FROM accounts WHERE account_id = ? FOR UPDATE";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    unsigned long long id = account_id;
    MYSQL_BIND param{};
    param.buffer_type = MYSQL_TYPE_LONGLONG;
    param.buffer = &id;
    param.is_unsigned = true;

    if (mysql_stmt_bind_param(stmt, &param) != 0) {
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return false;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return false;
    }
    MysqlStmtResultGuard result_guard(stmt);
    return true;
}

std::vector<Account> MysqlAccountRepository::list_accounts() const {
    std::vector<Account> accounts;

    static const std::string kSql =
        "SELECT account_id, cash_available, cash_frozen FROM accounts";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return accounts;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return accounts;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return accounts;
    }
    MysqlStmtResultGuard result_guard(stmt);

    unsigned long long out_id = 0;
    long long out_available = 0;
    long long out_frozen = 0;

    MYSQL_BIND result[3]{};
    result[0].buffer_type = MYSQL_TYPE_LONGLONG;
    result[0].buffer = &out_id;
    result[0].is_unsigned = true;

    result[1].buffer_type = MYSQL_TYPE_LONGLONG;
    result[1].buffer = &out_available;
    result[1].is_unsigned = false;

    result[2].buffer_type = MYSQL_TYPE_LONGLONG;
    result[2].buffer = &out_frozen;
    result[2].is_unsigned = false;

    if (mysql_stmt_bind_result(stmt, result) != 0) {
        return accounts;
    }

    while (mysql_stmt_fetch(stmt) == 0) {
        Account acc;
        acc.id = out_id;
        acc.cash_available = out_available;
        acc.cash_frozen = out_frozen;
        accounts.push_back(acc);
    }

    return accounts;
}

bool MysqlAccountRepository::upsert_account(std::uint64_t account_id,
                                            std::int64_t cash_available,
                                            std::int64_t cash_frozen) {
    if (account_id == 0 || cash_available < 0 || cash_frozen < 0) {
        return false;
    }

    static const std::string kSql =
        "INSERT INTO accounts "
        "(account_id, cash_available, cash_frozen) "
        "VALUES (?, ?, ?) AS new "
        "ON DUPLICATE KEY UPDATE "
        "cash_available = new.cash_available, "
        "cash_frozen = new.cash_frozen";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    unsigned long long id = account_id;
    long long available = cash_available;
    long long frozen = cash_frozen;

    MYSQL_BIND params[3]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_LONGLONG;
    params[1].buffer = &available;
    params[1].is_unsigned = false;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &frozen;
    params[2].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    return mysql_stmt_execute(stmt) == 0;
}

} // namespace matching
