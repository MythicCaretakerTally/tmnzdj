// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#include "matching/AsyncDbWriter.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlAccountRepository.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlRequestRepository.h"
#include "matching/repository/MysqlTradeRepository.h"
#include <unordered_map>
#include <utility>

namespace matching{
    AsyncDbWriter::AsyncDbWriter(std::string host,std::string user,std::string password,std::string database,std::size_t batch_size,std::size_t max_queue_size):
        conn_(host,user,password,database),batch_size_(batch_size==0? 1 : batch_size), max_queue_size_(max_queue_size == 0 ? 1024 : max_queue_size),
      ok_(conn_.ok()){
        if(ok_){
            worker_ = std::thread(&AsyncDbWriter::worker_loop,this);
        }
    }
    AsyncDbWriter::~AsyncDbWriter(){
        stop();
    }

    void AsyncDbWriter::enqueue(PersistEvent event){
        std::unique_lock<std::mutex>lock(mutex_);//拿锁入队
        //背压等待：仅当未停机且队列满载时挂起等待，一旦后台取走一批腾出空位立即恢复
        cv_not_full_.wait(lock,[this]{
            return stopping_ || queue_.size()<max_queue_size_;
        });
        if(stopping_){
            if(event.on_committed != nullptr){
                event.on_committed(false);
            }
            return;
        }
        QueuedEvent item;
        item.seq = next_seq_++;
        item.event = std::move(event);
        queue_.push_back(std::move(item));
         // 先解锁再发通知，避免被唤醒的后台线程刚醒来又撞上未释放的 mutex_
        lock.unlock();
        cv_not_empty_.notify_one();
    }

    void AsyncDbWriter::flush(){
        std::unique_lock<std::mutex>lock(mutex_);
        const std::uint64_t target_seq = next_seq_ - 1;
        cv_flushed_.wait(lock,[this,target_seq]{
            return committed_seq_ >=target_seq ||!ok_;
        });
    }

    void AsyncDbWriter::stop(){
        {
            std::lock_guard<std::mutex>lock(mutex_);
            if(stopping_){
                return;
            }
            stopping_ = true;
        }
        cv_not_empty_.notify_all();
        cv_not_full_.notify_all();
        if (worker_.joinable()) {
                worker_.join();
        }
    }


    std::uint64_t AsyncDbWriter::committed_batches() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return committed_batches_;
    }

    std::uint64_t AsyncDbWriter::committed_events() const noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        return committed_seq_;
    }

    // 后台主循环：采用自适应自然攒批（Smart Batching）——队列有数据 0ms 唤醒，忙时借 fsync 耗时自然蓄满批次
    void AsyncDbWriter::worker_loop(){
        std::vector<PersistEvent> batch;
        batch.reserve(batch_size_);

        while(true){
            batch.clear();
            std::uint64_t max_seq_in_batch = 0;//这一批捞出来的单子里，最大的那个排队号
            
            {
                std::unique_lock<std::mutex>lock(mutex_);
                cv_not_empty_.wait(lock,[this]{
                    return stopping_ ||!queue_.empty();
                });  
                //只有在收到停机信号且队列已经排空  才真正退出线程
                if(queue_.empty()&&stopping_){
                    break;
                }

                while(!queue_.empty()&&batch.size()<batch_size_){
                    max_seq_in_batch = queue_.front().seq;
                    batch.push_back(std::move(queue_.front().event));
                    queue_.pop_front();
                }
            }
            cv_not_full_.notify_all();
            //在锁外执行耗时的Mysql批量事务操作，期间前台线程可以毫无阻碍的继续往queue里塞新订单
            if(write_batch(batch)){
                {
                    std::lock_guard<std::mutex>lock(mutex_);
                    committed_seq_ = max_seq_in_batch;
                    ++committed_batches_;
                }
                cv_flushed_.notify_all();
                // 物理刷盘已确认成功：统一触发本批所有事件的组提交回调（例如向客户端发送成交确认）
                for(PersistEvent& ev : batch){
                    if(ev.on_committed!=nullptr){
                        ev.on_committed(true);
                    }
                }
            }else{
            // 兜底隔离：万一整批事务意外失败回滚，退化为逐条独立事务重试，绝不让单条异常拖死整批正常数据
                for(PersistEvent& ev : batch){
                    const bool single_ok = write_single(ev);
                    if(single_ok){
                        std::lock_guard<std::mutex>lock(mutex_);
                        ++committed_batches_;
                    }
                    if(ev.on_committed!=nullptr){
                        ev.on_committed(single_ok);
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    committed_seq_ = max_seq_in_batch;
                }
                cv_flushed_.notify_all();
            }
        } 
    }

    bool AsyncDbWriter::write_batch(const std::vector<PersistEvent>&batch){
        if(batch.empty()){
            return true;
        }
         // 1. 批次内状态折叠（Coalescing）：同一账户、持仓、同批新订单的多次状态演进在内存里一步折叠到位
        std::unordered_map<std::uint64_t, Account> merged_accounts;
        std::unordered_map<PositionKey, Position, PositionKeyHash> merged_positions;
        std::vector<OrderRecord> new_orders;
        new_orders.reserve(batch.size());
        std::unordered_map<std::uint64_t, std::size_t> new_order_idx;
        std::unordered_map<std::uint64_t, OrderRecord> existing_order_updates;
        for (const PersistEvent& ev : batch) {
            for (const Account& acc : ev.touched_accounts) {
                merged_accounts[acc.id] = acc;
            }
            for (const PositionRecord& pos_rec : ev.touched_positions) {
                merged_positions[PositionKey{pos_rec.account_id, pos_rec.symbol}] =
                    pos_rec.position;
            }
            if (ev.new_order.has_value()) {
                const std::uint64_t oid = ev.new_order->order.id;
                new_order_idx[oid] = new_orders.size();
                new_orders.push_back(*ev.new_order);
            }
            for (const OrderRecord& upd : ev.updated_orders) {
                const std::uint64_t oid = upd.order.id;
                auto it = new_order_idx.find(oid);
                if (it != new_order_idx.end()) {
                    // 本批次刚创建的新单又在本批次内被吃掉或撤单：直接改待插入记录，省掉一次 UPDATE SQL
                    new_orders[it->second].order.filled = upd.order.filled;
                    new_orders[it->second].order.status = upd.order.status;
                } else {
                    // 更早批次已落库的旧挂单：记录其批次末最终状态
                    existing_order_updates[oid] = upd;
                }
            }
        }

        // 2. 单事务写入五张表（全程复用 D-012 连接级 MYSQL_STMT 缓存，零重复 prepare）
        MysqlTransaction tx(conn_);
        if (!tx.begin()) {
            return false;
        }

        MysqlAccountRepository accounts_repo(conn_);
        MysqlPositionRepository positions_repo(conn_);
        MysqlOrderRepository orders_repo(conn_);
        MysqlTradeRepository trades_repo(conn_);
        MysqlRequestRepository requests_repo(conn_);

        // 严格遵守外键拓扑顺序：accounts -> positions -> 新 orders -> 旧 orders -> trades -> request_log
        for (const auto& [acc_id, acc] : merged_accounts) {
            if (!accounts_repo.upsert_account(acc_id, acc.cash_available, acc.cash_frozen)) {
                return false;
            }
        }

        for (const auto& [pos_key, pos] : merged_positions) {
            if (!positions_repo.upsert_position(
                    pos_key.account_id, pos_key.symbol, pos.available, pos.frozen)) {
                return false;
            }
        }

        for (const OrderRecord& ord : new_orders) {
            if (!orders_repo.insert_order(ord)) {
                return false;
            }
        }

        for (const auto& [oid, ord] : existing_order_updates) {
            (void)oid;
            if (!orders_repo.update_order(ord)) {
                return false;
            }
        }

        for (const PersistEvent& ev : batch) {
            for (const TradeRecord& tr : ev.trades) {
                if (!trades_repo.insert_trade(tr)) {
                    return false;
                }
            }
            if (ev.request.has_value()) {
                if (!requests_repo.insert_request(*ev.request)) {
                    return false;
                }
            }
        }

        // 整批（最多 256 单）共享这唯一一次物理磁盘 fsync！
        return tx.commit();
    }

    bool AsyncDbWriter::write_single(const PersistEvent& ev) {
        std::vector<PersistEvent> single{ev};
        return write_batch(single);
    }
}

