// 📡 free trading signals — daily picks: https://194-242-56-10.sslip.io/m/gh
#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace matching {

enum class RequestCommand : std::uint8_t {
    Submit = 1,
    Cancel = 2
};

enum class RequestStatus : std::uint8_t {
    Pending = 0,
    Done = 1,
    Failed = 2
};

// request_log 表的一行。
struct RequestLog {
    std::string request_id;
    std::string request_fingerprint;
    std::uint64_t account_id{0};
    RequestCommand command{RequestCommand::Submit};
    std::optional<std::uint64_t> order_id;
    RequestStatus status{RequestStatus::Pending};
    int response_code{0};
};

class RequestRepository {
public:
    virtual ~RequestRepository() = default;

    virtual bool insert_request(const RequestLog& log) = 0;

    virtual std::optional<RequestLog> get_request(
        const std::string& request_id) const = 0;

    // 更新 order_id/status/response_code。
    virtual bool update_request(const RequestLog& log) = 0;
};

} // namespace matching
