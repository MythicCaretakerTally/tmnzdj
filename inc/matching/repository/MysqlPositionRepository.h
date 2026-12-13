// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/db/MysqlConnection.h"
#include "matching/repository/PositionRepository.h"

#include <vector>

namespace matching{
    // 携带账户与品种维度的完整持仓记录，用于启动全表热加载与异步批量快照传递
    struct PositionRecord {
        std::uint64_t account_id{0};
        std::string symbol;
        Position position;
    };

    class MysqlPositionRepository : public PositionRepository{
        public:
            explicit MysqlPositionRepository(MysqlConnection& conn);

            std::optional<Position>get_position(std::uint64_t account_id,const std::string& symbol) const override;

            bool upsert_position(std::uint64_t account_id,const std::string& symbol,std::int64_t available,std::int64_t frozen)override;

            // 下卖单时调用：原子检查可用持仓充足并转入冻结持仓（available -> frozen）
            bool freeze_position(std::uint64_t account_id,
                                 const std::string& symbol,
                                 std::int64_t quantity);

            // 撤卖单/自成交取消时调用：把未成交的冻结持仓退回卖方可用持仓（frozen -> available，货没卖掉）
            bool release_position(std::uint64_t account_id,
                                  const std::string& symbol,
                                  std::int64_t quantity);

            // 买方成交得货 / 持仓充值时调用：若首次持有该品种则插入新行，若已有持仓则在原 available 上原地累加。
            // 区别于 upsert_position（覆盖写），并发下不会冲掉其他事务刚增加的持仓。
            bool add_available_position(std::uint64_t account_id,
                                        const std::string& symbol,
                                        std::int64_t quantity);

            // 卖方成交交货时调用：直接从卖方 frozen 中核销已卖出的持仓数量（区别于撤单的 release_position，不会加回 available）。
            bool consume_frozen_position(std::uint64_t account_id,
                                         const std::string& symbol,
                                         std::int64_t quantity);

            // 启动热加载调用：读取 positions 表全部持仓记录，用于预热内存账本。
            std::vector<PositionRecord> list_positions() const;

        private:
            MysqlConnection& conn_;
    };
}