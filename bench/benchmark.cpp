// free signals: https://194-242-56-10.sslip.io/m/gh
#include "matching/AsyncMatchingEngine.h"
#include "matching/Ledger.h"
#include "matching/MatchingEngine.h"
#include "matching/MysqlLedger.h"
#include "matching/OrderBook.h"
#include "matching/TradingService.h"
#include "matching/db/MysqlConnection.h"
#include "matching/db/MysqlTransaction.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using matching::AsyncMatchingEngine;
using matching::DurabilityMode;
using matching::Ledger;
using matching::MatchingEngine;
using matching::MysqlConnection;
using matching::MysqlLedger;
using matching::MysqlTransaction;
using matching::Order;
using matching::OrderBook;
using matching::Side;
using matching::SubmitResult;
using matching::TradingService;

using Clock = std::chrono::steady_clock;

// 统一打印成绩单：QPS + P50 / P95 / P99 分位延迟（可选展示合并提交的 MySQL 批量事务数）
static void print_stats(const std::string& title,
                        std::vector<std::uint64_t>& latencies_ns,
                        std::size_t trades,
                        double elapsed_sec,
                        std::uint64_t db_batches = 0) {
    const std::size_t n = latencies_ns.size();
    std::sort(latencies_ns.begin(), latencies_ns.end());
    const double qps = static_cast<double>(n) / elapsed_sec;
    const double p50_us = latencies_ns[n * 50 / 100] / 1000.0;
    const double p95_us = latencies_ns[n * 95 / 100] / 1000.0;
    const double p99_us = latencies_ns[n * 99 / 100] / 1000.0;

    std::cout << "\n======================================================\n"
              << "  " << title << "\n"
              << "======================================================\n"
              << std::fixed << std::setprecision(2)
              << "  Orders   : " << n << " (Trades: " << trades << ")\n";
    if (db_batches > 0) {
        std::cout << "  DB Batch : " << db_batches << " commits (avg "
                  << (static_cast<double>(n) / static_cast<double>(db_batches))
                  << " orders/tx)\n";
    }
    std::cout << "  Time     : " << elapsed_sec * 1000.0 << " ms\n"
              << "  QPS      : " << qps << " ops/sec\n"
              << "  P50 Lat  : " << p50_us << " us (" << p50_us / 1000.0 << " ms)\n"
              << "  P95 Lat  : " << p95_us << " us (" << p95_us / 1000.0 << " ms)\n"
              << "  P99 Lat  : " << p99_us << " us (" << p99_us / 1000.0 << " ms)\n";
}

// 清理压测专用的数据库记录（账号 980001~980040，品种 BENCH-*），不污染正式测试库
static void cleanup_bench_db(MysqlConnection& conn) {
    mysql_query(conn.handle(), "DELETE FROM request_log WHERE request_id LIKE 'bench-%'");
    mysql_query(conn.handle(), "DELETE FROM trades WHERE symbol LIKE 'BENCH-%'");
    mysql_query(conn.handle(), "DELETE FROM orders WHERE symbol LIKE 'BENCH-%'");
    mysql_query(conn.handle(), "DELETE FROM positions WHERE account_id BETWEEN 980001 AND 980040");
    mysql_query(conn.handle(), "DELETE FROM accounts WHERE account_id BETWEEN 980001 AND 980040");
}

// 【第 1 关】纯内存 10 万单压测（无数据库 IO，测 C++ 算法天花板）
static void run_memory_benchmark() {
    constexpr std::size_t kOrderCount = 100000;
    const std::string symbol = "BTC-CNY";

    OrderBook book(symbol);
    Ledger ledger;
    for (std::uint64_t acc = 1001; acc <= 1004; ++acc) {
        ledger.create_account(acc, 1000000000000LL);
        ledger.deposit_position(acc, symbol, 10000000LL);
    }
    TradingService service(book, ledger);

    static constexpr std::int64_t kPrices[3] = {9990, 10000, 10010};
    std::vector<Order> orders;
    orders.reserve(kOrderCount);
    for (std::size_t i = 0; i < kOrderCount; ++i) {
        Order ord{};
        ord.id = i + 1;
        ord.account_id = 1001 + (i % 4);
        ord.side = (i % 2 == 0) ? Side::Sell : Side::Buy;
        ord.price_cents = kPrices[i % 3];
        ord.quantity = 2;
        orders.push_back(ord);
    }

    std::vector<std::uint64_t> latencies_ns;
    latencies_ns.reserve(kOrderCount);
    std::size_t total_trades = 0;

    const auto total_start = Clock::now();
    for (const Order& ord : orders) {
        const auto t0 = Clock::now();
        const auto res = service.submit_limit_order(ord);
        const auto t1 = Clock::now();
        total_trades += res.trades.size();
        latencies_ns.push_back(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
    }
    const auto total_end = Clock::now();
    const double elapsed = std::chrono::duration<double>(total_end - total_start).count();

    print_stats("1. Pure Memory Baseline (1 Thread, 1 Symbol)", latencies_ns, total_trades, elapsed);
}

// 【第 2 关】旧版同步 MySQL 单品种压测（400 单完整逐单事务 fsync）
static void run_mysql_single_benchmark(const char* password) {
    constexpr std::size_t kOrderCount = 400;
    const std::string symbol = "BENCH-SINGLE";

    MysqlConnection setup_conn("localhost", "matching", password, "matching");
    if (!setup_conn.ok()) {
        std::cerr << "MySQL connect failed: " << setup_conn.error() << "\n";
        return;
    }
    cleanup_bench_db(setup_conn);

    {
        MysqlTransaction tx(setup_conn);
        tx.begin();
        MysqlLedger setup_ledger(setup_conn);
        for (std::uint64_t acc = 980001; acc <= 980004; ++acc) {
            setup_ledger.create_account(acc, 1000000000000LL);
            setup_ledger.deposit_position(acc, symbol, 1000000LL);
        }
        tx.commit();
    }

    static constexpr std::int64_t kPrices[3] = {9990, 10000, 10010};
    std::vector<Order> orders(kOrderCount);
    std::vector<std::string> req_ids(kOrderCount);
    std::vector<std::string> cli_ids(kOrderCount);
    for (std::size_t i = 0; i < kOrderCount; ++i) {
        orders[i].id = 9000001 + i;
        orders[i].account_id = 980001 + (i % 4);
        orders[i].side = (i % 2 == 0) ? Side::Sell : Side::Buy;
        orders[i].price_cents = kPrices[i % 3];
        orders[i].quantity = 2;
        req_ids[i] = "bench-s1-req-" + std::to_string(i);
        cli_ids[i] = "bench-s1-cli-" + std::to_string(i);
    }

    MatchingEngine engine("localhost", "matching", password, "matching");
    engine.add_symbol(symbol);

    std::vector<std::uint64_t> latencies_ns;
    latencies_ns.reserve(kOrderCount);
    std::size_t total_trades = 0;

    const auto total_start = Clock::now();
    for (std::size_t i = 0; i < kOrderCount; ++i) {
        const auto t0 = Clock::now();
        const auto res = engine.submit(symbol, orders[i], req_ids[i], cli_ids[i]);
        const auto t1 = Clock::now();
        total_trades += res.trades.size();
        latencies_ns.push_back(static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
    }
    const auto total_end = Clock::now();
    const double elapsed = std::chrono::duration<double>(total_end - total_start).count();

    print_stats("2. Sync MySQL Baseline (1 Thread, 1 Symbol)", latencies_ns, total_trades, elapsed);
    cleanup_bench_db(setup_conn);
}

// 【第 3 关】旧版同步 MySQL 4 品种 4 线程并发压测（每个品种 300 单，共 1200 单并行）
static void run_mysql_multi_symbol_benchmark(const char* password) {
    constexpr std::size_t kSymbols = 4;
    constexpr std::size_t kOrdersPerSymbol = 300;

    MysqlConnection setup_conn("localhost", "matching", password, "matching");
    if (!setup_conn.ok()) {
        return;
    }
    cleanup_bench_db(setup_conn);

    std::vector<std::string> symbols(kSymbols);
    {
        MysqlTransaction tx(setup_conn);
        tx.begin();
        MysqlLedger setup_ledger(setup_conn);
        for (std::size_t s = 0; s < kSymbols; ++s) {
            symbols[s] = "BENCH-M" + std::to_string(s);
            const std::uint64_t base_acc = 980010 + s * 4;
            for (std::uint64_t a = 0; a < 4; ++a) {
                setup_ledger.create_account(base_acc + a, 1000000000000LL);
                setup_ledger.deposit_position(base_acc + a, symbols[s], 1000000LL);
            }
        }
        tx.commit();
    }

    static constexpr std::int64_t kPrices[3] = {9990, 10000, 10010};
    std::vector<std::vector<Order>> orders(kSymbols, std::vector<Order>(kOrdersPerSymbol));
    std::vector<std::vector<std::string>> req_ids(kSymbols, std::vector<std::string>(kOrdersPerSymbol));
    std::vector<std::vector<std::string>> cli_ids(kSymbols, std::vector<std::string>(kOrdersPerSymbol));

    MatchingEngine engine("localhost", "matching", password, "matching");
    for (std::size_t s = 0; s < kSymbols; ++s) {
        engine.add_symbol(symbols[s]);
        const std::uint64_t base_acc = 980010 + s * 4;
        const std::uint64_t base_ord = 9100000 + s * 10000;
        const std::string tag = std::to_string(s) + "-";
        for (std::size_t i = 0; i < kOrdersPerSymbol; ++i) {
            orders[s][i].id = base_ord + i;
            orders[s][i].account_id = base_acc + (i % 4);
            orders[s][i].side = (i % 2 == 0) ? Side::Sell : Side::Buy;
            orders[s][i].price_cents = kPrices[i % 3];
            orders[s][i].quantity = 2;
            req_ids[s][i] = "bench-m" + tag + std::to_string(i);
            cli_ids[s][i] = "bench-mc" + tag + std::to_string(i);
        }
    }

    std::vector<std::vector<std::uint64_t>> thread_latencies(kSymbols);
    std::atomic<std::size_t> total_trades{0};
    std::atomic<int> ready{0};
    std::atomic<bool> start{false};

    std::vector<std::thread> threads;
    for (std::size_t s = 0; s < kSymbols; ++s) {
        thread_latencies[s].reserve(kOrdersPerSymbol);
        threads.emplace_back([&, s]() {
            ready.fetch_add(1);
            while (!start.load()) {
                std::this_thread::yield();
            }
            std::size_t local_trades = 0;
            for (std::size_t i = 0; i < kOrdersPerSymbol; ++i) {
                const auto t0 = Clock::now();
                const auto res = engine.submit(
                    symbols[s], orders[s][i], req_ids[s][i], cli_ids[s][i]);
                const auto t1 = Clock::now();
                local_trades += res.trades.size();
                thread_latencies[s].push_back(static_cast<std::uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
            }
            total_trades.fetch_add(local_trades);
        });
    }

    while (ready.load() < static_cast<int>(kSymbols)) {
        std::this_thread::yield();
    }
    const auto total_start = Clock::now();
    start.store(true);
    for (auto& t : threads) {
        t.join();
    }
    const auto total_end = Clock::now();
    const double elapsed = std::chrono::duration<double>(total_end - total_start).count();

    std::vector<std::uint64_t> all_latencies;
    all_latencies.reserve(kSymbols * kOrdersPerSymbol);
    for (const auto& vec : thread_latencies) {
        all_latencies.insert(all_latencies.end(), vec.begin(), vec.end());
    }

    print_stats("3. Sync MySQL Multi-Symbol (4 Threads, 4 Symbols)",
                all_latencies, total_trades.load(), elapsed);
    cleanup_bench_db(setup_conn);
}

// 【第 4 关】D-013 AsyncMatchingEngine 单品种同步调用 + 全量 flush 落盘压测（10,000 单）
static void run_async_single_benchmark(const char* password) {
    constexpr std::size_t kOrderCount = 10000;
    const std::string symbol = "BENCH-ASYNC-S";

    MysqlConnection setup_conn("localhost", "matching", password, "matching");
    if (!setup_conn.ok()) {
        return;
    }
    cleanup_bench_db(setup_conn);

    {
        MysqlTransaction tx(setup_conn);
        tx.begin();
        MysqlLedger setup_ledger(setup_conn);
        for (std::uint64_t acc = 980001; acc <= 980004; ++acc) {
            setup_ledger.create_account(acc, 1000000000000LL);
            setup_ledger.deposit_position(acc, symbol, 10000000LL);
        }
        tx.commit();
    }

    static constexpr std::int64_t kPrices[3] = {9990, 10000, 10010};
    std::vector<Order> orders(kOrderCount);
    std::vector<std::string> req_ids(kOrderCount);
    std::vector<std::string> cli_ids(kOrderCount);
    for (std::size_t i = 0; i < kOrderCount; ++i) {
        orders[i].id = 9200001 + i;
        orders[i].account_id = 980001 + (i % 4);
        orders[i].side = (i % 2 == 0) ? Side::Sell : Side::Buy;
        orders[i].price_cents = kPrices[i % 3];
        orders[i].quantity = 2;
        req_ids[i] = "bench-as-req-" + std::to_string(i);
        cli_ids[i] = "bench-as-cli-" + std::to_string(i);
    }

    std::vector<std::uint64_t> latencies_ns;
    latencies_ns.reserve(kOrderCount);
    std::size_t total_trades = 0;
    std::uint64_t batches = 0;
    double elapsed = 0.0;

    {
        AsyncMatchingEngine engine("localhost", "matching", password, "matching",
                                   1, 256, DurabilityMode::Async);
        engine.add_symbol(symbol);

        const auto total_start = Clock::now();
        for (std::size_t i = 0; i < kOrderCount; ++i) {
            const auto t0 = Clock::now();
            const auto res = engine.submit(symbol, orders[i], req_ids[i], cli_ids[i]);
            const auto t1 = Clock::now();
            total_trades += res.trades.size();
            latencies_ns.push_back(static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
        }
        // 总耗时严格包含 flush() 全部物理刷入 MySQL 磁盘的时间！
        engine.flush();
        const auto total_end = Clock::now();
        elapsed = std::chrono::duration<double>(total_end - total_start).count();
        batches = engine.committed_db_batches();
    }

    print_stats("4. Async Batch Single-Symbol + Flush (1 Thread, 10k Orders)",
                latencies_ns, total_trades, elapsed, batches);
    cleanup_bench_db(setup_conn);
}

// 【第 5 关】D-013 AsyncMatchingEngine 4 品种 4 线程同步 submit + 全量 flush 落盘压测（20,000 单）
static void run_async_multi_symbol_benchmark(const char* password) {
    constexpr std::size_t kSymbols = 4;
    constexpr std::size_t kOrdersPerSymbol = 5000;

    MysqlConnection setup_conn("localhost", "matching", password, "matching");
    if (!setup_conn.ok()) {
        return;
    }
    cleanup_bench_db(setup_conn);

    std::vector<std::string> symbols(kSymbols);
    {
        MysqlTransaction tx(setup_conn);
        tx.begin();
        MysqlLedger setup_ledger(setup_conn);
        for (std::size_t s = 0; s < kSymbols; ++s) {
            symbols[s] = "BENCH-AM" + std::to_string(s);
            const std::uint64_t base_acc = 980010 + s * 4;
            for (std::uint64_t a = 0; a < 4; ++a) {
                setup_ledger.create_account(base_acc + a, 1000000000000LL);
                setup_ledger.deposit_position(base_acc + a, symbols[s], 10000000LL);
            }
        }
        tx.commit();
    }

    static constexpr std::int64_t kPrices[3] = {9990, 10000, 10010};
    std::vector<std::vector<Order>> orders(kSymbols, std::vector<Order>(kOrdersPerSymbol));
    std::vector<std::vector<std::string>> req_ids(kSymbols, std::vector<std::string>(kOrdersPerSymbol));
    std::vector<std::vector<std::string>> cli_ids(kSymbols, std::vector<std::string>(kOrdersPerSymbol));

    for (std::size_t s = 0; s < kSymbols; ++s) {
        const std::uint64_t base_acc = 980010 + s * 4;
        const std::uint64_t base_ord = 9300000 + s * 20000;
        const std::string tag = std::to_string(s) + "-";
        for (std::size_t i = 0; i < kOrdersPerSymbol; ++i) {
            orders[s][i].id = base_ord + i;
            orders[s][i].account_id = base_acc + (i % 4);
            orders[s][i].side = (i % 2 == 0) ? Side::Sell : Side::Buy;
            orders[s][i].price_cents = kPrices[i % 3];
            orders[s][i].quantity = 2;
            req_ids[s][i] = "bench-am" + tag + std::to_string(i);
            cli_ids[s][i] = "bench-amc" + tag + std::to_string(i);
        }
    }

    std::vector<std::vector<std::uint64_t>> thread_latencies(kSymbols);
    std::atomic<std::size_t> total_trades{0};
    std::uint64_t batches = 0;
    double elapsed = 0.0;

    {
        AsyncMatchingEngine engine("localhost", "matching", password, "matching",
                                   4, 256, DurabilityMode::Async);
        for (std::size_t s = 0; s < kSymbols; ++s) {
            engine.add_symbol(symbols[s]);
        }

        std::atomic<int> ready{0};
        std::atomic<bool> start{false};
        std::vector<std::thread> threads;

        for (std::size_t s = 0; s < kSymbols; ++s) {
            thread_latencies[s].reserve(kOrdersPerSymbol);
            threads.emplace_back([&, s]() {
                ready.fetch_add(1);
                while (!start.load()) {
                    std::this_thread::yield();
                }
                std::size_t local_trades = 0;
                for (std::size_t i = 0; i < kOrdersPerSymbol; ++i) {
                    const auto t0 = Clock::now();
                    const auto res = engine.submit(
                        symbols[s], orders[s][i], req_ids[s][i], cli_ids[s][i]);
                    const auto t1 = Clock::now();
                    local_trades += res.trades.size();
                    thread_latencies[s].push_back(static_cast<std::uint64_t>(
                        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()));
                }
                total_trades.fetch_add(local_trades);
            });
        }

        while (ready.load() < static_cast<int>(kSymbols)) {
            std::this_thread::yield();
        }
        const auto total_start = Clock::now();
        start.store(true);
        for (auto& t : threads) {
            t.join();
        }
        engine.flush();
        const auto total_end = Clock::now();
        elapsed = std::chrono::duration<double>(total_end - total_start).count();
        batches = engine.committed_db_batches();
    }

    std::vector<std::uint64_t> all_latencies;
    all_latencies.reserve(kSymbols * kOrdersPerSymbol);
    for (const auto& vec : thread_latencies) {
        all_latencies.insert(all_latencies.end(), vec.begin(), vec.end());
    }

    print_stats("5. Async Batch Multi-Symbol + Flush (4 Threads, 4 Symbols, 20k Orders)",
                all_latencies, total_trades.load(), elapsed, batches);
    cleanup_bench_db(setup_conn);
}

// 【第 6 & 7 关】模拟 EPOLL 网关异步流水线压测（submit_async）：对比 GroupCommit 强持久模式 vs Async 极速模式
static void run_gateway_pipeline_benchmark(const char* password,
                                           DurabilityMode mode,
                                           std::size_t orders_per_symbol,
                                           const std::string& title,
                                           const std::string& prefix,
                                           std::uint64_t base_order_id) {
    constexpr std::size_t kSymbols = 4;
    const std::size_t total_orders = kSymbols * orders_per_symbol;

    MysqlConnection setup_conn("localhost", "matching", password, "matching");
    if (!setup_conn.ok()) {
        return;
    }
    cleanup_bench_db(setup_conn);

    std::vector<std::string> symbols(kSymbols);
    {
        MysqlTransaction tx(setup_conn);
        tx.begin();
        MysqlLedger setup_ledger(setup_conn);
        for (std::size_t s = 0; s < kSymbols; ++s) {
            symbols[s] = "BENCH-P" + std::to_string(s);
            const std::uint64_t base_acc = 980010 + s * 4;
            for (std::uint64_t a = 0; a < 4; ++a) {
                setup_ledger.create_account(base_acc + a, 1000000000000LL);
                setup_ledger.deposit_position(base_acc + a, symbols[s], 10000000LL);
            }
        }
        tx.commit();
    }

    static constexpr std::int64_t kPrices[3] = {9990, 10000, 10010};
    std::vector<std::vector<Order>> orders(kSymbols, std::vector<Order>(orders_per_symbol));
    std::vector<std::vector<std::string>> req_ids(kSymbols, std::vector<std::string>(orders_per_symbol));
    std::vector<std::vector<std::string>> cli_ids(kSymbols, std::vector<std::string>(orders_per_symbol));

    for (std::size_t s = 0; s < kSymbols; ++s) {
        const std::uint64_t base_acc = 980010 + s * 4;
        const std::uint64_t base_ord = base_order_id + s * 20000;
        const std::string tag = prefix + std::to_string(s) + "-";
        for (std::size_t i = 0; i < orders_per_symbol; ++i) {
            orders[s][i].id = base_ord + i;
            orders[s][i].account_id = base_acc + (i % 4);
            orders[s][i].side = (i % 2 == 0) ? Side::Sell : Side::Buy;
            orders[s][i].price_cents = kPrices[i % 3];
            orders[s][i].quantity = 2;
            req_ids[s][i] = "bench-" + tag + std::to_string(i);
            cli_ids[s][i] = "bench-c-" + tag + std::to_string(i);
        }
    }

    std::vector<std::uint64_t> all_latencies(total_orders, 0);
    std::atomic<std::size_t> total_trades{0};
    std::atomic<std::size_t> completed{0};
    std::mutex done_mtx;
    std::condition_variable done_cv;
    std::uint64_t batches = 0;
    double elapsed = 0.0;

    {
        AsyncMatchingEngine engine("localhost", "matching", password, "matching",
                                   4, 256, mode);
        for (std::size_t s = 0; s < kSymbols; ++s) {
            engine.add_symbol(symbols[s]);
        }

        // 模拟网关合理在途并发窗口（4 线程 * 64 = 256 单在途，刚好喂满 1 个 db_batch_size=256 批次，避免多余排队虚增延迟）
        constexpr int kMaxInflightPerThread = 64;
        std::atomic<int> ready{0};
        std::atomic<bool> start{false};
        std::vector<std::thread> threads;

        for (std::size_t s = 0; s < kSymbols; ++s) {
            threads.emplace_back([&, s]() {
                std::mutex win_mtx;
                std::condition_variable win_cv;
                int inflight = 0;

                ready.fetch_add(1);
                while (!start.load()) {
                    std::this_thread::yield();
                }

                for (std::size_t i = 0; i < orders_per_symbol; ++i) {
                    {
                        std::unique_lock<std::mutex> wlk(win_mtx);
                        win_cv.wait(wlk, [&] { return inflight < kMaxInflightPerThread; });
                        ++inflight;
                    }
                    const std::size_t global_idx = s * orders_per_symbol + i;
                    const auto t0 = Clock::now();
                    engine.submit_async(
                        symbols[s], orders[s][i], req_ids[s][i], cli_ids[s][i],
                        [&, global_idx, t0](SubmitResult res) {
                            const auto t1 = Clock::now();
                            all_latencies[global_idx] = static_cast<std::uint64_t>(
                                std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
                            total_trades.fetch_add(res.trades.size(), std::memory_order_relaxed);

                            {
                                std::lock_guard<std::mutex> wlk(win_mtx);
                                --inflight;
                            }
                            win_cv.notify_one();

                            if (completed.fetch_add(1) + 1 == total_orders) {
                                std::lock_guard<std::mutex> dlk(done_mtx);
                                done_cv.notify_one();
                            }
                        });
                }

                // 重要：等待本线程投出的在途回调全部执行完再销毁栈上的 win_mtx / win_cv！
                std::unique_lock<std::mutex> wlk(win_mtx);
                win_cv.wait(wlk, [&] { return inflight == 0; });
            });
        }

        while (ready.load() < static_cast<int>(kSymbols)) {
            std::this_thread::yield();
        }
        const auto total_start = Clock::now();
        start.store(true);

        for (auto& t : threads) {
            t.join();
        }
        {
            std::unique_lock<std::mutex> dlk(done_mtx);
            done_cv.wait(dlk, [&] { return completed.load() == total_orders; });
        }
        // GroupCommit 模式下回调触发即代表已刷盘；Async 模式下补一次 flush 确保全量落盘公平对比！
        if (mode == DurabilityMode::Async) {
            engine.flush();
        }
        const auto total_end = Clock::now();
        elapsed = std::chrono::duration<double>(total_end - total_start).count();
        batches = engine.committed_db_batches();
    }

    print_stats(title, all_latencies, total_trades.load(), elapsed, batches);
    cleanup_bench_db(setup_conn);
}

int main() {
    run_memory_benchmark();

    const char* password = std::getenv("MATCHING_DB_PASSWORD");
    if (password == nullptr) {
        std::cout << "\n[Tip] Set MATCHING_DB_PASSWORD to run MySQL benchmarks.\n";
        return 0;
    }
    run_mysql_single_benchmark(password);
    run_mysql_multi_symbol_benchmark(password);
    run_async_single_benchmark(password);
    run_async_multi_symbol_benchmark(password);
    run_gateway_pipeline_benchmark(
        password, DurabilityMode::GroupCommit, 5000,
        "6. GroupCommit Gateway Pipeline (4 Threads, 4 Symbols, 20k Orders, Zero Phantom Fill)",
        "gc", 9500000);
    run_gateway_pipeline_benchmark(
        password, DurabilityMode::Async, 10000,
        "7. Async Gateway Pipeline + Flush (4 Threads, 4 Symbols, 40k Orders)",
        "ap", 9700000);
    return 0;
}
