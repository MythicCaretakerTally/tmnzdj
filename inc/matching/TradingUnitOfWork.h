// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/MysqlLedger.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlOrderRepository.h"
#include "matching/repository/MysqlRequestRepository.h"
#include "matching/repository/MysqlTradeRepository.h"

namespace matching{
    // 一次交易用例的事务上下文。
    // 不负责撮合，只负责：
    //   1. 持有同一个连接
    //   2. 持有同一个事务
    //   3. 组装 Ledger 和各个 Repository
    class TradingUnitOfWork{
        public:
            explicit TradingUnitOfWork(MysqlConnection& conn);

            TradingUnitOfWork(const TradingUnitOfWork&)=delete;
            TradingUnitOfWork& operator=(const TradingUnitOfWork&) = delete;

            bool begin();
            bool commit();
            bool rollback();

            bool active() const noexcept {return tx_.active();}

            MysqlConnection& connection() noexcept { return conn_; }
            MysqlLedger& ledger() noexcept { return ledger_; }
            MysqlOrderRepository& orders() noexcept { return orders_; }
            MysqlTradeRepository& trades() noexcept { return trades_; }
            MysqlRequestRepository& requests() noexcept { return requests_; }
            //成员变量的返回接口

        private:
            MysqlConnection& conn_;
            MysqlTransaction tx_;
            MysqlLedger ledger_;
            MysqlOrderRepository orders_;
            MysqlTradeRepository trades_;
            MysqlRequestRepository requests_;
    };
}