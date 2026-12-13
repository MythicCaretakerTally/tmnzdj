// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include <mysql/mysql.h>

#include <memory>
#include <string>
#include <unordered_map>

namespace matching{
    // 项目意义：当复用同一个 MYSQL_STMT 执行 SELECT 查询时，函数退出前必须释放本次查询的结果集缓冲
    // （mysql_stmt_free_result 只清空内部结果中转缓冲区，不会销毁服务端已编译好的预处理语句本身）。
    struct MysqlStmtResultGuard{
        MYSQL_STMT* stmt{nullptr};
        explicit MysqlStmtResultGuard(MYSQL_STMT* s) noexcept : stmt(s) {}
        ~MysqlStmtResultGuard(){
            if(stmt != nullptr){
                mysql_stmt_free_result(stmt);
            }
        }
        MysqlStmtResultGuard(const MysqlStmtResultGuard&) = delete;
        MysqlStmtResultGuard& operator=(const MysqlStmtResultGuard&) = delete;
    };

    //RAII封装：构造时连接，析构时先释放所有缓存的预处理语句再关闭连接。
    //一个对象持有一个长连接
    class MysqlConnection{
        public:
            MysqlConnection(const std::string& host,const std::string& user,const std::string&password,const std::string& database,unsigned int port = 3306);

            ~MysqlConnection();

            MysqlConnection(const MysqlConnection&)=delete;
            MysqlConnection& operator = (const MysqlConnection&)=delete;

            bool ok()const noexcept{
                return conn_!=nullptr;
            }

            MYSQL* handle()const noexcept{
                return conn_;
            }

            // 项目意义（P-018 优化）：按 SQL 文本获取当前连接上已编译好的预处理语句句柄。
            // 首次请求该 SQL 时执行 mysql_stmt_init + mysql_stmt_prepare 并存入 stmt_cache_；
            // 后续所有订单直接 O(1) 命中返回同一句柄，省去每单十余次重复编译 SQL 的网络与服务端解析开销。
            MYSQL_STMT* get_or_prepare(const std::string& sql) const;

            bool ping();

            const char* error() const noexcept;

        private:
            struct StmtDeleter{
                void operator()(MYSQL_STMT* stmt) const noexcept{
                    if(stmt != nullptr){
                        mysql_stmt_close(stmt);
                    }
                }
            };
            using StmtPtr = std::unique_ptr<MYSQL_STMT, StmtDeleter>;

            MYSQL* conn_{nullptr};
            mutable std::unordered_map<std::string, StmtPtr> stmt_cache_;
    };
}
