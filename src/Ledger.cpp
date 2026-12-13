#include "matching/Ledger.h"

#include <limits>
#include <utility>

namespace matching {

bool Ledger::create_account(std::uint64_t account_id,
                            std::int64_t initial_cash) {
    if (account_id == 0 || initial_cash < 0) {
        return false;
    }
    if (accounts_.find(account_id) != accounts_.end()) {
        return false;
    }

    Account account;
    account.id = account_id;
    account.cash_available = initial_cash;
    account.cash_frozen = 0;
    accounts_.emplace(account_id, account);
    return true;
}

bool Ledger::deposit_cash(std::uint64_t account_id,
                          std::int64_t amount) {
    if (amount <= 0) {
        return false;
    }

    auto it = accounts_.find(account_id);
    if (it == accounts_.end()) {
        return false;
    }

    Account& account = it->second;
    account.cash_available += amount;
    return true;
}

bool Ledger::freeze_cash(std::uint64_t account_id,
                         std::int64_t amount) {
    if (amount <= 0) {
        return false;
    }

    auto it = accounts_.find(account_id);
    if (it == accounts_.end()) {
        return false;
    }

    Account& account = it->second;
    if (account.cash_available < amount) {
        return false;
    }

    account.cash_available -= amount;
    account.cash_frozen += amount;
    return true;
}

bool Ledger::release_cash(std::uint64_t account_id,
                          std::int64_t amount) {
    if (amount <= 0) {
        return false;
    }

    auto it = accounts_.find(account_id);
    if (it == accounts_.end()) {
        return false;
    }

    Account& account = it->second;
    if (account.cash_frozen < amount) {
        return false;
    }

    account.cash_frozen -= amount;
    account.cash_available += amount;
    return true;
}

bool Ledger::deposit_position(std::uint64_t account_id,
                              const std::string& symbol,
                              std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }
    if (accounts_.find(account_id) == accounts_.end()) {
        return false;
    }

    PositionKey key{account_id, symbol};
    auto it = positions_.find(key);
    if (it == positions_.end()) {
        Position position;
        position.available = quantity;
        position.frozen = 0;
        positions_.emplace(std::move(key), position);
        return true;
    }

    const std::int64_t max = std::numeric_limits<std::int64_t>::max();
    if (quantity > max - it->second.available) {
        return false;
    }

    it->second.available += quantity;
    return true;
}

bool Ledger::freeze_position(std::uint64_t account_id,
                             const std::string& symbol,
                             std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }

    auto it = positions_.find(PositionKey{account_id, symbol});
    if (it == positions_.end()) {
        return false;
    }

    Position& position = it->second;
    // 冻结持仓检查的是可用量，不是已冻结量。
    if (position.available < quantity) {
        return false;
    }

    position.available -= quantity;
    position.frozen += quantity;
    return true;
}

bool Ledger::release_position(std::uint64_t account_id,
                              const std::string& symbol,
                              std::int64_t quantity) {
    if (account_id == 0 || symbol.empty() || quantity <= 0) {
        return false;
    }

    auto it = positions_.find(PositionKey{account_id, symbol});
    if (it == positions_.end()) {
        return false;
    }

    Position& position = it->second;
    if (position.frozen < quantity) {
        return false;
    }

    position.frozen -= quantity;
    position.available += quantity;
    return true;
}

std::optional<Account> Ledger::get_account(
    std::uint64_t account_id) const {
    auto it = accounts_.find(account_id);
    if (it == accounts_.end()) {
        return std::nullopt;
    }
    return it->second;
}

Position Ledger::get_position(std::uint64_t account_id,
                              const std::string& symbol) const {
    auto it = positions_.find(PositionKey{account_id, symbol});
    if (it == positions_.end()) {
        return Position{0, 0};
    }
    return it->second;
}

//负责把一笔已经撮合出来的成交记到账上：买家付钱拿货，卖家交货收钱 其中包含了返差价这个功能
bool Ledger::settle_trade(std::uint64_t buyer_account_id,std::uint64_t seller_account_id,const std::string& symbol,
    std::int64_t trade_price_cents,std::int64_t buy_limit_price_cents,std::int64_t quantity){
        if(buyer_account_id==0||seller_account_id==0||buyer_account_id==seller_account_id||symbol.empty()){
            return false;
        }
        if(trade_price_cents<=0||buy_limit_price_cents<=0||buy_limit_price_cents<trade_price_cents||quantity<=0){
            return false;
        }

        auto buyer_it = accounts_.find(buyer_account_id);
        auto seller_it = accounts_.find(seller_account_id);
        if(buyer_it==accounts_.end()||seller_it==accounts_.end()){
            return false;
        }

        auto seller_position_it = positions_.find(PositionKey{seller_account_id,symbol});
        if(seller_position_it==positions_.end()||seller_position_it->second.frozen<quantity){
            return false;//这里成交数量已经在orderbook里确定好了 所以如果quantity出现问题 就要终止
        }

        const std::int64_t reserved_cash = buy_limit_price_cents * quantity;
        if(buyer_it->second.cash_frozen<reserved_cash){
            return false;
        }

        const std::int64_t trade_amount = trade_price_cents * quantity;
        const std::int64_t price_improvement =  (buy_limit_price_cents - trade_price_cents) * quantity;
        
        buyer_it->second.cash_frozen -= reserved_cash;
        buyer_it->second.cash_available += price_improvement;
        seller_it->second.cash_available += trade_amount;
        
        seller_position_it->second.frozen -=quantity;

        auto buyer_position_it =positions_.find(PositionKey{buyer_account_id, symbol});
        if (buyer_position_it == positions_.end()) {
            positions_.emplace(PositionKey{buyer_account_id, symbol},
                            Position{quantity, 0});
        } else {
            buyer_position_it->second.available += quantity;
        }

        return true;
    }

void Ledger::restore_account(const Account& account) {
    if (account.id == 0 || account.cash_available < 0 || account.cash_frozen < 0) {
        return;
    }
    accounts_[account.id] = account;
}

void Ledger::restore_position(std::uint64_t account_id,
                              const std::string& symbol,
                              const Position& position) {
    if (account_id == 0 || symbol.empty() ||
        position.available < 0 || position.frozen < 0) {
        return;
    }
    positions_[PositionKey{account_id, symbol}] = position;
}

} // namespace matching
