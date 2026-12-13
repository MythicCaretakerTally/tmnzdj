// free signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/db/MysqlConnection.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlConnection;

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

    if (mysql_query(conn.handle(), "SELECT 1") != 0) {
        std::cerr << "query failed: " << conn.error() << "\n";
        return 1;
    }

    MYSQL_RES* result = mysql_store_result(conn.handle());
    if (result == nullptr) {
        std::cerr << "store_result failed: " << conn.error() << "\n";
        return 1;
    }

    MYSQL_ROW row = mysql_fetch_row(result);
    if (row == nullptr || row[0] == nullptr) {
        mysql_free_result(result);
        std::cerr << "no result\n";
        return 1;
    }

    std::cout << "MySQL connected, SELECT 1 = " << row[0] << "\n";
    mysql_free_result(result);
    return 0;
}