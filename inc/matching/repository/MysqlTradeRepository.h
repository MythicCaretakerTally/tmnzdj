// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/db/MysqlConnection.h"
#include "matching/repository/TradeRepository.h"

namespace matching {

class MysqlTradeRepository : public TradeRepository {
public:
    explicit MysqlTradeRepository(MysqlConnection& conn);

    bool insert_trade(const TradeRecord& record) override;

    std::optional<TradeRecord> get_trade(
        std::uint64_t trade_id) const override;

    std::vector<TradeRecord> list_trades_by_order(
        std::uint64_t order_id) const override;

    std::vector<TradeRecord> list_trades_by_account(
        std::uint64_t account_id) const override;

    std::vector<TradeRecord> list_trades_by_symbol(
        const std::string& symbol) const override;

    std::uint64_t next_trade_id() const;

private:
    MysqlConnection& conn_;
};

} // namespace matching
