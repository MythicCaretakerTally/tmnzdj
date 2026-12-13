// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/types.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace matching {

// trades 表的一行。
// Trade 本身没有 symbol，所以持久化时用这个 DTO。
struct TradeRecord {
    Trade trade;
    std::string symbol;
};

class TradeRepository {
public:
    virtual ~TradeRepository() = default;

    virtual bool insert_trade(const TradeRecord& record) = 0;

    virtual std::optional<TradeRecord> get_trade(
        std::uint64_t trade_id) const = 0;

    virtual std::vector<TradeRecord> list_trades_by_order(
        std::uint64_t order_id) const = 0;

    virtual std::vector<TradeRecord> list_trades_by_account(
        std::uint64_t account_id) const = 0;

    virtual std::vector<TradeRecord> list_trades_by_symbol(
        const std::string& symbol) const = 0;
};

} // namespace matching
