// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#include "matching/OrderBook.h"

#include <algorithm>
#include <iterator>
#include <utility>
//一个只负责存订单的订单簿
namespace matching{
    OrderBook::OrderBook(
        std::string symbol,
        std::atomic<std::uint64_t>* shared_next_trade_id)
        : symbol_(std::move(symbol)),
          shared_next_trade_id_(shared_next_trade_id) {}//挂一下买卖单

    void OrderBook::enqueue_order(OrderQueue& queue, std::uint64_t order_id) {
        queue.push_back(order_id);
        // std::prev(queue.end()) 指向刚刚 push_back 进双向链表队尾的节点，记录其固定地址迭代器以支撑 O(1) 撤单
        queue_iters_[order_id] = std::prev(queue.end());
    }

        bool OrderBook::add_order(const Order& order){
            if(order.id==0){
                return false;
            }
            if(order.account_id==0){
                return false;
            }
            if(order.price_cents<=0||order.quantity<=0){
                return false;
            }
            if(order.filled<0||order.filled>=order.quantity){
                return false;
            }
            if(orders_.count(order.id)!=0){
                return false;
            }
            Order stored = order;
            if(stored.sequence ==0){
                stored.sequence = next_sequence_++;
            }
            stored.status = stored.filled==0 ? OrderStatus::New : OrderStatus::PartiallyFilled;//状态更新
            orders_[stored.id]=stored;
            if(stored.side==Side::Buy){
                enqueue_order(bids_[stored.price_cents], stored.id);
            }else{
                enqueue_order(asks_[stored.price_cents], stored.id);
            }//根据他的买/卖状态插入 价格作为key 因为要排序 拿id作为值并同步登记迭代器索引
            return true;
        }

    bool OrderBook::restore_order(const Order& order){
        if(order.sequence ==0){
            return false;
        }
        if(!order.is_active()||order.remaining()<=0){
            return false;
        }
        return add_order(order);
    }

    void OrderBook::set_next_sequence(std::uint64_t next){
        if(next>next_sequence_){
            next_sequence_ = next;
        }
    }

    // 项目意义：重启恢复或计划生效时推进 trade_id。
    // 若挂载了多品种全局发号器，保证只往大值推进（防止慢线程把全局计数覆盖回小值）。
    void OrderBook::set_next_trade_id(std::uint64_t next){
        if(next>next_trade_id_){
            next_trade_id_ = next;
        }
        if(shared_next_trade_id_ != nullptr){
            std::uint64_t cur = shared_next_trade_id_->load();
            while(cur < next){
                if(shared_next_trade_id_->compare_exchange_weak(cur, next)){
                    break;
                }
            }
        }
    }

    std::uint64_t OrderBook::next_trade_id() const {
        if (shared_next_trade_id_ != nullptr) {
            return shared_next_trade_id_->load();
        }
        return next_trade_id_;
    }

    // 项目意义：在真正落库和修改内存之前，用 const 只读遍历推演整笔限价单的撮合过程。
    // 即使后续 MySQL 事务因资金不足、client_order_id 冲突或断连而回滚，内存盘口也不会留下任何脏状态。
    MatchPlan OrderBook::plan_limit_order(const Order& incoming) const {
        MatchPlan plan;
        plan.incoming_order = incoming;
        plan.next_sequence_after = next_sequence_;
        plan.next_trade_id_after = next_trade_id();

        if (incoming.id == 0 || incoming.account_id == 0 ||
            incoming.price_cents <= 0 || incoming.quantity <= 0 ||
            incoming.filled != 0 || orders_.count(incoming.id) != 0) {
            plan.rejected = true;
            plan.incoming_order.status = OrderStatus::Rejected;
            return plan;
        }

        Order order = incoming;
        std::uint64_t local_next_seq = next_sequence_;
        std::uint64_t local_next_trade_id = next_trade_id_;

        if (order.sequence == 0) {
            order.sequence = local_next_seq++;
        }
        order.status = OrderStatus::New;

        if (order.side == Side::Buy) {
            for (auto level_it = asks_.begin();
                 level_it != asks_.end() && order.remaining() > 0;
                 ++level_it) {
                if (level_it->first > order.price_cents) {
                    break;
                }
                const auto& queue = level_it->second;
                for (const std::uint64_t resting_id : queue) {
                    if (order.remaining() <= 0) {
                        break;
                    }
                    auto resting_it = orders_.find(resting_id);
                    if (resting_it == orders_.end()) {
                        continue;
                    }
                    // 拷贝一份局部挂单做推演，绝不原地修改 orders_ 里的真实挂单
                    Order resting = resting_it->second;
                    if (!resting.is_active() || resting.remaining() <= 0) {
                        continue;
                    }
                    // 防止自成交：撞到同账户挂单时，旧挂单不动，新单剩余量取消
                    if (resting.account_id == order.account_id) {
                        order.status = OrderStatus::Cancelled;
                        break;
                    }

                    const std::int64_t qty =
                        std::min(order.remaining(), resting.remaining());
                    Trade trade;
                    trade.id = local_next_trade_id++;
                    trade.buy_order_id = order.id;
                    trade.sell_order_id = resting.id;
                    trade.buyer_account_id = order.account_id;
                    trade.seller_account_id = resting.account_id;
                    trade.price_cents = resting.price_cents;
                    trade.quantity = qty;
                    plan.trades.push_back(trade);

                    order.filled += qty;
                    resting.filled += qty;

                    order.status = order.remaining() == 0
                                       ? OrderStatus::Filled
                                       : OrderStatus::PartiallyFilled;
                    resting.status = resting.remaining() == 0
                                         ? OrderStatus::Filled
                                         : OrderStatus::PartiallyFilled;

                    RestingOrderUpdate update;
                    update.updated_order = resting;
                    update.remove_from_book = (resting.remaining() == 0);
                    plan.resting_updates.push_back(update);
                }
                if (order.status == OrderStatus::Cancelled) {
                    break;
                }
            }
        } else {
            for (auto level_it = bids_.begin();
                 level_it != bids_.end() && order.remaining() > 0;
                 ++level_it) {
                if (level_it->first < order.price_cents) {
                    break;
                }
                const auto& queue = level_it->second;
                for (const std::uint64_t resting_id : queue) {
                    if (order.remaining() <= 0) {
                        break;
                    }
                    auto resting_it = orders_.find(resting_id);
                    if (resting_it == orders_.end()) {
                        continue;
                    }
                    Order resting = resting_it->second;
                    if (!resting.is_active() || resting.remaining() <= 0) {
                        continue;
                    }
                    if (resting.account_id == order.account_id) {
                        order.status = OrderStatus::Cancelled;
                        break;
                    }

                    const std::int64_t qty =
                        std::min(order.remaining(), resting.remaining());
                    Trade trade;
                    trade.id = local_next_trade_id++;
                    trade.buy_order_id = resting.id;
                    trade.sell_order_id = order.id;
                    trade.buyer_account_id = resting.account_id;
                    trade.seller_account_id = order.account_id;
                    trade.price_cents = resting.price_cents;
                    trade.quantity = qty;
                    plan.trades.push_back(trade);

                    order.filled += qty;
                    resting.filled += qty;

                    order.status = order.remaining() == 0
                                       ? OrderStatus::Filled
                                       : OrderStatus::PartiallyFilled;
                    resting.status = resting.remaining() == 0
                                         ? OrderStatus::Filled
                                         : OrderStatus::PartiallyFilled;

                    RestingOrderUpdate update;
                    update.updated_order = resting;
                    update.remove_from_book = (resting.remaining() == 0);
                    plan.resting_updates.push_back(update);
                }
                if (order.status == OrderStatus::Cancelled) {
                    break;
                }
            }
        }

        if (order.status != OrderStatus::Cancelled) {
            if (order.remaining() == 0) {
                order.status = OrderStatus::Filled;
            } else {
                order.status = order.filled == 0
                                   ? OrderStatus::New
                                   : OrderStatus::PartiallyFilled;
            }
        }

        // 多品种共享模式下：一次性原子申请 plan.trades.size() 个全局唯一 trade_id，
        // 避免 BTC 和 ETH 两个线程同时预演时拿到相同的 trade_id 撞上数据库主键。
        if (shared_next_trade_id_ != nullptr) {
            if (!plan.trades.empty()) {
                const std::uint64_t first_id =
                    shared_next_trade_id_->fetch_add(plan.trades.size());
                for (std::size_t i = 0; i < plan.trades.size(); ++i) {
                    plan.trades[i].id = first_id + i;
                }
                local_next_trade_id = first_id + plan.trades.size();
            } else {
                local_next_trade_id = shared_next_trade_id_->load();
            }
        }

        plan.incoming_order = order;
        plan.next_sequence_after = local_next_seq;
        plan.next_trade_id_after = local_next_trade_id;
        return plan;
    }

    // 项目意义：当数据库事务已经 commit 成功后，将预演好的变更一次性落地到内存盘口。
    bool OrderBook::apply_match_plan(const MatchPlan& plan) {
        if (plan.rejected) {
            return false;
        }
        const Order& incoming = plan.incoming_order;
        if (incoming.id == 0 || orders_.count(incoming.id) != 0) {
            return false;
        }

        set_next_sequence(plan.next_sequence_after);
        set_next_trade_id(plan.next_trade_id_after);

        // 1. 更新所有被吃掉的旧挂单，完全成交的从对应价格档队列移除
        for (const RestingOrderUpdate& item : plan.resting_updates) {
            const Order& updated = item.updated_order;
            orders_[updated.id] = updated;
            if (item.remove_from_book) {
                if (updated.side == Side::Buy) {
                    remove_from_bids(updated.price_cents, updated.id);
                } else {
                    remove_from_asks(updated.price_cents, updated.id);
                }
            }
        }

        // 2. 记录新订单；若仍有未成交的活跃剩余量（New / PartiallyFilled），挂入盘口排队并登记迭代器索引
        orders_[incoming.id] = incoming;
        if (incoming.is_active() && incoming.remaining() > 0) {
            if (incoming.side == Side::Buy) {
                enqueue_order(bids_[incoming.price_cents], incoming.id);
            } else {
                enqueue_order(asks_[incoming.price_cents], incoming.id);
            }
        }
        return true;
    }

    // 纯内存一步到位撮合接口：直接组合“只读预演 + 立即生效”，避免维护两套重复撮合逻辑
    std::vector<Trade> OrderBook::add_limit_order(Order& order) {
        const MatchPlan plan = plan_limit_order(order);
        order = plan.incoming_order;
        if (plan.rejected) {
            return {};
        }
        apply_match_plan(plan);
        return plan.trades;
    }
    
        //现在没接入mysql  那我们在撤单的时候就先不从orders里删除原来的数据 等后面再优化
    bool OrderBook::cancel_order(std::uint64_t order_id,Order& out){//撤单 逻辑是先找 然后检测用不用删 然后删
        auto it = orders_.find(order_id);
        if(it==orders_.end()){
            return false;
        }//out是调用方传进来接受结果的订单 俩次out=order对应俩次结果
        //这里用out是为了顺路拿到订单详情 
        Order& order = it->second;
        out = order;
        if(!order.is_active()||order.remaining()<=0){
            return false;
        }
        
        if(order.side==Side::Buy){//清理挂单
            remove_from_bids(order.price_cents,order_id);
        }else{
            remove_from_asks(order.price_cents,order_id);
        }
        order.status = OrderStatus::Cancelled;//更新一下目前订单的逻辑
        out = order;
        return true;
    }

    const Order* OrderBook::find_order(std::uint64_t order_id)const{
        auto it = orders_.find(order_id);
        return it==orders_.end() ? nullptr : &it->second;
    }

    std::optional<std::int64_t>OrderBook::best_bid()const{
        if(bids_.empty()){
            return std::nullopt;//optional类型的空
        }
        return bids_.begin()->first;//返回最高买价
    }

    std::optional<std::int64_t>OrderBook::best_ask()const{
        if(asks_.empty()){
            return std::nullopt;
        }
        return asks_.begin()->first;//返回最低卖价
    }

    // D-014 O(1) 摘除：先从 queue_iters_ 哈希表 O(1) 取出双向链表节点迭代器，直接 erase 摘除节点，彻底告别 for 循环线性扫描
    void OrderBook::remove_from_bids(std::int64_t price,std::uint64_t order_id){
        auto idx_it = queue_iters_.find(order_id);
        if(idx_it == queue_iters_.end()){
            return;
        }
        auto level_it = bids_.find(price);
        if(level_it != bids_.end()){
            level_it->second.erase(idx_it->second);
            if(level_it->second.empty()){
                bids_.erase(level_it);
            }
        }
        queue_iters_.erase(idx_it);
    }

    void OrderBook::remove_from_asks(std::int64_t price,std::uint64_t order_id){
        auto idx_it = queue_iters_.find(order_id);
        if(idx_it == queue_iters_.end()){
            return;
        }
        auto level_it = asks_.find(price);
        if(level_it != asks_.end()){
            level_it->second.erase(idx_it->second);
            if(level_it->second.empty()){
                asks_.erase(level_it);
            }
        }
        queue_iters_.erase(idx_it);
    }

    
}
