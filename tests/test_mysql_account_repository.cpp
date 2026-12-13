// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/db/MysqlConnection.h"
#include "matching/repository/MysqlAccountRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlAccountRepository;
using matching::MysqlConnection;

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

    MysqlAccountRepository repo(conn);
    const std::uint64_t test_id = 900001;

    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 900001");

    CHECK(repo.create_account(test_id, 100000));
    CHECK(!repo.create_account(test_id, 50000));

    auto account = repo.get_account(test_id);
    CHECK(account.has_value());
    if (account) {
        CHECK(account->id == test_id);
        CHECK(account->cash_available == 100000);
        CHECK(account->cash_frozen == 0);
    }

    CHECK(repo.update_cash(test_id, 40000, 60000));

    account = repo.get_account(test_id);
    CHECK(account.has_value());
    if (account) {
        CHECK(account->cash_available == 40000);
        CHECK(account->cash_frozen == 60000);
    }

    // 验证 CLIENT_FOUND_ROWS 下，相同值更新仍返回 true。
    CHECK(repo.update_cash(test_id, 40000, 60000));

    // 验证 upsert_account（已存在覆盖 + 相同值幂等 + list_accounts 全表加载）
    CHECK(repo.upsert_account(test_id, 70000, 30000));
    CHECK(repo.upsert_account(test_id, 70000, 30000));
    bool found_in_list = false;
    for (const auto& item : repo.list_accounts()) {
        if (item.id == test_id) {
            found_in_list = true;
            CHECK(item.cash_available == 70000);
            CHECK(item.cash_frozen == 30000);
        }
    }
    CHECK(found_in_list);

    CHECK(!repo.update_cash(test_id + 1, 0, 0));
    CHECK(!repo.get_account(test_id + 1).has_value());

    mysql_query(conn.handle(),
                "DELETE FROM accounts WHERE account_id = 900001");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL ACCOUNT REPOSITORY TESTS PASSED\n";
        return 0;
    }

    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}