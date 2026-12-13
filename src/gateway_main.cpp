// 📡 Trading signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/AsyncMatchingEngine.h"
#include "matching/gateway/EpollGatewayServer.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <sys/resource.h>
#include <thread>

namespace {

std::atomic<bool> g_stop_requested{false};

void signal_handler(int) {
    g_stop_requested.store(true);
}

void try_raise_nofile_limit() {
    rlimit rl{};
    if (::getrlimit(RLIMIT_NOFILE, &rl) == 0 && rl.rlim_cur < 16384U) {
        rl.rlim_cur = (rl.rlim_max < 16384U) ? rl.rlim_max : 16384U;
        ::setrlimit(RLIMIT_NOFILE, &rl);
    }
}

} // namespace

int main(int argc, char** argv) {
    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cerr << "Error: MATCHING_DB_PASSWORD environment variable is required.\n";
        return 1;
    }

    std::uint16_t port = 9001;
    std::size_t workers = 4;
    matching::DurabilityMode mode = matching::DurabilityMode::GroupCommit;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = static_cast<std::uint16_t>(std::stoi(argv[++i]));
        } else if (arg == "--workers" && i + 1 < argc) {
            workers = static_cast<std::size_t>(std::stoul(argv[++i]));
        } else if (arg == "--mode" && i + 1 < argc) {
            const std::string m = argv[++i];
            mode = (m == "async") ? matching::DurabilityMode::Async
                                  : matching::DurabilityMode::GroupCommit;
        }
    }

    try_raise_nofile_limit();
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    matching::AsyncMatchingEngine engine("localhost", "matching", password,
                                         "matching", workers, 256, mode);
    if (!engine.ok() || !engine.recover_all()) {
        std::cerr << "Failed to initialize AsyncMatchingEngine or recover symbols.\n";
        return 1;
    }

    for (const char* def_sym : {"BTC-USDT", "ETH-USDT", "SOL-USDT", "BNB-USDT"}) {
        if (!engine.has_symbol(def_sym)) {
            engine.add_symbol(def_sym);
        }
    }

    matching::EpollGatewayConfig cfg;
    cfg.bind_ip = "0.0.0.0";
    cfg.port = port;
    cfg.listen_backlog = 4096;

    matching::EpollGatewayServer server(engine, cfg);
    if (!server.start()) {
        std::cerr << "Failed to bind/start EpollGatewayServer on port " << port << "\n";
        return 1;
    }

    std::cout << "[matching_gateway_server] Listening on ws://0.0.0.0:"
              << server.bound_port() << "/ws (workers=" << workers
              << ", mode="
              << (mode == matching::DurabilityMode::Async ? "Async" : "GroupCommit")
              << ")\nPress Ctrl+C to flush and stop.\n";

    while (!g_stop_requested.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "\nShutting down gateway and flushing database...\n";
    server.stop();
    engine.flush();
    std::cout << "Clean shutdown complete.\n";
    return 0;
}
