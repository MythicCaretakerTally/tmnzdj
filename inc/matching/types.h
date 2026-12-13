// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#pragma once

#include <cstdint>
#include <iostream>

namespace matching{
    enum class Side{
        Buy,
        Sell
    };//操作 买和卖

    enum class OrderStatus{
        New,
        PartiallyFilled,
        Filled,
        Cancelled,
        Rejected
    };//订单状态 新订单 部分完成订单 完成订单 取消 拒绝

    //订单
    struct Order{
        std::uint64_t id{0};
        std::uint64_t account_id{0};
        Side side{Side::Buy};
        std::int64_t price_cents{0};
        std::int64_t quantity{0};
        std::int64_t filled{0};
        OrderStatus status{OrderStatus::New};
        std::uint64_t sequence{0};//sequence 是订单在同一个品种里的排队序号

        std::int64_t remaining() const{return quantity - filled;}//计算剩余部分
        
        bool is_active()const{
            return status == OrderStatus::New || status == OrderStatus::PartiallyFilled;
        }
    };

    //交易
    struct Trade{
        std::uint64_t id{0};//订单id
        std::uint64_t buy_order_id{0};
        std::uint64_t sell_order_id{0};//购买与出售的物品id
        std::uint64_t buyer_account_id{0};//买东西的人的账户id
        std::uint64_t seller_account_id{0};//卖东西的人的账户id
        std::int64_t price_cents{0};//本单成交的金额
        std::int64_t quantity{0};//本单成交的数量
    };

}//namespace matching