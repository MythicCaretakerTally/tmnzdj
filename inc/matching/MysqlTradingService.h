// free signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/db/MysqlConnection.h"
#include "matching/OrderBook.h"
#include "matching/TradingService.h"

#include <mutex>

namespace matching{
    class MysqlTradingService{
        public:
            MysqlTradingService(OrderBook& book,MysqlConnection& conn);

            MysqlTradingService(const MysqlTradingService&) = delete;
            MysqlTradingService& operator=(const MysqlTradingService&) = delete;
            SubmitResult submit_limit_order(Order order,const std::string& request_id,const std::string& client_order_id);
            CancelResult cancel_order(std::uint64_t order_id,const std::string& request_id);
        private:
            SubmitResult submit_order_once(
                Order order,
                const std::string& request_id,
                const std::string& client_order_id);

            CancelResult cancel_order_once(
                std::uint64_t order_id,
                const std::string& request_id);
            OrderBook& book_;
            MysqlConnection& conn_;//补要写成长作用变量哇！！！一定是引用 
            std::mutex mutex_;
    };
}