// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/repository/MysqlRequestRepository.h"

#include <string>

namespace matching {

namespace {

struct RequestRow {
    char request_id[65]{};
    unsigned long request_id_length = 0;

    char request_fingerprint[513]{};
    unsigned long request_fingerprint_length = 0;

    unsigned long long account_id = 0;
    signed char command = 0;
    unsigned long long order_id = 0;
    bool order_id_is_null = false;
    signed char status = 0;
    int response_code = 0;

    MYSQL_BIND result[7]{};

    void bind_result(MYSQL_STMT* stmt) {
        result[0].buffer_type = MYSQL_TYPE_STRING;
        result[0].buffer = request_id;
        result[0].buffer_length = sizeof(request_id) - 1;
        result[0].length = &request_id_length;

        result[1].buffer_type = MYSQL_TYPE_STRING;
        result[1].buffer = request_fingerprint;
        result[1].buffer_length = sizeof(request_fingerprint) - 1;
        result[1].length = &request_fingerprint_length;

        result[2].buffer_type = MYSQL_TYPE_LONGLONG;
        result[2].buffer = &account_id;
        result[2].is_unsigned = true;

        result[3].buffer_type = MYSQL_TYPE_TINY;
        result[3].buffer = &command;
        result[3].is_unsigned = false;

        result[4].buffer_type = MYSQL_TYPE_LONGLONG;
        result[4].buffer = &order_id;
        result[4].is_unsigned = true;
        result[4].is_null = &order_id_is_null;

        result[5].buffer_type = MYSQL_TYPE_TINY;
        result[5].buffer = &status;
        result[5].is_unsigned = false;

        result[6].buffer_type = MYSQL_TYPE_LONG;
        result[6].buffer = &response_code;
        result[6].is_unsigned = false;

        mysql_stmt_bind_result(stmt, result);
    }

    RequestLog to_log() const {
        RequestLog log;
        log.request_id.assign(request_id, request_id_length);
        log.request_fingerprint.assign(
            request_fingerprint, request_fingerprint_length);
        log.account_id = account_id;
        log.command = static_cast<RequestCommand>(command);
        if (!order_id_is_null) {
            log.order_id = order_id;
        }
        log.status = static_cast<RequestStatus>(status);
        log.response_code = response_code;
        return log;
    }
};

} // namespace

MysqlRequestRepository::MysqlRequestRepository(MysqlConnection& conn)
    : conn_(conn) {}

bool MysqlRequestRepository::insert_request(const RequestLog& log) {
    if (log.request_id.empty() || log.account_id == 0) {
        return false;
    }

    static const std::string kSql =
        "INSERT INTO request_log "
        "(request_id, request_fingerprint, account_id, "
        " command_type, order_id, status, response_code) "
        "VALUES (?, ?, ?, ?, ?, ?, ?)";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    unsigned long request_id_length =
        static_cast<unsigned long>(log.request_id.size());
    unsigned long fingerprint_length =
        static_cast<unsigned long>(log.request_fingerprint.size());
    unsigned long long account_id = log.account_id;
    signed char command = static_cast<signed char>(log.command);
    unsigned long long order_id = log.order_id.value_or(0);
    bool order_id_is_null = !log.order_id.has_value();
    signed char status = static_cast<signed char>(log.status);
    int response_code = log.response_code;

    MYSQL_BIND params[7]{};
    params[0].buffer_type = MYSQL_TYPE_STRING;
    params[0].buffer = const_cast<char*>(log.request_id.data());
    params[0].buffer_length = request_id_length;
    params[0].length = &request_id_length;

    params[1].buffer_type = MYSQL_TYPE_STRING;
    params[1].buffer = const_cast<char*>(log.request_fingerprint.data());
    params[1].buffer_length = fingerprint_length;
    params[1].length = &fingerprint_length;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &account_id;
    params[2].is_unsigned = true;

    params[3].buffer_type = MYSQL_TYPE_TINY;
    params[3].buffer = &command;
    params[3].is_unsigned = false;

    params[4].buffer_type = MYSQL_TYPE_LONGLONG;
    params[4].buffer = &order_id;
    params[4].is_unsigned = true;
    params[4].is_null = &order_id_is_null;

    params[5].buffer_type = MYSQL_TYPE_TINY;
    params[5].buffer = &status;
    params[5].is_unsigned = false;

    params[6].buffer_type = MYSQL_TYPE_LONG;
    params[6].buffer = &response_code;
    params[6].is_unsigned = false;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    return mysql_stmt_execute(stmt) == 0;
}

std::optional<RequestLog> MysqlRequestRepository::get_request(
    const std::string& request_id) const {
    if (request_id.empty()) {
        return std::nullopt;
    }

    static const std::string kSql =
        "SELECT request_id, request_fingerprint, account_id, "
        "command_type, order_id, status, response_code "
        "FROM request_log WHERE request_id = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return std::nullopt;
    }

    unsigned long request_id_length =
        static_cast<unsigned long>(request_id.size());

    MYSQL_BIND param{};
    param.buffer_type = MYSQL_TYPE_STRING;
    param.buffer = const_cast<char*>(request_id.data());
    param.buffer_length = request_id_length;
    param.length = &request_id_length;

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

    RequestRow row;
    row.bind_result(stmt);

    if (mysql_stmt_fetch(stmt) != 0) {
        return std::nullopt;
    }

    return row.to_log();
}

bool MysqlRequestRepository::update_request(const RequestLog& log) {
    if (log.request_id.empty() || log.account_id == 0) {
        return false;
    }

    static const std::string kSql =
        "UPDATE request_log "
        "SET account_id = ?, command_type = ?, "
        "order_id = ?, status = ?, response_code = ? "
        "WHERE request_id = ?";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return false;
    }

    unsigned long long account_id = log.account_id;
    signed char command = static_cast<signed char>(log.command);
    unsigned long long order_id = log.order_id.value_or(0);
    bool order_id_is_null = !log.order_id.has_value();
    signed char status = static_cast<signed char>(log.status);
    int response_code = log.response_code;
    unsigned long request_id_length =
        static_cast<unsigned long>(log.request_id.size());

    MYSQL_BIND params[6]{};
    params[0].buffer_type = MYSQL_TYPE_LONGLONG;
    params[0].buffer = &account_id;
    params[0].is_unsigned = true;

    params[1].buffer_type = MYSQL_TYPE_TINY;
    params[1].buffer = &command;
    params[1].is_unsigned = false;

    params[2].buffer_type = MYSQL_TYPE_LONGLONG;
    params[2].buffer = &order_id;
    params[2].is_unsigned = true;
    params[2].is_null = &order_id_is_null;

    params[3].buffer_type = MYSQL_TYPE_TINY;
    params[3].buffer = &status;
    params[3].is_unsigned = false;

    params[4].buffer_type = MYSQL_TYPE_LONG;
    params[4].buffer = &response_code;
    params[4].is_unsigned = false;

    params[5].buffer_type = MYSQL_TYPE_STRING;
    params[5].buffer = const_cast<char*>(log.request_id.data());
    params[5].buffer_length = request_id_length;
    params[5].length = &request_id_length;

    if (mysql_stmt_bind_param(stmt, params) != 0) {
        return false;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return false;
    }

    return mysql_stmt_affected_rows(stmt) > 0;
}

std::vector<RequestLog> MysqlRequestRepository::list_requests() const {
    std::vector<RequestLog> logs;

    static const std::string kSql =
        "SELECT request_id, request_fingerprint, account_id, "
        "command_type, order_id, status, response_code "
        "FROM request_log";

    MYSQL_STMT* stmt = conn_.get_or_prepare(kSql);
    if (stmt == nullptr) {
        return logs;
    }

    if (mysql_stmt_execute(stmt) != 0) {
        return logs;
    }

    if (mysql_stmt_store_result(stmt) != 0) {
        return logs;
    }
    MysqlStmtResultGuard result_guard(stmt);

    RequestRow row;
    row.bind_result(stmt);

    while (mysql_stmt_fetch(stmt) == 0) {
        logs.push_back(row.to_log());
    }

    return logs;
}

} // namespace matching
