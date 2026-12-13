#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>

namespace matching {

struct Account {
    std::uint64_t id{0};
    std::int64_t cash_available{0};
    std::int64_t cash_frozen{0};
};

struct Position {
    std::int64_t available{0};
    std::int64_t frozen{0};
};

struct PositionKey {
    std::uint64_t account_id{0};
    std::string symbol;

    bool operator==(const PositionKey& other) const noexcept {
        return account_id == other.account_id &&
               symbol == other.symbol;
    }
};

struct PositionKeyHash {
    std::size_t operator()(const PositionKey& key) const noexcept {
        const std::size_t h1 =
            std::hash<std::uint64_t>{}(key.account_id);
        const std::size_t h2 =
            std::hash<std::string>{}(key.symbol);

        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL
                     + (h1 << 6) + (h1 >> 2));
    }
};

// Ledger 是账本接口。
// 当前 Ledger.cpp 里是内存实现；
// MysqlLedger 继承 Ledger 并覆盖这些虚函数。
class Ledger {
public:
    virtual ~Ledger() = default;

    virtual bool create_account(std::uint64_t account_id,
                                std::int64_t initial_cash);

    virtual bool deposit_cash(std::uint64_t account_id,
                              std::int64_t amount);

    virtual bool freeze_cash(std::uint64_t account_id,
                             std::int64_t amount);

    virtual bool release_cash(std::uint64_t account_id,
                              std::int64_t amount);

    virtual bool deposit_position(std::uint64_t account_id,
                                  const std::string& symbol,
                                  std::int64_t quantity);

    virtual bool freeze_position(std::uint64_t account_id,
                                 const std::string& symbol,
                                 std::int64_t quantity);

    virtual bool release_position(std::uint64_t account_id,
                                  const std::string& symbol,
                                  std::int64_t quantity);

    // 不存在时返回 {0, 0}，不会插入新记录。
    virtual Position get_position(std::uint64_t account_id,
                                  const std::string& symbol) const;

    virtual std::optional<Account> get_account(
        std::uint64_t account_id) const;

    // 成交结算：买方冻结资金 -> 实付货款，价差退回可用；
    // 卖方冻结持仓 -> 过户给买方，卖方收到货款。
    virtual bool settle_trade(std::uint64_t buyer_account_id,
                              std::uint64_t seller_account_id,
                              const std::string& symbol,
                              std::int64_t trade_price_cents,
                              std::int64_t buy_limit_price_cents,
                              std::int64_t quantity);

    // 启动恢复专用：将数据库中的账户快照（含 cash_available 与 cash_frozen）原样载入内存账本。
    // 项目意义：区别于 create_account（强制将 frozen 置 0），重启时活跃挂单对应的冻结资金必须一并恢复。
    void restore_account(const Account& account);

    // 启动恢复专用：将数据库中的持仓快照（含 available 与 frozen）原样载入内存账本。
    void restore_position(std::uint64_t account_id,
                          const std::string& symbol,
                          const Position& position);

private:
    std::unordered_map<std::uint64_t, Account> accounts_;
    std::unordered_map<PositionKey, Position, PositionKeyHash> positions_;
};

} // namespace matching