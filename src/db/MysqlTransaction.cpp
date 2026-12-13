// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/db/MysqlTransaction.h"

namespace matching{
    MysqlTransaction::MysqlTransaction(MysqlConnection& conn):conn_(conn){}

    MysqlTransaction::~MysqlTransaction(){
        if(active_){//意思就是说在事务进行的期间 active会变成true 在这个过程中要是函数return退出作用域了 就调用析构函数进行回滚
            rollback();
        }
    }

    bool MysqlTransaction::begin(){
        if(active_||conn_.handle()==nullptr){
            return false;
        }
        if(mysql_query(conn_.handle(),"START TRANSACTION")!=0){//在当前 MySQL 连接上执行 START TRANSACTION 0表示成功
            return false;
        }

        active_ = true;
        return true;
    }//事务开始

    bool MysqlTransaction::commit(){
        if (!active_) {
            return false;
        }

        if (mysql_query(conn_.handle(), "COMMIT") != 0) {
            rollback();
            return false;//需要主动回滚 否则commit失败的时候析构函数是不会回滚的
        }

        active_ = false;
        return true;
    }

    bool MysqlTransaction::rollback(){
        if(!active_){
            return false;
        }

        if (mysql_query(conn_.handle(), "ROLLBACK") != 0) {
        // 提交失败，保留 active_，让析构函数尝试 rollback
            return false;
        }

        active_ = false;
        return true;
    }//回滚事务 返回状态
}