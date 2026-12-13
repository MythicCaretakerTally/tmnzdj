// free signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/TradingService.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>

namespace matching{
    class MatchingEngine{
        public:
            MatchingEngine(std::string host,std::string user,std::string password,std::string database);
            ~MatchingEngine();

            MatchingEngine(const MatchingEngine&) = delete;
            MatchingEngine& operator =(const MatchingEngine&) = delete;

            bool add_symbol(const std::string& symbol);
            bool has_symbol(const std::string& symbol) const;

            // D-010 重启时自动从数据库（orders UNION positions）发现并恢复所有历史交易品种
            bool recover_all();

            SubmitResult submit(const std::string& symbol,Order order,const std::string& request_id,const std::string& client_order_id);

            CancelResult cancel(const std::string& symbol,std::uint64_t order_id,const std::string& request_id);
        private:
            struct SymbolContext;
        
            std::string host_;
            std::string user_;
            std::string password_;
            std::string database_;

            // 全局共享的成交 ID 发号器：所有品种共用同一个递增序列，匹配数据库 trades 表全局主键
            std::atomic<std::uint64_t> next_trade_id_{1};
            std::unordered_map<std::string,std::unique_ptr<SymbolContext>>contexts_;
    };
}