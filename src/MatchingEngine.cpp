// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/MatchingEngine.h"

#include "matching/MysqlTradingService.h"
#include "matching/OrderBook.h"
#include "matching/OrderBookRecovery.h"
#include "matching/db/MysqlConnection.h"
#include "matching/repository/MysqlOrderRepository.h"

#include <utility>

namespace matching{
    struct MatchingEngine::SymbolContext{
        MysqlConnection conn;
        OrderBook book;
        MysqlTradingService service;

        SymbolContext(const std::string& host,
                      const std::string& user,
                      const std::string& password,
                      const std::string& database,
                      const std::string& symbol,
                      std::atomic<std::uint64_t>& shared_next_trade_id):
                conn(host,user,password,database),
                book(symbol,&shared_next_trade_id),
                service(book,conn){}
    };

    MatchingEngine::MatchingEngine(std::string host,std::string user,std::string password,std::string database):host_(std::move(host)),
      user_(std::move(user)),
      password_(std::move(password)),
      database_(std::move(database)) {}

    MatchingEngine::~MatchingEngine()=default;


    bool MatchingEngine::add_symbol(const std::string& symbol) {
        if (symbol.empty()) {
            return false;
        }

        if (contexts_.count(symbol) != 0) {
            return false;
        }

        auto context = std::make_unique<SymbolContext>(
            host_,
            user_,
            password_,
            database_,
            symbol,
            next_trade_id_);

        if (!context->conn.ok()) {
            return false;
        }

        if (!recover_order_book(
                context->book,
                context->conn,
                symbol)) {
            return false;
        }

        contexts_.emplace(symbol, std::move(context));
        return true;
    }

    bool MatchingEngine::has_symbol(
        const std::string& symbol) const {
        return contexts_.count(symbol) != 0;
    }

    bool MatchingEngine::recover_all() {
        MysqlConnection boot_conn(host_, user_, password_, database_);
        if (!boot_conn.ok()) {
            return false;
        }
        MysqlOrderRepository orders_repo(boot_conn);
        for (const std::string& sym : orders_repo.list_distinct_symbols()) {
            if (!has_symbol(sym)) {
                if (!add_symbol(sym)) {
                    return false;
                }
            }
        }
        return true;
    }
    //为每个 symbol 创建独立的连接、订单簿和交易服务，并从 MySQL 恢复活跃订单。
    
    SubmitResult MatchingEngine::submit(
        const std::string& symbol,
        Order order,
        const std::string& request_id,
        const std::string& client_order_id) {
        auto it = contexts_.find(symbol);

        if (it == contexts_.end()) {
            SubmitResult result;
            result.error = TradingError::InvalidOrder;
            result.order = order;
            return result;
        }

        return it->second->service.submit_limit_order(
            order,
            request_id,
            client_order_id);
    }

    CancelResult MatchingEngine::cancel(
        const std::string& symbol,
        std::uint64_t order_id,
        const std::string& request_id) {
        auto it = contexts_.find(symbol);

        if (it == contexts_.end()) {
            CancelResult result;
            result.error = TradingError::InvalidOrder;
            return result;
        }

        return it->second->service.cancel_order(
            order_id,
            request_id);
    }

}