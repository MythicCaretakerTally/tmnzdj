// free signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/db/MysqlConnection.h"
#include "matching/repository/AccountRepository.h"

#include <cstdint>
#include <optional>
#include <vector>
//MysqlAccountRepository作为适配器 来实现AccountRepository这个接口的业务逻辑    
namespace matching{
    class MysqlAccountRepository : public AccountRepository{
        public:
            explicit MysqlAccountRepository(MysqlConnection& conn);

            bool create_account(std::uint64_t account_id,std::int64_t initial_cash)override;

            std::optional<Account>get_account(std::uint64_t account_id) const override;

            bool update_cash(std::uint64_t account_id,std::int64_t cash_available,std::int64_t cash_frozen)override;

    // 下买单时调用：原子检查可用余额充足并转入冻结余额（cash_available -> cash_frozen）
    bool freeze_cash(std::uint64_t account_id,
                     std::int64_t amount);

    // 撤买单/自成交取消时调用：把未成交部分的冻结资金原子退回可用余额（cash_frozen -> cash_available）
    bool release_cash(std::uint64_t account_id,
                      std::int64_t amount);

    // 卖方成交收款 / 账户充值时调用：在数据库内对 cash_available 做原地原子累加，
    // 避免多品种并发结算同一账户时“先读后覆盖写”造成丢失更新。
    bool add_cash(std::uint64_t account_id,
                  std::int64_t amount);

    // 买方成交结算时调用：单条 SQL 原子完成两件事：
    // 1. 从 cash_frozen 核销当初按买单限价冻结的资金（reserved_cash）
    // 2. 将买单限价高于实际成交价省下的差价（price_improvement）退回 cash_available
    bool settle_buyer_cash(std::uint64_t account_id,
                           std::int64_t reserved_cash,
                           std::int64_t price_improvement);

    // 跨品种撮合事务开启后、冻结前调用：用 SELECT ... FOR UPDATE 提前锁定指定账户行，
    // 配合外层按 account_id 升序调用，彻底消除多品种交叉成交时的 AB-BA 行锁死锁。
    bool lock_account(std::uint64_t account_id);

    // 启动热加载调用：读取 accounts 表全部账户（含可用与冻结资金），用于预热内存账本。
    std::vector<Account> list_accounts() const;

    // 后台批量落库调用：按账户最终快照幂等写入（不存在则插入，已存在则覆盖最新可用与冻结余额）。
    bool upsert_account(std::uint64_t account_id,
                        std::int64_t cash_available,
                        std::int64_t cash_frozen);
        private:
            MysqlConnection& conn_;
    };
}