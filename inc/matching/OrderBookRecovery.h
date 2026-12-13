#pragma once

#include "matching/OrderBook.h"
#include "matching/db/MysqlConnection.h"

#include <string>

namespace matching {

// 从 MySQL 恢复指定品种的活跃订单，并恢复 sequence / trade_id。
// 调用前 OrderBook 应该是空的。
bool recover_order_book(OrderBook& book,
                        MysqlConnection& conn,
                        const std::string& symbol);

} // namespace matching