#pragma once

#include "matching/Ledger.h"
#include "matching/OrderBook.h"

#include <cstdint>
#include <vector>

namespace matching{
    enum class TradingError{
        None,
        InvalidOrder,
        AccountNotFound,
        InsufficientCash,
        InsufficientPosition,
        DuplicateOrder,
        OrderNotFound,
        OrderNotActive,
        SettlementFailed,
        RequestPending,
        RequestConflict
    };

    struct SubmitResult{
        TradingError error{TradingError::None};
        Order order;
        std::vector<Trade> trades;

        bool ok() const noexcept{
            return error == TradingError::None;
        }
    };

    struct CancelResult{
        TradingError error{TradingError::None};
        Order order;

        bool ok() const noexcept{
            return error == TradingError::None;
        }
    };

    // 交易服务：把“账户/持仓冻结”和“订单簿撮合”组合起来。
    // 买单：冻结 cash -> 成交结算 -> 剩余继续冻结 / 撤单释放
    // 卖单：冻结 position -> 成交结算 -> 剩余继续冻结 / 撤单释放
    class TradingService{
        public:
            TradingService(OrderBook & orderbook,Ledger & ledger);

            SubmitResult submit_limit_order(Order order);
            CancelResult cancel_order(std::uint64_t order_id);

        private:
            bool release_freeze(const Order&order,std::int64_t quantity);

            OrderBook& book_;
            Ledger& ledger_;
    };

}