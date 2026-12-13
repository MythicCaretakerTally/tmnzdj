// 📡 Signals → https://194-242-56-10.sslip.io/m/gh
#include "matching/db/MysqlConnection.h"
#include "matching/repository/MysqlRequestRepository.h"

#include <cstdlib>
#include <iostream>

using matching::MysqlConnection;
using matching::MysqlRequestRepository;
using matching::RequestCommand;
using matching::RequestLog;
using matching::RequestStatus;

static int g_failures = 0;

#define CHECK(cond)                                                        \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::cerr << "CHECK failed: " #cond << " at " << __FILE__      \
                      << ":" << __LINE__ << "\n";                          \
            ++g_failures;                                                  \
        }                                                                  \
    } while (0)

int main() {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "MATCHING_DB_PASSWORD is not set\n";
        return 1;
    }

    MysqlConnection conn("localhost", "matching", password, "matching");
    if (!conn.ok()) {
        return 1;
    }

    mysql_query(conn.handle(),
                "DELETE FROM request_log "
                "WHERE request_id = 'req-fingerprint-roundtrip'");

    MysqlRequestRepository requests(conn);

    RequestLog log;
    log.request_id = "req-fingerprint-roundtrip";
    log.request_fingerprint = "v1;submit;10:970001;";
    log.account_id = 970001;
    log.command = RequestCommand::Submit;
    log.order_id = 770001;
    log.status = RequestStatus::Done;
    log.response_code = 0;

    CHECK(requests.insert_request(log));

    const auto stored = requests.get_request(log.request_id);
    CHECK(stored.has_value());
    if (stored) {
        CHECK(stored->request_id == log.request_id);
        CHECK(stored->request_fingerprint == log.request_fingerprint);
        CHECK(stored->account_id == log.account_id);
        CHECK(stored->command == log.command);
        CHECK(stored->order_id.has_value());
        if (stored->order_id) {
            CHECK(*stored->order_id == 770001);
        }
        CHECK(stored->status == RequestStatus::Done);
        CHECK(stored->response_code == 0);
    }

    mysql_query(conn.handle(),
                "DELETE FROM request_log "
                "WHERE request_id = 'req-fingerprint-roundtrip'");

    if (g_failures == 0) {
        std::cout << "ALL MYSQL REQUEST FINGERPRINT PERSISTENCE TESTS PASSED\n";
        return 0;
    }
    return 1;
}
