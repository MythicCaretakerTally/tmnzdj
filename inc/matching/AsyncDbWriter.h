// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#pragma once 

#include "matching/Ledger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/repository/MysqlPositionRepository.h"
#include "matching/repository/OrderRepository.h"
#include "matching/repository/RequestRepository.h"
#include "matching/repository/TradeRepository.h"
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace matching{
    //单次业务请求在内存校验撮合完成后生成的持久化事件包
    //项目意义：将“内存微秒级撮合”与“MySQL 物理刷盘”解耦；后台攒批合并进单个事务提交，摊薄双 1 fsync 开销。
    struct PersistEvent{
        std::optional<RequestLog> request;//request_log 记录状态 Done or Failed
        std::optional<OrderRecord> new_order;//新插入的订单 仅下单成功时候有值
        std::vector<OrderRecord> updated_orders; //状态变更的旧订单（被吃掉的对手挂单/撤掉的单)
        std::vector<TradeRecord> trades;//本次产生的成交记录列表
        std::vector<Account> touched_accounts;//本次变动涉及的账户最新余额快照
        std::vector<PositionRecord> touched_positions;//本次变动涉及的持仓最新数量快照

         // 可选的物理落盘完成回调（支撑 Group Commit 组提交模式）：
    // 若设置了该回调，AsyncDbWriter 严格在包含本事件的事务完成 tx.commit() 物理刷盘后才调用它，
    // 从而根除“内存先回包、随即断电未落库”造成的幽灵成交。
        std::function<void(bool)> on_committed;
    };

    class AsyncDbWriter{
        public:
    // batch_size：单次 MySQL 事务最多合并的事件条数（默认 256 单共享 1 次 COMMIT fsync）
    // max_queue_size：内存有界队列最大容量（默认 65536），满载时阻塞入队形成背压保护
        AsyncDbWriter(std::string host,std::string user,std::string password,std::string database,std::size_t batch_size = 256,std::size_t max_queue_size = 65536);
        //RAII析构 自动调用stop()排空剩余队列并全部落盘后才关闭数据库连接
         ~AsyncDbWriter();

         AsyncDbWriter(const AsyncDbWriter&) = delete;
         AsyncDbWriter& operator=(const AsyncDbWriter&) = delete;

         //后台专属Mysql连接是否可用
         bool ok() const noexcept {return ok_;}

        //线程安全入队：分配递增水位序号并唤醒后台写库线程
        void enqueue(PersistEvent event);

        //主线程在这儿踩一脚刹车死等，直到后台线程把【截止目前塞进队列的所有账】全都 COMMIT 刻进 MySQL 硬盘里，才允许继续往下走！
        void flush();

        //优雅停机 队列任务全部commit
        void stop();

        // 监控指标：累计提交的批量事务次数与累计落盘的事件总数（用于验证攒批压缩率）
        std::uint64_t committed_batches() const noexcept;
        std::uint64_t committed_events() const noexcept;

        private:
            struct QueuedEvent{
                std::uint64_t seq{0};
                PersistEvent event;
            };

            void worker_loop();
            bool write_batch(const std::vector<PersistEvent>&batch);
            bool write_single(const PersistEvent& ev);

            MysqlConnection conn_;
            std::size_t batch_size_;
            std::size_t max_queue_size_;
            bool ok_{false};

             // mutable 允许在 committed_batches() 等 const 查询接口中加锁读取计数
            mutable std::mutex mutex_;
            std::condition_variable cv_not_empty_; // 队列非空信号：叫醒后台写库线程起床干活
            std::condition_variable cv_not_full_;  // 队列非满信号：解除前台生产者的背压等待
            std::condition_variable cv_flushed_;   // 落盘推进信号：唤醒正在 flush() 等待的线程
            std::deque<QueuedEvent> queue_;
            std::uint64_t next_seq_{1};
            std::uint64_t committed_seq_{0};
            std::uint64_t committed_batches_{0};
            bool stopping_{false};
            std::thread worker_;//注意看，worker_ 被我刻意放在了整个类声明的最后一行！ 
            //因为 C++ 构造类成员是严格按头文件从上到下的顺序初始化的。
            //如果把 std::thread worker_ 写在第一行，线程一创建出来瞬间就开始跑 worker_loop() 去锁 mutex_、读 queue_，
            //结果那时候排在它下面的 mutex_ 和 queue_ 居然还没初始化出来，程序当场就会诡异崩溃！
            //放在最后一行，就能保证所有装备、锁、队列全就位了，最后才让线程点火启动。
    };

}