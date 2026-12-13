cmake_minimum_required(VERSION 3.16)
project(cpp_matching LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

find_path(MYSQL_INCLUDE_DIR mysql.h PATHS /usr/include/mysql)
find_library(MYSQL_CLIENT_LIB mysqlclient)

if(NOT MYSQL_INCLUDE_DIR OR NOT MYSQL_CLIENT_LIB)
    message(FATAL_ERROR "MySQL client library not found")
endif()

find_package(Threads REQUIRED)

add_library(matching_lib
    src/OrderBook.cpp
    src/Ledger.cpp
    src/TradingService.cpp
    src/gateway/WebSocketCodec.cpp
    src/gateway/GatewayProtocol.cpp
)
target_include_directories(matching_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
)
target_compile_options(matching_lib PRIVATE
    -Wall -Wextra -Wpedantic
)

add_executable(cpp_matching src/main.cpp)
target_link_libraries(cpp_matching PRIVATE matching_lib)

enable_testing()

# ---------- 原有测试 ----------

add_executable(matching_tests tests/test_order_book.cpp)
target_link_libraries(matching_tests PRIVATE matching_lib)
add_test(NAME matching_tests COMMAND matching_tests)

add_executable(ledger_tests tests/test_ledger.cpp)
target_link_libraries(ledger_tests PRIVATE matching_lib)
add_test(NAME ledger_tests COMMAND ledger_tests)

add_executable(trading_tests tests/test_trading.cpp)
target_link_libraries(trading_tests PRIVATE matching_lib)
add_test(NAME trading_tests COMMAND trading_tests)

# ---------- MySQL 连接测试 ----------

add_executable(mysql_connection_tests
    tests/test_mysql_connection.cpp
    src/db/MysqlConnection.cpp
)

target_include_directories(mysql_connection_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_connection_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_connection_tests COMMAND mysql_connection_tests)

# ---------- MySQL 账户仓储测试 ----------

add_executable(mysql_account_repository_tests
    tests/test_mysql_account_repository.cpp
    src/db/MysqlConnection.cpp
    src/repository/MysqlAccountRepository.cpp
)

target_include_directories(mysql_account_repository_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_account_repository_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_account_repository_tests
         COMMAND mysql_account_repository_tests)
# ---------- MySQL 订单/成交/请求仓储测试 ----------

add_executable(mysql_order_trade_request_repository_tests
    tests/test_mysql_order_trade_request_repositories.cpp
    src/db/MysqlConnection.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_order_trade_request_repository_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_order_trade_request_repository_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_order_trade_request_repository_tests
         COMMAND mysql_order_trade_request_repository_tests)

# ---------- MySQL 持仓仓储测试 ----------

add_executable(mysql_position_repository_tests
    tests/test_mysql_position_repository.cpp
    src/db/MysqlConnection.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
)

target_include_directories(mysql_position_repository_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_position_repository_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_position_repository_tests
         COMMAND mysql_position_repository_tests)

# ---------- MySQL Ledger / Transaction 测试 ----------

add_executable(mysql_ledger_tests
    tests/test_mysql_ledger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
)

target_include_directories(mysql_ledger_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_ledger_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

add_test(NAME mysql_ledger_tests COMMAND mysql_ledger_tests)

# ---------- MySQL 完整下单流程测试 ----------

add_executable(mysql_trading_flow_tests
    tests/test_mysql_trading_flow.cpp
    src/MysqlTradingService.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_trading_flow_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_trading_flow_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_trading_flow_tests
         COMMAND mysql_trading_flow_tests)

# ---------- MySQL 撤单流程测试 ----------

add_executable(mysql_cancel_flow_tests
    tests/test_mysql_cancel_flow.cpp
    src/MysqlTradingService.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_cancel_flow_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_cancel_flow_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_cancel_flow_tests
         COMMAND mysql_cancel_flow_tests)

# ---------- MySQL 重启恢复测试 ----------

add_executable(mysql_recovery_tests
    tests/test_mysql_recovery.cpp
    src/OrderBookRecovery.cpp
    src/MysqlTradingService.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_recovery_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_recovery_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_recovery_tests
         COMMAND mysql_recovery_tests)

# ---------- MySQL Submit Done 重放测试 ----------

add_executable(mysql_submit_replay_tests
    tests/test_mysql_submit_replay.cpp
    src/MysqlTradingService.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_submit_replay_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_submit_replay_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_submit_replay_tests
         COMMAND mysql_submit_replay_tests)

# ---------- MySQL Conflict 检测测试 ----------

add_executable(mysql_conflict_tests
    tests/test_mysql_conflict.cpp
    src/MysqlTradingService.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_conflict_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_conflict_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_conflict_tests
         COMMAND mysql_conflict_tests)

# ---------- MySQL Request Fingerprint 持久化测试 ----------

add_executable(mysql_request_fingerprint_tests
    tests/test_mysql_request_fingerprint.cpp
    src/db/MysqlConnection.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_request_fingerprint_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_request_fingerprint_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_request_fingerprint_tests
         COMMAND mysql_request_fingerprint_tests)

# ---------- MySQL Fingerprint 写入测试 ----------

add_executable(mysql_fingerprint_write_tests
    tests/test_mysql_fingerprint_write.cpp
    src/MysqlTradingService.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_fingerprint_write_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_fingerprint_write_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_fingerprint_write_tests
         COMMAND mysql_fingerprint_write_tests)

# ---------- MySQL 完整指纹冲突测试 ----------

add_executable(mysql_fingerprint_conflict_tests
    tests/test_mysql_fingerprint_conflict.cpp
    src/MysqlTradingService.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_fingerprint_conflict_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_fingerprint_conflict_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_fingerprint_conflict_tests
         COMMAND mysql_fingerprint_conflict_tests)

# ---------- MySQL 多 Symbol 路由测试 ----------

add_executable(mysql_multi_symbol_tests
    tests/test_mysql_multi_symbol.cpp
    src/MatchingEngine.cpp
    src/MysqlTradingService.cpp
    src/OrderBookRecovery.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_multi_symbol_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_multi_symbol_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_multi_symbol_tests
         COMMAND mysql_multi_symbol_tests)

# ---------- MySQL 并发测试 ----------

find_package(Threads REQUIRED)

add_executable(mysql_concurrency_tests
    tests/test_mysql_concurrency.cpp
    src/MysqlTradingService.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_concurrency_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_concurrency_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

add_test(NAME mysql_concurrency_tests
         COMMAND mysql_concurrency_tests)

# ---------- MySQL 跨 Symbol 同账户并发测试 ----------

add_executable(mysql_account_concurrency_tests
    tests/test_mysql_account_concurrency.cpp
    src/MatchingEngine.cpp
    src/MysqlTradingService.cpp
    src/OrderBookRecovery.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_account_concurrency_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_account_concurrency_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

add_test(NAME mysql_account_concurrency_tests
         COMMAND mysql_account_concurrency_tests)

# ---------- MySQL 持仓并发测试 ----------

add_executable(mysql_position_concurrency_tests
    tests/test_mysql_position_concurrency.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
)

target_include_directories(mysql_position_concurrency_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_position_concurrency_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

add_test(NAME mysql_position_concurrency_tests
         COMMAND mysql_position_concurrency_tests)

# ---------- MySQL 内存与数据库强一致性回滚测试 ----------

add_executable(mysql_consistency_tests
    tests/test_mysql_consistency.cpp
    src/MysqlTradingService.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_consistency_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_consistency_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
)

add_test(NAME mysql_consistency_tests
         COMMAND mysql_consistency_tests)

# ---------- MySQL 多品种并发交叉撮合与全局 TradeId 测试 ----------

add_executable(mysql_multi_symbol_trading_tests
    tests/test_mysql_multi_symbol_trading.cpp
    src/MatchingEngine.cpp
    src/MysqlTradingService.cpp
    src/OrderBookRecovery.cpp
    src/TradingUnitOfWork.cpp
    src/OrderBook.cpp
    src/Ledger.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_multi_symbol_trading_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_multi_symbol_trading_tests PRIVATE
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

add_test(NAME mysql_multi_symbol_trading_tests
         COMMAND mysql_multi_symbol_trading_tests)

# ---------- 独立后台批量落库引擎 AsyncDbWriter 测试 ----------

add_executable(mysql_async_db_writer_tests
    tests/test_async_db_writer.cpp
    src/AsyncDbWriter.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_async_db_writer_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_async_db_writer_tests PRIVATE
    matching_lib
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

add_test(NAME mysql_async_db_writer_tests
         COMMAND mysql_async_db_writer_tests)

# ---------- 分片异步撮合引擎 AsyncMatchingEngine 集成测试 ----------

add_executable(mysql_async_matching_engine_tests
    tests/test_async_matching_engine.cpp
    src/AsyncMatchingEngine.cpp
    src/AsyncDbWriter.cpp
    src/OrderBookRecovery.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_async_matching_engine_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_async_matching_engine_tests PRIVATE
    matching_lib
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

add_test(NAME mysql_async_matching_engine_tests
         COMMAND mysql_async_matching_engine_tests)

# ---------- WebSocket 编解码与网关 JSON 协议测试 ----------

add_executable(websocket_protocol_tests tests/test_websocket_protocol.cpp)
target_link_libraries(websocket_protocol_tests PRIVATE matching_lib)
add_test(NAME websocket_protocol_tests COMMAND websocket_protocol_tests)

# ---------- Linux EPOLL + WebSocket 交易网关端到端集成测试 ----------

add_executable(mysql_epoll_gateway_tests
    tests/test_epoll_gateway.cpp
    src/gateway/EpollGatewayServer.cpp
    src/AsyncMatchingEngine.cpp
    src/AsyncDbWriter.cpp
    src/OrderBookRecovery.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(mysql_epoll_gateway_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(mysql_epoll_gateway_tests PRIVATE
    matching_lib
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

add_test(NAME mysql_epoll_gateway_tests
         COMMAND mysql_epoll_gateway_tests)

# ---------- 基准性能压测工具（独立运行，不拖慢日常 ctest） ----------

add_executable(matching_benchmark
    bench/benchmark.cpp
    src/AsyncMatchingEngine.cpp
    src/AsyncDbWriter.cpp
    src/MatchingEngine.cpp
    src/MysqlTradingService.cpp
    src/OrderBookRecovery.cpp
    src/TradingUnitOfWork.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(matching_benchmark PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(matching_benchmark PRIVATE
    matching_lib
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

# ---------- 独立 Linux EPOLL + WebSocket 交易网关服务程序 ----------

add_executable(matching_gateway_server
    src/gateway_main.cpp
    src/gateway/EpollGatewayServer.cpp
    src/AsyncMatchingEngine.cpp
    src/AsyncDbWriter.cpp
    src/OrderBookRecovery.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(matching_gateway_server PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(matching_gateway_server PRIVATE
    matching_lib
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)

# ---------- 千连接并发 WebSocket 端到端压测工具 ----------

add_executable(ws_benchmark
    bench/ws_benchmark.cpp
    src/gateway/EpollGatewayServer.cpp
    src/AsyncMatchingEngine.cpp
    src/AsyncDbWriter.cpp
    src/OrderBookRecovery.cpp
    src/MysqlLedger.cpp
    src/db/MysqlConnection.cpp
    src/db/MysqlTransaction.cpp
    src/repository/MysqlAccountRepository.cpp
    src/repository/MysqlPositionRepository.cpp
    src/repository/MysqlOrderRepository.cpp
    src/repository/MysqlTradeRepository.cpp
    src/repository/MysqlRequestRepository.cpp
)

target_include_directories(ws_benchmark PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/inc
    ${MYSQL_INCLUDE_DIR}
)

target_link_libraries(ws_benchmark PRIVATE
    matching_lib
    ${MYSQL_CLIENT_LIB}
    Threads::Threads
)