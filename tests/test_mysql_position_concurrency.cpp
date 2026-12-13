#include "matching/MysqlLedger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <thread>

using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlTransaction;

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
        return 1;
    }

    MysqlConnection setup_conn("localhost", "matching", password, "matching");
    if (!setup_conn.ok()) {
        return 1;
    }

    const std::uint64_t seller = 999001;
    const char* symbol = "BTC-POS";

    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id = 999001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id = 999001");

    {
        MysqlTransaction tx(setup_conn);
        CHECK(tx.begin());
        MysqlLedger setup(setup_conn);
        CHECK(setup.create_account(seller, 0));
        CHECK(setup.deposit_position(seller, symbol, 10));
        CHECK(tx.commit());
    }

    MysqlConnection conn1("localhost", "matching", password, "matching");
    MysqlConnection conn2("localhost", "matching", password, "matching");
    CHECK(conn1.ok());
    CHECK(conn2.ok());

    MysqlLedger ledger1(conn1);
    MysqlLedger ledger2(conn2);

    std::atomic<bool> go{false};
    bool result1 = false;
    bool result2 = false;

    std::thread t1([&] {
        while (!go.load()) {
        }

        MysqlTransaction tx(conn1);
        if (!tx.begin()) {
            return;
        }

        if (ledger1.freeze_position(seller, symbol, 6)) {
            result1 = tx.commit();
        } else {
            tx.rollback();
        }
    });

    std::thread t2([&] {
        while (!go.load()) {
        }

        MysqlTransaction tx(conn2);
        if (!tx.begin()) {
            return;
        }

        if (ledger2.freeze_position(seller, symbol, 6)) {
            result2 = tx.commit();
        } else {
            tx.rollback();
        }
    });

    go.store(true);
    t1.join();
    t2.join();

    CHECK(result1 != result2);

    MysqlLedger ledger(setup_conn);
    const auto position = ledger.get_position(seller, symbol);
    CHECK(position.available == 4);
    CHECK(position.frozen == 6);

    mysql_query(setup_conn.handle(),
                "DELETE FROM positions WHERE account_id = 999001");
    mysql_query(setup_conn.handle(),
                "DELETE FROM accounts WHERE account_id = 999001");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL POSITION CONCURRENCY TESTS PASSED\n";
        return 0;
    }
    return 1;
}
