// free signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/TradingService.h"

namespace matching{
    namespace{
        bool is_valid_order(const Order& order){
            return order.id != 0 &&
            order.account_id != 0 &&
            order.price_cents > 0 &&
            order.quantity > 0 &&
            order.filled == 0;
        }
    }

    TradingService::TradingService(OrderBook& book,Ledger& ledger):book_(book),ledger_(ledger){}
    
    //解冻
    bool TradingService::release_freeze(const Order& order,std::int64_t quantity){
        if(quantity<=0){
            return true;
        }

        if(order.side==Side::Buy){
            return ledger_.release_cash(order.account_id,order.price_cents * quantity);
        }

        return ledger_.release_position(order.account_id,book_.symbol(),quantity);
    }

    SubmitResult TradingService::submit_limit_order(Order order){
        SubmitResult result;
        result.order = order;
        if(!is_valid_order(order)){
            result.error = TradingError::InvalidOrder;
            return result;
        }
        
        if(book_.find_order(order.id)!=nullptr){//订单id已经存在 报错
            result.error = TradingError::DuplicateOrder;
            return result;
        }

        if(!ledger_.get_account(order.account_id).has_value()){//找不到下单账户
            result.error = TradingError::AccountNotFound;
            return result;
        }

        
        //先检查账单账户 在进行资金冻结

        if(order.side == Side::Buy){
            const std::int64_t amount = order.price_cents * order.quantity;
            if(!ledger_.freeze_cash(order.account_id,amount)){
                result.error = TradingError::InsufficientCash;
                return result;
            }
        }else{
            if(!ledger_.freeze_position(order.account_id,book_.symbol(),order.quantity)){
                result.error = TradingError::InsufficientPosition;
                return result;
            }
        }

        result.trades = book_.add_limit_order(order);//让订单簿撮合并记录结果

        if(order.status==OrderStatus::Rejected){//如果被订单簿拒绝了，那么就把冻结的部分原路退回
            if(!release_freeze(order,order.remaining())){
                result.error = TradingError::SettlementFailed;
                result.order = order;
                return result;
            }
            result.error = TradingError::InvalidOrder;
            result.order = order;
            return result;
        }

        //拿着每一条成交记录去结算
        for(const Trade& trade : result.trades){
            const Order* buy_order = book_.find_order(trade.buy_order_id);
            if (buy_order == nullptr) {
                result.error = TradingError::SettlementFailed;
                result.order = order;
                return result;
            }

            if (!ledger_.settle_trade(
                    trade.buyer_account_id,
                    trade.seller_account_id,
                    book_.symbol(),
                    trade.price_cents,
                    buy_order->price_cents,
                    trade.quantity)) {
                result.error = TradingError::SettlementFailed;
                result.order = order;
                return result;
            }
        }

        if (order.status == OrderStatus::Cancelled) {
            // 自成交被取消：新单没有成交，剩余冻结全部退回。
            if (!release_freeze(order, order.remaining())) {
                result.error = TradingError::SettlementFailed;
                result.order = order;
                return result;
            }
        }
        result.order = order;
        return result;
    }

        //取消订单
    CancelResult TradingService::cancel_order(std::uint64_t order_id){
        CancelResult result;

        Order cancelled;

        if(!book_.cancel_order(order_id,cancelled)){
             result.error = book_.find_order(order_id) != nullptr
                           ? TradingError::OrderNotActive
                           : TradingError::OrderNotFound;
            result.order = cancelled;
            return result;
        }
        if (!release_freeze(cancelled, cancelled.remaining())) {
            result.error = TradingError::SettlementFailed;
            result.order = cancelled;
            return result;
        }

         result.order = cancelled;
        return result;
    }

}