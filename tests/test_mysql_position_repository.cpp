// free signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/db/MysqlConnection.h"
#include "matching/repository/MysqlAccountRepository.h"
#include "matching/repository/MysqlPositionRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlAccountRepository;
using matching::MysqlConnection;
using matching::MysqlPositionRepository;

static int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::cerr << "CHECK failed: " #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                          \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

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

    MysqlAccountRepository account_repo(conn);
    MysqlPositionRepository position_repo(conn);

    const std::uint64_t test_id = 900002;
    const char* symbol = "BTC-CNY";

    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id = 900002");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 900002");

    CHECK(account_repo.create_account(test_id, 0));
    CHECK(!position_repo.get_position(test_id, symbol).has_value());

    CHECK(position_repo.upsert_position(test_id, symbol, 10, 0));

    auto position = position_repo.get_position(test_id, symbol);
    CHECK(position.has_value());
    if (position) {
        CHECK(position->available == 10);
        CHECK(position->frozen == 0);
    }

    CHECK(position_repo.upsert_position(test_id, symbol, 6, 4));

    position = position_repo.get_position(test_id, symbol);
    CHECK(position.has_value());
    if (position) {
        CHECK(position->available == 6);
        CHECK(position->frozen == 4);
    }

    // 相同值再次 upsert，应该成功。
    CHECK(position_repo.upsert_position(test_id, symbol, 6, 4));

    bool found_pos = false;
    for (const auto& rec : position_repo.list_positions()) {
        if (rec.account_id == test_id && rec.symbol == symbol) {
            found_pos = true;
            CHECK(rec.position.available == 6);
            CHECK(rec.position.frozen == 4);
        }
    }
    CHECK(found_pos);

    CHECK(!position_repo.upsert_position(test_id, symbol, -1, 0));
    CHECK(!position_repo.upsert_position(test_id, symbol, 0, -1));
    CHECK(!position_repo.upsert_position(test_id + 1, symbol, 1, 0));
    CHECK(!position_repo.upsert_position(test_id, "", 1, 0));

    mysql_query(conn.handle(),
                "DELETE FROM positions WHERE account_id = 900002");
    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 900002");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL POSITION REPOSITORY TESTS PASSED\n";
        return 0;
    }

    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}
