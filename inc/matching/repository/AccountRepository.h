// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/Ledger.h"

#include <cstdint>
#include <optional>

namespace matching{
    class AccountRepository{
        public:
            virtual ~AccountRepository()=default;//default 让编译器实现默认构造
            //创建账户 如果已经存在就返回false
            virtual bool create_account(std::uint64_t account_id,std::int64_t initial_cash) = 0;
            //这里的virtual表示一个虚函数 然后=0表示这是一个纯虚函数
            //要创建一个具体子类的对象，这个函数必须已经有对应的重写实现。 这就是纯虚函数
            //如果只是虚函数，没有重写的时候会调用父类的方法

            virtual std::optional<Account> get_account(std::uint64_t account_id) const = 0;
            //查询账户 不存在返回std::nullopt

            virtual bool update_cash(std::uint64_t account_id,std::int64_t cash_available,std::int64_t cash_frozen) = 0;

    };
}