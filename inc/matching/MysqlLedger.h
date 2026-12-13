// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/Ledger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/repository/MysqlAccountRepository.h"
#include "matching/repository/MysqlPositionRepository.h"

#include <set>

namespace matching{
    //MYSQL版账本 不自己开事务 用MysqlTransaction来实现 Ledger是账本 负责资金和持仓变动 OrderBook 进行撮合
    class MysqlLedger : public Ledger{
        public:
             explicit MysqlLedger(MysqlConnection& conn);

        bool create_account(std::uint64_t account_id,
                            std::int64_t initial_cash) override;

        bool deposit_cash(std::uint64_t account_id,
                        std::int64_t amount) override;

        bool freeze_cash(std::uint64_t account_id,
                        std::int64_t amount) override;

        bool release_cash(std::uint64_t account_id,
                        std::int64_t amount) override;

        bool deposit_position(std::uint64_t account_id,
                            const std::string& symbol,
                            std::int64_t quantity) override;

        bool freeze_position(std::uint64_t account_id,
                            const std::string& symbol,
                            std::int64_t quantity) override;

        bool release_position(std::uint64_t account_id,
                            const std::string& symbol,
                            std::int64_t quantity) override;

        Position get_position(std::uint64_t account_id,
                            const std::string& symbol) const override;

        std::optional<Account> get_account(
            std::uint64_t account_id) const override;

        // 按 std::set 天然从小到大的顺序依次对涉及的账户加数据库行级排他锁（必须在事务内调用）
        bool lock_accounts(const std::set<std::uint64_t>& account_ids);

        bool settle_trade(std::uint64_t buyer_account_id,
                        std::uint64_t seller_account_id,
                        const std::string& symbol,
                        std::int64_t trade_price_cents,
                        std::int64_t buy_limit_price_cents,
                        std::int64_t quantity) override;

        private:
            MysqlAccountRepository accounts_;
            MysqlPositionRepository positions_;
    };
}