// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/Ledger.h"

#include <iostream>

using matching::Ledger;
using matching::Position;

static int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::cerr << "CHECK failed: " #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                          \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

static void test_create_account() {
    Ledger ledger;

    CHECK(!ledger.create_account(0, 100000));
    CHECK(!ledger.create_account(1, -1));
    CHECK(ledger.create_account(1, 100000));
    CHECK(!ledger.create_account(1, 50000));

    auto account = ledger.get_account(1);
    CHECK(account.has_value());
    if (account) {
        CHECK(account->id == 1);
        CHECK(account->cash_available == 100000);
        CHECK(account->cash_frozen == 0);
    }

    CHECK(!ledger.get_account(999).has_value());
}

static void test_cash() {
    Ledger ledger;
    CHECK(ledger.create_account(1, 100000));

    CHECK(ledger.deposit_cash(1, 50000));
    auto account = ledger.get_account(1);
    CHECK(account.has_value());
    if (account) {
        CHECK(account->cash_available == 150000);
        CHECK(account->cash_frozen == 0);
    }

    CHECK(ledger.freeze_cash(1, 30000));
    account = ledger.get_account(1);
    CHECK(account.has_value());
    if (account) {
        CHECK(account->cash_available == 120000);
        CHECK(account->cash_frozen == 30000);
    }

    CHECK(ledger.release_cash(1, 10000));
    account = ledger.get_account(1);
    CHECK(account.has_value());
    if (account) {
        CHECK(account->cash_available == 130000);
        CHECK(account->cash_frozen == 20000);
    }

    CHECK(!ledger.freeze_cash(1, 200000));
    CHECK(!ledger.release_cash(1, 30000));
    CHECK(ledger.deposit_cash(999, 100) == false);
    CHECK(ledger.freeze_cash(999, 100) == false);
}

static void test_position() {
    Ledger ledger;
    CHECK(ledger.create_account(1, 0));

    CHECK(ledger.deposit_position(1, "BTC-CNY", 10));

    Position position = ledger.get_position(1, "BTC-CNY");
    CHECK(position.available == 10);
    CHECK(position.frozen == 0);

    // 这里会抓住 freeze_position 检查 frozen 而不是 available 的 bug。
    CHECK(ledger.freeze_position(1, "BTC-CNY", 5));
    position = ledger.get_position(1, "BTC-CNY");
    CHECK(position.available == 5);
    CHECK(position.frozen == 5);

    CHECK(ledger.release_position(1, "BTC-CNY", 2));
    position = ledger.get_position(1, "BTC-CNY");
    CHECK(position.available == 7);
    CHECK(position.frozen == 3);

    CHECK(!ledger.freeze_position(1, "BTC-CNY", 8));
    CHECK(!ledger.release_position(1, "BTC-CNY", 4));

    position = ledger.get_position(1, "BTC-CNY");
    CHECK(position.available == 7);
    CHECK(position.frozen == 3);
}

static void test_multi_symbol() {
    Ledger ledger;
    CHECK(ledger.create_account(1, 0));

    CHECK(ledger.deposit_position(1, "BTC-CNY", 10));
    CHECK(ledger.deposit_position(1, "ETH-CNY", 5));
    CHECK(ledger.freeze_position(1, "BTC-CNY", 5));

    Position btc = ledger.get_position(1, "BTC-CNY");
    CHECK(btc.available == 5);
    CHECK(btc.frozen == 5);

    Position eth = ledger.get_position(1, "ETH-CNY");
    CHECK(eth.available == 5);
    CHECK(eth.frozen == 0);

    Position missing = ledger.get_position(1, "DOGE-CNY");
    CHECK(missing.available == 0);
    CHECK(missing.frozen == 0);

    Position unknown = ledger.get_position(999, "BTC-CNY");
    CHECK(unknown.available == 0);
    CHECK(unknown.frozen == 0);
}

static void test_invalid_position() {
    Ledger ledger;
    CHECK(ledger.create_account(1, 0));

    CHECK(!ledger.deposit_position(1, "BTC-CNY", 0));
    CHECK(!ledger.deposit_position(1, "BTC-CNY", -1));
    CHECK(!ledger.deposit_position(999, "BTC-CNY", 10));
    CHECK(!ledger.freeze_position(1, "BTC-CNY", 1));
    CHECK(!ledger.release_position(1, "BTC-CNY", 1));
}

static void test_restore_with_frozen_state() {
    Ledger ledger;
    matching::Account restored_acc;
    restored_acc.id = 42;
    restored_acc.cash_available = 80000;
    restored_acc.cash_frozen = 20000;
    ledger.restore_account(restored_acc);
    ledger.restore_position(42, "BTC-CNY", Position{6, 4});

    const auto acc = ledger.get_account(42);
    CHECK(acc.has_value());
    if (acc) {
        CHECK(acc->cash_available == 80000);
        CHECK(acc->cash_frozen == 20000);
    }
    CHECK(ledger.release_cash(42, 20000));
    CHECK(ledger.release_position(42, "BTC-CNY", 4));
    CHECK(ledger.get_position(42, "BTC-CNY").available == 10);
    CHECK(ledger.get_position(42, "BTC-CNY").frozen == 0);
}

int main() {
    test_create_account();
    test_cash();
    test_position();
    test_multi_symbol();
    test_invalid_position();
    test_restore_with_frozen_state();

    if (g_failures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        return 0;
    }

    std::cerr << g_failures << " CHECK(s) failed\n";
    return 1;
}
