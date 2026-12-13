// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/types.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace matching {

// orders 表的一行。
// Order 本身没有 symbol/client_order_id，所以持久化时用这个 DTO。
struct OrderRecord {
    Order order;
    std::string symbol;
    std::string client_order_id;
};

class OrderRepository {
public:
    virtual ~OrderRepository() = default;

    virtual bool insert_order(const OrderRecord& record) = 0;

    virtual std::optional<OrderRecord> get_order(
        std::uint64_t order_id) const = 0;

    // 只更新 filled/status；订单的 id、account、symbol、价格、数量不可变。
    virtual bool update_order(const OrderRecord& record) = 0;

    // 重启重建 OrderBook 用。
    virtual std::vector<OrderRecord> list_active_orders(
        const std::string& symbol) const = 0;
};

} // namespace matching
