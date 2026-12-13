#include "matching/MysqlTradingService.h"

#include "matching/TradingUnitOfWork.h"
#include "matching/repository/OrderRepository.h"
#include "matching/repository/RequestRepository.h"
#include "matching/repository/TradeRepository.h"
#include "matching/db/MysqlTransaction.h"
#include "matching/repository/MysqlRequestRepository.h"

#include <optional>

#include <unordered_set>

namespace matching{
    namespace{
        bool is_valid_order(const Order& order){
            return order.id != 0 &&
            order.account_id != 0 &&
            order.price_cents > 0 &&
            order.quantity > 0 &&
            order.filled == 0; 
        }

        SubmitResult fail(TradingError error, const Order& order) {
            SubmitResult result;
            result.error = error;
            result.order = order;
            return result;
        } 

        CancelResult fail_cancel(TradingError error, const Order& order) {
            CancelResult result;
            result.error = error;
            result.order = order;
            return result;
        }

    bool release_freeze(TradingUnitOfWork& uow,
                    OrderBook& book,
                    const Order& order,
                    std::int64_t quantity) {
            if (quantity <= 0) {
                return true;
            }

            if (order.side == Side::Buy) {
                return uow.ledger().release_cash(
                    order.account_id,
                    order.price_cents * quantity);
            }

            return uow.ledger().release_position(
                order.account_id,
                book.symbol(),
                quantity);
        }

        SubmitResult replay_submit(TradingUnitOfWork& uow,
                                   const RequestLog& request) {
            if (!request.order_id) {
                return fail(TradingError::SettlementFailed, Order{});
            }

            auto record = uow.orders().get_order(*request.order_id);
            if (!record) {
                return fail(TradingError::SettlementFailed, Order{});
            }

            SubmitResult result;
            result.error = TradingError::None;
            result.order = record->order;

            const auto trades =
                uow.trades().list_trades_by_order(*request.order_id);
            for (const TradeRecord& trade : trades) {
                result.trades.push_back(trade.trade);
            }

            return result;
        }

        CancelResult replay_cancel(TradingUnitOfWork& uow,const RequestLog& request){
            if(!request.order_id){
                return fail_cancel(TradingError::SettlementFailed,Order{});
            }
            auto record = uow.orders().get_order(*request.order_id);
            if(!record){
                return fail_cancel(TradingError::SettlementFailed,Order{});
            }
            CancelResult result;
            result.error = TradingError::None;
            result.order = record->order;
            return result;
        }

        std::string make_submit_fingerprint(
            const Order& order,
            const std::string& symbol,
            const std::string& client_order_id);

        std::string make_cancel_fingerprint(std::uint64_t order_id);

        bool submit_request_matches(
            const RequestLog& request,
            const Order& order,
            const std::string& symbol,
            const std::string& client_order_id) {
            if (request.command != RequestCommand::Submit) {
                return false;
            }
            if (request.account_id != order.account_id) {
                return false;
            }
            if (request.order_id && *request.order_id != order.id) {
                return false;
            }

            if (!request.request_fingerprint.empty()) {
                return request.request_fingerprint ==
                       make_submit_fingerprint(
                           order, symbol, client_order_id);
            }

            return true;
        }

        bool cancel_request_matches(const RequestLog& request,
                                    std::uint64_t order_id) {
            if (request.command != RequestCommand::Cancel) {
                return false;
            }
            if (!request.order_id.has_value() ||
                *request.order_id != order_id) {
                return false;
            }

            if (!request.request_fingerprint.empty()) {
                return request.request_fingerprint ==
                       make_cancel_fingerprint(order_id);
            }

            return true;
        }

    int error_to_code(TradingError error) {
            switch (error) {
            case TradingError::None:                 return 0;
            case TradingError::InvalidOrder:         return 1;
            case TradingError::AccountNotFound:      return 2;
            case TradingError::InsufficientCash:     return 3;
            case TradingError::InsufficientPosition: return 4;
            case TradingError::DuplicateOrder:       return 5;
            case TradingError::OrderNotFound:        return 6;
            case TradingError::OrderNotActive:       return 7;
            case TradingError::SettlementFailed:     return 8;
            case TradingError::RequestPending:       return 9;
            case TradingError::RequestConflict:      return 10;
            }
            return 8;
        }

        TradingError code_to_error(int code) {
            switch (code) {
            case 0:  return TradingError::None;
            case 1:  return TradingError::InvalidOrder;
            case 2:  return TradingError::AccountNotFound;
            case 3:  return TradingError::InsufficientCash;
            case 4:  return TradingError::InsufficientPosition;
            case 5:  return TradingError::DuplicateOrder;
            case 6:  return TradingError::OrderNotFound;
            case 7:  return TradingError::OrderNotActive;
            case 8:  return TradingError::SettlementFailed;
            case 9:  return TradingError::RequestPending;
            case 10: return TradingError::RequestConflict;
            default: return TradingError::SettlementFailed;
            }
        }


        void append_field(std::string& out, const std::string& value) {
            out += std::to_string(value.size());
            out += ':';
            out += value;
            out += ';';
        }

        std::string make_submit_fingerprint(
            const Order& order,
            const std::string& symbol,
            const std::string& client_order_id) {
            std::string out = "v1;submit;";

            append_field(out, std::to_string(order.account_id));
            append_field(out, std::to_string(order.id));
            append_field(out, symbol);
            append_field(out, std::to_string(static_cast<int>(order.side)));
            append_field(out, std::to_string(order.price_cents));
            append_field(out, std::to_string(order.quantity));
            append_field(out, client_order_id);

            return out;
        }

        std::string make_cancel_fingerprint(std::uint64_t order_id) {
            std::string out = "v1;cancel;";
            append_field(out, std::to_string(order_id));
            return out;
        }

        void log_failed_request(MysqlConnection& conn,const std::string& request_id,const std::string& request_fingerprint,std::uint64_t account_id,RequestCommand command,std::optional<std::uint64_t>order_id,TradingError error){
            if(request_id.empty()||account_id==0){
                return;
            }

            MysqlRequestRepository requests(conn);
            //已经有记录 不覆盖
            if(requests.get_request(request_id)){
                return;
            }

            MysqlTransaction tx(conn);
            if(!tx.begin()){
                return;
            }//开事务
            RequestLog log;
            log.request_id = request_id;
            log.request_fingerprint = request_fingerprint;
            log.account_id = account_id;
            log.command = command;
            log.order_id = order_id;
            log.status = RequestStatus::Failed;
            log.response_code = error_to_code(error);

            if (!requests.insert_request(log)) {
                tx.rollback();
                return;
            }

            tx.commit();
        }
    }

    MysqlTradingService::MysqlTradingService(OrderBook& book,MysqlConnection& conn):book_(book),conn_(conn){}

    SubmitResult MysqlTradingService::submit_limit_order(Order order,const std::string& request_id,const std::string& client_order_id){
        std::lock_guard<std::mutex> lock(mutex_);

        TradingUnitOfWork uow(conn_);
        //已有request_id 先检查是否请求冲突
        if (const auto existing = uow.requests().get_request(request_id)) {
            if (!submit_request_matches(*existing, order, book_.symbol(), client_order_id)) {
                return fail(TradingError::RequestConflict, order);
            }
            //第一次请求失败 返回错误码
            if(existing->status ==RequestStatus::Failed){
                return fail(code_to_error(existing->response_code),order);
            }
            //第一次请求成功，重放当前订单和成交
            if (existing->status == RequestStatus::Done &&
                existing->response_code == 0) {
                return replay_submit(uow, *existing);
            }
            //pending：第一次还没结束
            return fail(TradingError::RequestPending, order);
        }
        //没有request_id 正式执行业务
        SubmitResult result = submit_order_once(order,request_id,client_order_id);
        if(result.ok()){
            return result;
        }

        //并发下可能正好有另一个请求刚好写入了request_log 俩个请求都以为自己是第一个进入的 这里不能begin事务 不然后进来的请求永远看不到新请求的数据
        //能走到这里 说明这个请求在查到的时候是没有request_id的 且 _once的执行失败了 
        //once失败有俩种可能 1。业务逻辑不符合 2.被别人抢先 那我们就再查一次数据 看看是哪种情况
        //业务含义是："我执行失败了，但先别急着认定失败，回头看看是不是同一个请求已经被别人处理掉了。如果是，就以它的结果为准。"
        if(const auto raced = uow.requests().get_request(request_id)){//查最新已提交的数据！
            if(!submit_request_matches(*raced,order,book_.symbol(),client_order_id)){
                return fail(TradingError::RequestConflict,order);
            }
            if(raced->status ==RequestStatus::Failed){
                return fail(code_to_error(raced->response_code),order);
            }
            if(raced->status==RequestStatus::Done){
                if(raced->response_code!=0){
                    return fail(code_to_error(raced->response_code),order);
                }
                return replay_submit(uow,*raced);
            }
            return fail(TradingError::RequestPending,order);
        }

        //第一次业务失败：开独立事务把request_log写入
        log_failed_request(
            conn_,
            request_id,
            make_submit_fingerprint(order,book_.symbol(),client_order_id),
            order.account_id,
            RequestCommand::Submit,
            std::nullopt,
            result.error);
        return result;
    }

    // 项目意义：单笔限价单的核心持久化事务执行器。
    // 采用“先内存只读预演（plan_limit_order） -> 再执行 MySQL 事务并 commit -> 最后提交成功才修改内存 OrderBook（apply_match_plan）”的顺序，
    // 确保任何一步数据库写入或结算失败回滚时，内存订单簿与数据库状态始终 100% 一致。
    SubmitResult MysqlTradingService::submit_order_once(Order order,const std::string& request_id,const std::string& client_order_id){
        if(!is_valid_order(order)||request_id.empty()||client_order_id.empty()){
            return fail(TradingError::InvalidOrder,order);
        }

        if(book_.find_order(order.id)!=nullptr){//订单号已存在
            return fail(TradingError::DuplicateOrder,order);
        }

        // 1. 只读预演撮合：算出新单终态、成交列表与对手盘变更，但此时绝不改动 book_
        const MatchPlan plan = book_.plan_limit_order(order);
        if(plan.rejected){
            return fail(TradingError::InvalidOrder,plan.incoming_order);
        }

        TradingUnitOfWork uow(conn_);//用来接上下文 开事务用
        if(!uow.begin()){
            return fail(TradingError::SettlementFailed,order);
        }

        // 2. insert request_id
        RequestLog request;
        request.request_id = request_id;
        request.request_fingerprint =
            make_submit_fingerprint(order,book_.symbol(),client_order_id);
        request.account_id = order.account_id;
        request.command = RequestCommand::Submit;
        request.status = RequestStatus::Pending;
        request.response_code = 0;

        if(!uow.requests().insert_request(request)){
            return fail(TradingError::DuplicateOrder,order);
        }

        // 2.5 若预演产生了成交（涉及 >= 2 个账户），在冻结之前先把下单人与所有对手方账户
        // 放入有序集合 std::set，按 account_id 从小到大一次性拿齐 InnoDB 排他行锁，彻底消除跨品种 AB-BA 死锁！
        if (!plan.trades.empty()) {
            std::set<std::uint64_t> involved_accounts;
            involved_accounts.insert(order.account_id);
            for (const Trade& trade : plan.trades) {
                involved_accounts.insert(trade.buyer_account_id);
                involved_accounts.insert(trade.seller_account_id);
            }
            if (!uow.ledger().lock_accounts(involved_accounts)) {
                return fail(TradingError::SettlementFailed, order);
            }
        }

        // 3. 冻结下单账户的资金或持仓（不足则直接退出，uow 析构自动回滚，book_ 未动）
        if(order.side==Side::Buy){
            const std::int64_t amount = order.price_cents * order.quantity;
            if(!uow.ledger().freeze_cash(order.account_id,amount)){
                return fail(TradingError::InsufficientCash,order);
            }
        }else{
            if(!uow.ledger().freeze_position(order.account_id,book_.symbol(),order.quantity)){
                return fail(TradingError::InsufficientPosition,order);
            }
        }

        // 4. 写入新订单（直接使用预演得出的最终状态，无需后面再重复 UPDATE 一次新单）
        OrderRecord order_record;
        order_record.order = plan.incoming_order;
        order_record.symbol = book_.symbol();
        order_record.client_order_id = client_order_id;

        if(!uow.orders().insert_order(order_record)){
            return fail(TradingError::SettlementFailed,order);
        }

        // 5. 更新所有被本次撮合吃掉的盘口旧挂单状态
        for(const RestingOrderUpdate& item : plan.resting_updates){
            OrderRecord resting_record;
            resting_record.order = item.updated_order;
            resting_record.symbol = book_.symbol();
            if(!uow.orders().update_order(resting_record)){
                return fail(TradingError::SettlementFailed,order);
            }
        }

        // 6. 逐笔写入成交记录并执行账本资金/持仓原子交割
        for(const Trade& trade : plan.trades){
            TradeRecord trade_record;
            trade_record.trade = trade;
            trade_record.symbol = book_.symbol();

            if(!uow.trades().insert_trade(trade_record)){
                return fail(TradingError::SettlementFailed,order);
            }

            // 注意：此时新单尚未写入 book_！
            // 若新单是买单，买方限价就是 order.price_cents；若新单是卖单，买方是原本就在 book_ 里的旧挂单。
            std::int64_t buy_limit_price_cents = 0;
            if(order.side == Side::Buy){
                buy_limit_price_cents = order.price_cents;
            }else{
                const Order* resting_buy = book_.find_order(trade.buy_order_id);
                if(resting_buy == nullptr){
                    return fail(TradingError::SettlementFailed,order);
                }
                buy_limit_price_cents = resting_buy->price_cents;
            }

            if (!uow.ledger().settle_trade(
                    trade.buyer_account_id,
                    trade.seller_account_id,
                    book_.symbol(),
                    trade.price_cents,
                    buy_limit_price_cents,
                    trade.quantity)) {
                return fail(TradingError::SettlementFailed, order);
            }
        }

        // 7. 自成交保护触发取消时，解冻剩余未成交部分
        if(plan.incoming_order.status == OrderStatus::Cancelled){
            if(!release_freeze(uow,book_,plan.incoming_order,plan.incoming_order.remaining())){
                return fail(TradingError::SettlementFailed,order);
            }
        }

        // 8. request_log DONE & 提交事务
        request.order_id = plan.incoming_order.id;
        request.status = RequestStatus::Done;
        request.response_code = 0;

        if(!uow.requests().update_request(request)){
            return fail(TradingError::SettlementFailed,order);
        }

        if(!uow.commit()){
            return fail(TradingError::SettlementFailed,order);
        }

        // 9. 数据库已确保持久化成功，最后一步把预演计划真正应用到内存盘口
        if(!book_.apply_match_plan(plan)){
            return fail(TradingError::SettlementFailed,order);
        }

        SubmitResult result;
        result.order = plan.incoming_order;
        result.error =TradingError::None;
        result.trades = plan.trades;
        return result;
    }

    CancelResult MysqlTradingService::cancel_order(std::uint64_t order_id,const std::string& request_id){
        std::lock_guard<std::mutex> lock(mutex_);

        TradingUnitOfWork uow(conn_);
        if(const auto existing = uow.requests().get_request(request_id)){
            if(!cancel_request_matches(*existing,order_id)){
                return fail_cancel(TradingError::RequestConflict,Order{});
            }
            if(existing->status ==RequestStatus::Failed){
                return fail_cancel(code_to_error(existing->response_code),Order{});
            }
            if(existing->status == RequestStatus::Done&&existing->response_code ==0){
                return replay_cancel(uow,*existing);//如果已经完成（检测状态和结果码) 就直接返回结果就好
            }
            return fail_cancel(TradingError::RequestPending,Order{});
        }
        CancelResult result = cancel_order_once(order_id,request_id);
        if(result.ok()){
            return result;
        }
        if(const auto raced = uow.requests().get_request(request_id)){
            if(!cancel_request_matches(*raced,order_id)){
                return fail_cancel(TradingError::RequestConflict,Order{});
            }
            if(raced->status==RequestStatus::Failed){
                return fail_cancel(code_to_error(raced->response_code),Order{});
            }
            if(raced->status==RequestStatus::Done){
                if (raced->response_code != 0) {
                    return fail_cancel(
                        code_to_error(raced->response_code), Order{});
                }
                return replay_cancel(uow, *raced);
            }
            return fail_cancel(TradingError::RequestPending,Order{});
        }
        // 7. 第一次撤单失败：独立事务写 request_log(Failed)
        log_failed_request(
            conn_,
            request_id,
            make_cancel_fingerprint(order_id),
            result.order.account_id,
            RequestCommand::Cancel,
            order_id,
            result.error);

        return result;
    }

    // 项目意义：撤单核心事务执行器。
    // 先基于当前活跃挂单构造 Cancelled 快照完成 MySQL 状态更新、解冻与 commit，
    // 只有数据库确认提交成功后，才调用 book_.cancel_order 从内存盘口摘除挂单，防止 DB 回滚导致内存丢单。
    CancelResult MysqlTradingService::cancel_order_once(std::uint64_t order_id,const std::string& request_id){
         if(order_id==0||request_id.empty()){
            return fail_cancel(TradingError::InvalidOrder,Order{});//这里没查到订单 所以传Order
         }

         const Order* found = book_.find_order(order_id);
         if(found==nullptr){
            return fail_cancel(TradingError::OrderNotFound,Order{});
         }
         if(!found->is_active()||found->remaining()<=0){
            return fail_cancel(TradingError::OrderNotActive,*found);
         }

         TradingUnitOfWork uow(conn_);
         if(!uow.begin()){
            return fail_cancel(TradingError::SettlementFailed,*found);
         }

         // 1. 写 request_log (Pending)
         RequestLog request;
         request.request_id = request_id;
         request.request_fingerprint = make_cancel_fingerprint(order_id);
         request.account_id = found->account_id;
         request.response_code = 0;
         request.command = RequestCommand::Cancel;
         request.status = RequestStatus::Pending;
         request.order_id = order_id;

         if(!uow.requests().insert_request(request)){
            return fail_cancel(TradingError::DuplicateOrder,*found);
         }

         // 2. 构造撤单快照（先不改内存 book_），更新数据库 orders.status = Cancelled
         Order preview_cancelled = *found;
         preview_cancelled.status = OrderStatus::Cancelled;

         OrderRecord order_record;
         order_record.order = preview_cancelled;
         order_record.symbol = book_.symbol();

         if (!uow.orders().update_order(order_record)) {
             return fail_cancel(TradingError::SettlementFailed, *found);
         }

         // 3. 释放未成交部分的冻结资金/持仓
         if (!release_freeze(uow, book_, preview_cancelled, preview_cancelled.remaining())) {
             return fail_cancel(TradingError::SettlementFailed, *found);
         }

         // 4. request_log DONE & 提交事务
         request.status = RequestStatus::Done;
         request.response_code = 0;

         if (!uow.requests().update_request(request)) {
             return fail_cancel(TradingError::SettlementFailed, *found);
         }

         if (!uow.commit()) {
             return fail_cancel(TradingError::SettlementFailed, *found);
         }

         // 5. 数据库已确认提交成功，最后从内存订单簿正式撤除挂单
         Order cancelled;
         if (!book_.cancel_order(order_id, cancelled)) {
             return fail_cancel(TradingError::SettlementFailed, preview_cancelled);
         }

         CancelResult result;
         result.error = TradingError::None;
         result.order = cancelled;
         return result;
    }
}