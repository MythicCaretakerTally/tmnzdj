// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include "matching/db/MysqlConnection.h"
#include "matching/repository/RequestRepository.h"

#include <vector>

namespace matching {

class MysqlRequestRepository : public RequestRepository {
public:
    explicit MysqlRequestRepository(MysqlConnection& conn);

    bool insert_request(const RequestLog& log) override;

    std::optional<RequestLog> get_request(
        const std::string& request_id) const override;

    bool update_request(const RequestLog& log) override;

    // 启动热加载调用：读取 request_log 全表记录，用于恢复内存幂等与指纹冲突表。
    std::vector<RequestLog> list_requests() const;

private:
    MysqlConnection& conn_;
};

} // namespace matching
