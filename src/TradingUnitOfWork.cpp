// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#include "matching/TradingUnitOfWork.h"

namespace matching{
    TradingUnitOfWork::TradingUnitOfWork(MysqlConnection& conn):conn_(conn),tx_(conn),ledger_(conn),
                                orders_(conn),trades_(conn),requests_(conn){}

        bool TradingUnitOfWork::begin() {
            return tx_.begin();
        }

        bool TradingUnitOfWork::commit() {
            return tx_.commit();
        }

        bool TradingUnitOfWork::rollback() {
            return tx_.rollback();
        }
}