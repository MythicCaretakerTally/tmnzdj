// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/db/MysqlConnection.h"
#include "matching/repository/OrderRepository.h"

namespace matching {

class MysqlOrderRepository : public OrderRepository {
public:
    explicit MysqlOrderRepository(MysqlConnection& conn);

    bool insert_order(const OrderRecord& record) override;

    std::optional<OrderRecord> get_order(
        std::uint64_t order_id) const override;

    bool update_order(const OrderRecord& record) override;

    std::vector<OrderRecord> list_active_orders(
        const std::string& symbol) const override;
    
        //返回该品种下一个可用sequance的接口
    std::uint64_t next_sequence(const std::string& symbol) const;

    // 启动恢复品种时调用：加载该品种所有状态（含 New/PartiallyFilled/Filled/Cancelled）的历史订单，
    // 用于重建内存全局 order_id 与 (account_id, client_order_id) 唯一约束集合。
    std::vector<OrderRecord> list_orders_by_symbol(
        const std::string& symbol) const;

    // D-010 重启多品种自动发现：联合查询 orders 与 positions 表中出现过的全部去重品种名
    std::vector<std::string> list_distinct_symbols() const;
private:
    MysqlConnection& conn_;//不拥有连接 只持有一个引用 Repository不应该负责连接的生命周期 他只是借这个连接执行SQL
};

} // namespace matching
