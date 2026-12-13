// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/types.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <map>
#include <unordered_map>
#include <string>
#include <vector>
#include <optional>
namespace matching{
    // 项目意义：记录预演撮合中某一笔盘口旧挂单（Maker）被吃掉后的状态变化。
    // 既用于事务内 UPDATE orders 表，也用于 commit 成功后同步更新内存 orders_ 与价格队列。
    struct RestingOrderUpdate{
        Order updated_order;          // 累加 filled 并更新 status 后的挂单快照
        bool remove_from_book{false}; // 为 true 表示该挂单已完全成交（remaining == 0），需从买卖盘队列摘除
    };

    // 项目意义：限价单“只读预演撮合”的完整结果包（两阶段提交的第一阶段产物）。
    // 让上层服务先拿到落库所需的全部订单/成交变更去完成 MySQL 事务，确认 commit 成功后再真正改动内存 OrderBook，
    // 从而保证数据库回滚时内存盘口零污染。
    struct MatchPlan{
        bool rejected{false};                            // 订单参数非法或订单 ID 已存在时为 true
        Order incoming_order;                            // 新进入订单在撮合后的最终状态（含分配的 sequence、filled、status）
        std::vector<Trade> trades;                       // 本次撮合产出的全部成交明细
        std::vector<RestingOrderUpdate> resting_updates; // 本次被撮合修改到的所有盘口旧挂单
        std::uint64_t next_sequence_after{1};            // 计划生效后 OrderBook 应推进到的下一个排队序号
        std::uint64_t next_trade_id_after{1};            // 计划生效后 OrderBook 应推进到的下一个成交 ID
    };

    class OrderBook{
        public:
            // shared_next_trade_id：
            // - 单品种独立使用时保持默认 nullptr，使用 OrderBook 自己的 next_trade_id_；
            // - 在 MatchingEngine 多品种模式下传入引擎级全局原子计数器，保证跨品种生成的 trade_id 全局唯一不撞主键。
            explicit OrderBook(
                std::string symbol,
                std::atomic<std::uint64_t>* shared_next_trade_id = nullptr);
            bool add_order(const Order& order);
            //重启回复：只接受活跃订单，不进行撮合
            bool restore_order(const Order& order);

            void set_next_sequence(std::uint64_t next);
            void set_next_trade_id(std::uint64_t next);

            std::uint64_t next_sequence()const {return next_sequence_;}
            std::uint64_t next_trade_id()const;
            
            // 第一阶段（只读预演）：计算这笔限价单会如何成交，完全不修改当前 OrderBook 内存状态（const 保证）
            MatchPlan plan_limit_order(const Order& incoming) const;
            // 第二阶段（提交生效）：在数据库事务 commit 成功后调用，将预演计划真正写入内存 OrderBook
            bool apply_match_plan(const MatchPlan& plan);

            std::vector<Trade> add_limit_order(Order& order);//提交一笔限价单，让订单簿处理它（纯内存一步到位封装）
            bool cancel_order(std::uint64_t order_id,Order& out);//按照id撤单
            const Order* find_order(std::uint64_t order_id) const;//按照id找单
            std::optional<std::int64_t>best_bid()const;//查最高买价。 这里的optional表示可能有值 如果没有挂单的时候就是空
            std::optional<std::int64_t>best_ask()const;//查最低卖价
            std::size_t active_order_count()const noexcept { return queue_iters_.size(); }//D-014/P-007：借助活跃挂单索引 O(1) 查询目前挂着几笔订单
            //跟const证明这是一个只读接口
            const std::string& symbol() const{return symbol_;}

        private:
            // D-014（解决 P-004）：同价位队列采用双向链表 std::list，删除任意中间节点不会使其他挂单迭代器失效
            using OrderQueue = std::list<std::uint64_t>;
            using BidLevels = std::map<std::int64_t,OrderQueue,std::greater<std::int64_t>>;
            using AskLevels = std::map<std::int64_t,OrderQueue,std::less<std::int64_t>>;//key的类型 要排列的列表 排列规则
            //bid 出价 就是买单 ask 请求 就是请求卖 就是卖单 using就是给这个数据类型起别名
            void enqueue_order(OrderQueue& queue, std::uint64_t order_id);//统一挂单入队入口：压入链表队尾并在 queue_iters_ 登记节点迭代器
            void remove_from_bids(std::int64_t price,std::uint64_t order_id);
            void remove_from_asks(std::int64_t price,std::uint64_t order_id);
            //从买卖单中删除某个id的商单
            std::string symbol_;//symbol 是交易品种的代码，用来标记这本订单簿管的是哪个品种
            BidLevels bids_;//bids 买单价格挡 利用排序让begin是最高买价
            AskLevels asks_;//asks 卖单价格挡 让begin是最低卖价
            //买东西的看asks 卖东西的看bids
            std::unordered_map<std::uint64_t,Order>orders_;//用哈希表储存所有订单 哈希查询比较快 订单id
            std::unordered_map<std::uint64_t,OrderQueue::iterator> queue_iters_;//D-014 O(1) 撤单索引：order_id -> 双向链表节点迭代器
            std::uint64_t next_trade_id_{1};//单品种模式下的下一笔trade的订单id
            std::uint64_t next_sequence_{1};//下一个排序序号
            std::atomic<std::uint64_t>* shared_next_trade_id_{nullptr};//多品种共享的全局trade_id发号器（非空时优先使用）
    };
}
