// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/db/MysqlConnection.h"

namespace matching {

MysqlConnection::MysqlConnection(const std::string& host,
                                 const std::string& user,
                                 const std::string& password,
                                 const std::string& database,
                                 unsigned int port) {
    conn_ = mysql_init(nullptr);
    if (conn_ == nullptr) {
        return;
    }

    mysql_options(conn_, MYSQL_SET_CHARSET_NAME, "utf8mb4");//配置

    MYSQL* connected = mysql_real_connect(//登录
        conn_,
        host.c_str(),
        user.c_str(),
        password.c_str(),
        database.c_str(),
        port,
        nullptr,
        CLIENT_FOUND_ROWS);

    if (connected == nullptr) {
        mysql_close(conn_);
        conn_ = nullptr;
    }
}

MysqlConnection::~MysqlConnection() {
    // 必须先释放依附于该连接的所有 MYSQL_STMT，再关闭底层 MYSQL 连接，防止析构顺序导致野指针访问
    stmt_cache_.clear();
    if (conn_ != nullptr) {
        mysql_close(conn_);
        conn_ = nullptr;
    }
}

MYSQL_STMT* MysqlConnection::get_or_prepare(const std::string& sql) const {
    if (conn_ == nullptr || sql.empty()) {
        return nullptr;
    }

    auto it = stmt_cache_.find(sql);
    if (it != stmt_cache_.end()) {
        return it->second.get();
    }

    StmtPtr stmt(mysql_stmt_init(conn_));
    if (!stmt) {
        return nullptr;
    }

    if (mysql_stmt_prepare(
            stmt.get(),
            sql.data(),
            static_cast<unsigned long>(sql.size())) != 0) {
        return nullptr;
    }

    MYSQL_STMT* raw = stmt.get();
    stmt_cache_.emplace(sql, std::move(stmt));
    return raw;
}

bool MysqlConnection::ping() {
    return conn_ != nullptr && mysql_ping(conn_) == 0;
}

const char* MysqlConnection::error() const noexcept {
    if (conn_ == nullptr) {
        return "not connected";
    }
    return mysql_error(conn_);
}

} // namespace matching
