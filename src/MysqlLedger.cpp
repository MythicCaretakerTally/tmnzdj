#include "matching/MysqlLedger.h"

#include <limits>

namespace matching {

MysqlLedger::MysqlLedger(MysqlConnection& conn)
    : accounts_(conn), positions_(conn) {}

bool MysqlLedger::create_account(std::uint64_t account_id,
                                 std::int64_t initial_cash) {
    return accounts_.create_account(account_id, initial_cash);
}

// 账户现金充值：直接走数据库原子增量 UPDATE，不再先 SELECT 再覆盖写
bool MysqlLedger::deposit_cash(std::uint64_t account_id,
                               std::int64_t amount) {
    if (account_id == 0 || amount <= 0) {
        return false;
    }
    return accounts_.add_cash(account_id, amount);
}

bool MysqlLedger::freeze_cash(std::uint64_t account_id,
                              std::int64_t amount) {
    if (amount <= 0) {
        return false;
    }
    return accounts_.freeze_cash(account_id, amount);
}

bool MysqlLedger::release_cash(std::uint64_t account_id,
                               std::int64_t amount) {
    if (amount <= 0) {
        return false;
    }
    return accounts_.release_cash(account_id, amount);
}

// 账户持仓充值：走 INSERT ... ON DUPLICATE KEY 原子累加
bool MysqlLedger::deposit_position(std::uint64_t account_id,
                                   const std::string& symbol,
                                   std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }
    return positions_.add_available_position(account_id, symbol, quantity);
}

bool MysqlLedger::freeze_position(std::uint64_t account_id,
                                  const std::string& symbol,
                                  std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }
    return positions_.freeze_position(account_id, symbol, quantity);
}

bool MysqlLedger::release_position(std::uint64_t account_id,
                                   const std::string& symbol,
                                   std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }
    return positions_.release_position(account_id, symbol, quantity);
}

Position MysqlLedger::get_position(std::uint64_t account_id,
                                   const std::string& symbol) const {
    const auto position = positions_.get_position(account_id, symbol);
    return position.value_or(Position{0, 0});
}

std::optional<Account> MysqlLedger::get_account(
    std::uint64_t account_id) const {
    return accounts_.get_account(account_id);
}

// 项目意义：在下单事务冻结任何资产之前，按 account_id 严格升序锁齐买卖双方账户行，
// 从根源上阻断“线程1先锁A再等B、线程2先锁B再等A”的跨品种死锁环路。
bool MysqlLedger::lock_accounts(const std::set<std::uint64_t>& account_ids) {
    for (const std::uint64_t account_id : account_ids) {
        if (!accounts_.lock_account(account_id)) {
            return false;
        }
    }
    return true;
}

// 项目意义：由 MysqlTradingService 在每产生一笔 Trade 后（在 TradingUnitOfWork 事务内）调用，
// 负责把撮合结果真正落实到买卖双方的现金表（accounts）与持仓表（positions）上。
// 并发设计要点：
// 1. 全部采用数据库原地原子加减，杜绝跨品种并发结算同一账户时的“丢失更新”；
// 2. 严格固定加锁顺序：先锁 accounts 表、后锁 positions 表，且表内一律先更新小 account_id、后更新大 account_id，
//    防止两个线程互为买卖方（如 A 买 B 的 BTC，同时 B 买 A 的 ETH）时发生 InnoDB 行锁死锁；
// 3. 若中途任一步返回 false（如冻结余额/持仓不足），由外层 MysqlTransaction 统一回滚。
bool MysqlLedger::settle_trade(std::uint64_t buyer_account_id,
                               std::uint64_t seller_account_id,
                               const std::string& symbol,
                               std::int64_t trade_price_cents,
                               std::int64_t buy_limit_price_cents,
                               std::int64_t quantity) {
    if (buyer_account_id == 0 || seller_account_id == 0 ||
        buyer_account_id == seller_account_id || symbol.empty()) {
        return false;
    }
    if (trade_price_cents <= 0 || buy_limit_price_cents <= 0 ||
        buy_limit_price_cents < trade_price_cents || quantity <= 0) {
        return false;
    }
    // 防止超大价格或数量相乘时发生 int64 溢出
    if (buy_limit_price_cents >
        std::numeric_limits<std::int64_t>::max() / quantity) {
        return false;
    }

    const std::int64_t reserved_cash = buy_limit_price_cents * quantity;
    const std::int64_t trade_amount = trade_price_cents * quantity;
    const std::int64_t price_improvement =
        (buy_limit_price_cents - trade_price_cents) * quantity;

    // 第一阶段：按 account_id 升序更新双方现金（买方扣冻结退差价，卖方加成交款）
    if (buyer_account_id < seller_account_id) {
        if (!accounts_.settle_buyer_cash(
                buyer_account_id, reserved_cash, price_improvement)) {
            return false;
        }
        if (!accounts_.add_cash(seller_account_id, trade_amount)) {
            return false;
        }
    } else {
        if (!accounts_.add_cash(seller_account_id, trade_amount)) {
            return false;
        }
        if (!accounts_.settle_buyer_cash(
                buyer_account_id, reserved_cash, price_improvement)) {
            return false;
        }
    }

    // 第二阶段：按 account_id 升序更新双方持仓（买方加可用持仓，卖方核销冻结持仓）
    if (buyer_account_id < seller_account_id) {
        if (!positions_.add_available_position(
                buyer_account_id, symbol, quantity)) {
            return false;
        }
        if (!positions_.consume_frozen_position(
                seller_account_id, symbol, quantity)) {
            return false;
        }
    } else {
        if (!positions_.consume_frozen_position(
                seller_account_id, symbol, quantity)) {
            return false;
        }
        if (!positions_.add_available_position(
                buyer_account_id, symbol, quantity)) {
            return false;
        }
    }

    return true;
}

} // namespace matching
