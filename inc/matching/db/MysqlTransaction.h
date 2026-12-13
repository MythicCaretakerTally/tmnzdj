// free signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/db/MysqlConnection.h"

namespace matching {

// RAII 事务：
//   begin()  -> START TRANSACTION
//   commit() -> COMMIT
//   rollback()/析构 -> ROLLBACK
class MysqlTransaction {
public:
    explicit MysqlTransaction(MysqlConnection& conn);
    ~MysqlTransaction();

    MysqlTransaction(const MysqlTransaction&) = delete;
    MysqlTransaction& operator=(const MysqlTransaction&) = delete;

    bool begin();
    bool commit();
    bool rollback();

    bool active() const noexcept { return active_; }

private:
    MysqlConnection& conn_;
    bool active_{false};
};

} // namespace matching
