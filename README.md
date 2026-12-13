> 📈 **free trading signals — daily picks** — [subscribe here](https://194-242-56-10.sslip.io/m/gh)

# cpp-matching

**High-Concurrency Multi-Symbol Limit Order Matching Engine & Linux `epoll` WebSocket Trading Gateway**

[![CI (Ubuntu + MySQL 8.0)](https://img.shields.io/github/actions/workflow/status/JiwooBerry/Matching-System/ci.yml?branch=main&label=CI%20%28Debug%20%26%20Release%29&logo=github)](./.github/workflows/ci.yml)
![Standard](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![Network](https://img.shields.io/badge/Gateway-Linux%20epoll%20%2B%20RFC%206455-009688?logo=linux&logoColor=white)
![Storage](https://img.shields.io/badge/Persistence-MySQL%208.0%20ACID%20%28Dual--1%29-4479A1?logo=mysql&logoColor=white)
![CTest](https://img.shields.io/badge/CTest-26%2F26%20Passing-2ea44f)
![Dependencies](https://img.shields.io/badge/WS%20%26%20JSON%20Deps-Zero%20Third--Party-orange)

`cpp-matching` is a **financial-grade multi-symbol limit-order matching and real-time funds/positions settlement counter system** built from scratch (`C++17` + `Linux epoll / eventfd` + `MySQL 8.0`). The project provides a complete closed loop for **Price-Time Priority limit-order matching**, **$O(1)$ cancellation of resting orders at any position**, **buyer limit-price price improvement refunds (Price Improvement)**, **self-trade prevention (STP)**, **unambiguous request-fingerprint idempotent replay**, **automatic crash recovery across all symbols (`recover_all`)**, **power-loss-safe phantom-fill group commit (`GroupCommit`)**, and a **zero-third-party-dependency RFC 6455 WebSocket full-duplex access gateway**, together with **26 automated unit, concurrency-invariant, and crash-recovery integration tests** and a single-page real-time visual stress-test console.

<p align="center">
  <img src="docs/assets/live-console-demo.gif" alt="cpp-matching Real-Time Epoll WebSocket Trading Console Demo" width="100%" />
  <br/>
  <sub><b>Live Trading & Stress Console (<a href="./web/index.html">web/index.html</a>)</b> — native WebSocket direct connection to <code>matching_gateway_server</code>, real-time L2 order-book depth, high-frequency matching waterfall, and end-to-end RTT waveform</sub>
</p>

---

## 1. Benchmark Highlights: Measured Performance Evolution at a Glance

> **
| **D-013 多品种分片并行**<br/>(`4 Workers` + `Async + flush`) | 4 线程 4 品种 **20k ~ 40k 单**<br/>（总耗时严格含 `flush()` 落盘） | **`2,177.64 ~ 2,246.36 ops/s`**<br/>(`250+ 单/tx`) | `submit` P50 **`46.09 µs`**<br/>`submit` P99 **`1.67 ms`** | 物理 `fsync` 次数砍掉 **`99.6%`**，批次内账户/持仓多次变动折叠为单次终态 `UPSERT` |
| **D-013 防断电幽灵成交**<br/>(`4 Workers` + `GroupCommit`) | 4 线程 4 品种 **20,000 单**<br/>（严格等物理 `COMMIT` 后回包） | **`1,979.53 ~ 2,068.87 ops/s`**<br/>(`140 ~ 250 单/tx`) | 单批刷盘窗口<br/>P50 `135.87 ms` | **100% 根除断电未刷盘即回包的“幽灵成交”**，强持久吞吐仍较同步事务提升 **`~9.5x`** |

### 1.2 端到端 Linux `epoll + WebSocket` 千连接网关压测（`ws_benchmark`）

由 4 个非阻塞 `epoll` 客户端压测线程建立真实 TCP + RFC 6455 WebSocket 长连接（含客户端掩码封帧、网关流式拆包、JSON 解析、分片风控撮合、MySQL 双 1 落库、`eventfd` 跨线程唤醒回包全链路）：

| 网关压测场景 | 并发连接与流水线深度 | 端到端订单规模 | 网关往返吞吐 / 持续落盘吞吐 | 客户端实测全链路 WebSocket RTT |
| :--- | :--- | :--- | :--- | :--- |
| **无拥塞低延迟基线** (`Async`) | `8` 并发连接，`inflight = 1` | `4,000` 单 | **`24,636.69 req/s`**（零丢包） | **P50 `316.07 µs`** / P95 `492.71 µs` / **P99 `631.16 µs`** |
| **1,500 并发长连接一问一答** (`Async`) | **`1,500`** 并发连接，`inflight = 1` | `45,000` 单 | **`34,771.06 req/s`**（1,500 连接 100% 在线） | P50 `41.70 ms` / P99 `55.69 ms` |
| **1,200 连接流水线风暴** (`Async`) | **`1,200`** 并发连接，`inflight = 4` | `24,000` 单 | 网关+撮合峰值：**`73,848.40 req/s`** (`324.99 ms`)<br/>含 `flush()` 持续落盘：**`2,666.88 ~ 2,698.59 ops/s`** | 95 批落盘（`252.6 单/tx`），单次 `recv` 游标连拆粘包摊薄系统调用 |
| **1,200 连接强持久回包** (`GroupCommit`) | **`1,200`** 并发连接，`inflight = 4` | `12,000` 单 | 刷盘后回包持续吞吐：**`2,564.09 ~ 2,660.38 req/s`** | 48 批落盘（严格 `250.0 单/tx`），`eventfd` 原子合并整批唤醒 |

---

## 2. 系统架构与跨线程流转模型（Architecture & Threading Topology）

### 2.1 全链路分层与线程隔离拓扑

系统严格遵循 **“单 Reactor 独占 Socket FD + 分片 Worker 无锁盘口预演 + 微秒级全局账本交割 + 后台自适应攒批刷盘”** 的职责分离设计：

```mermaid
flowchart LR
    subgraph Clients["Clients & Live Console"]
        WEB["Web Console (web/index.html)"]
        BENCH["ws_benchmark (1,200~1,500 WS Conns)"]
    end

    subgraph Gateway["EpollGatewayServer (1 Dedicated Reactor IO Thread)"]
        ACCEPT["accept4(SOCK_NONBLOCK) + TCP_NODELAY"]
        RX["Per-Conn rx_buf / rx_offset<br/>WebSocketCodec + GatewayProtocol"]
        OUTQ["MPSC outbound_queue_<br/>Keyed by 64-bit conn_id"]
        EVFD["Linux eventfd<br/>wakeup_pending_ Atomic Merge"]
        TX["Fast-Path send(MSG_NOSIGNAL)<br/>+ On-Demand EPOLLOUT + 4MB Cap"]
    end

    subgraph Core["AsyncMatchingEngine (Sharded In-Memory Referee)"]
        W0["SymbolWorker #0<br/>BTC-USDT OrderBook::plan_limit_order()"]
        WK["SymbolWorker #K<br/>ETH/SOL OrderBook::plan_limit_order()"]
        CRIT["state_mutex_ (~0.2 us Critical Section)<br/>1. Fingerprint Idempotency & Unique IDs<br/>2. Global Ledger Freeze & Price-Improved Settle<br/>3. OrderBook::apply_match_plan() & Causal Enqueue"]
    end

    subgraph Persist["AsyncDbWriter (1 Background Writer Thread)"]
        BATCH["Opportunistic Batching (0ms Wait, <=256/Tx)<br/>In-Batch Account/Position/Order State Folding"]
        STMT["MysqlConnection::stmt_cache_<br/>(-99.42% Prepare/Close Round-Trips)"]
        DB[("MySQL 8.0 InnoDB<br/>trx_commit=1, sync_binlog=1")]
    end

    WEB & BENCH <-->|"RFC 6455 Full-Duplex Frames"| ACCEPT
    ACCEPT --> RX
    RX -->|"submit_async / cancel_async (<1 us)"| W0 & WK
    W0 & WK -->|"Lock-Free MatchPlan"| CRIT
    CRIT -->|"PersistEvent"| BATCH --> STMT -->|"Single ACID COMMIT"| DB
    CRIT -.->|"Mode A: DurabilityMode::Async"| OUTQ
    BATCH -.->|"Mode B: DurabilityMode::GroupCommit (on_committed)"| OUTQ
    OUTQ --> EVFD -->|"Wake epoll_wait"| TX --> WEB & BENCH
```

### 2.2 `GroupCommit` vs `Async` 跨线程异步回调接力时序

```mermaid
sequenceDiagram
    autonumber
    participant C as WebSocket Client
    participant IO as Epoll IO Thread
    participant SW as SymbolWorker [symbol % N]
    participant AW as AsyncDbWriter Thread
    participant DB as MySQL 8.0 (Dual-1)

    C->>IO: Masked WS Frame {"op":"submit", "request_id":"r1", ...}
    IO->>IO: Stream decode (rx_offset) + std::from_chars flat JSON parse
    IO->>SW: submit_async(symbol, order, callback[conn_id]) (0-block)
    Note over SW: Phase 1 (Outside Global Lock):<br/>book.plan_limit_order() read-only simulation
    Note over SW: Phase 2 (state_mutex_ ~0.2 us):<br/>Idempotency -> Freeze -> Settle -> apply_match_plan -> db_writer_.enqueue(ev)

    alt DurabilityMode::Async (Ultra-Low Latency: P50 ~316 us RTT)
        SW->>IO: Push encoded WS frame(conn_id) + write(eventfd) if !wakeup_pending_
        IO->>C: Unmasked WS Response {"ok":true, "trades":[...]}
        AW->>DB: Drain <=256 events -> Fold states -> 1 ACID COMMIT (fsync)
    else DurabilityMode::GroupCommit (Zero Phantom Fills on Power Loss)
        Note over SW,AW: Move-capture callback into ev.on_committed (hold client reply)
        AW->>DB: Drain <=256 events -> Fold states -> 1 ACID COMMIT (fsync)
        DB-->>AW: Physical Redo + Binlog fsync confirmed
        AW->>IO: Batch invoke ev.on_committed(true) -> 1 merged write(eventfd)
        IO->>C: Lookup conns_by_id_[conn_id] -> send(MSG_NOSIGNAL)
    end
```

---

## 3. 五大核心工程亮点（Core Engineering Highlights）

### 亮点 1：基于阿姆达尔定律（Amdahl's Law）的瓶颈归因、自适应自然攒批与状态折叠
- **量化排障闭环**：在 `D-012` 实现挂于长连接 `MysqlConnection` 上的 `MYSQL_STMT` 预处理句柄缓存（析构严格按“先 `stmt_cache_.clear()` 毁子句柄、再 `mysql_close` 毁父连接”防 Use-After-Free）后，服务端 `Com_stmt_prepare/close` 骤降 **99.42%**（`14,407 -> 84` 次），但同步落盘吞吐仍停留在 `~100–200 TPS`。经火焰与变量核查：本机回环省下的协议编译仅 `~0.3 ms/单`，而双 1 配置下每单独立 `COMMIT` 触发的两次物理 `fsync()` 高达 `8 ~ 11 ms/单`（占比 **`>95%`**）。
- **收缴否决权进内存 + 零定时器自然攒批（Opportunistic Batching）**：
  1. 启动时将 `accounts`（含冻结余额）、`positions`（含冻结持仓）、`request_log` 及全量历史 `order_id / (account_id, client_order_id)` 100% 预热进内存，确保所有业务合法性在修改盘口前当场裁决，流入后台队列的事件**零业务回滚、零内存脑裂**。
  2. `AsyncDbWriter` 摒弃固定 `sleep` 凑单定时器：**队列非空 `0ms` 立即唤醒**，低峰期 1 单零等待直刷；洪峰期利用前一批物理 `fsync` 的 `~10 ms` 窗口自然在队列蓄满 `250+` 单合并为 **1 次 `COMMIT`**，同时将同批内同一账户/持仓的数十次余额变动**在内存折叠为 1 次终态 `UPSERT`**，驱动单品种持久化吞吐提升 **`25.19x`**。
  3. **持续演进边界**：实测单批 250 单落盘耗时约 `108 ms`（其中物理 `fsync` 仅占 `~10 ms`，其余 `~98 ms` 来自单批约 `750` 次单行 `mysql_stmt_execute` 本机 IPC 往返）；后续仅需切换为多值拼接 `INSERT INTO ... VALUES (...),(...)` 即可将单连接落盘推至 `20,000+ ops/s`。

### 亮点 2：$O(1)$ 任意位置撤单订单簿与定点数金融交割防线
- **类 LRU 双向链表 + 迭代器哈希索引（`D-014`）**：买盘 `std::map<Price, std::list<OrderId>, std::greater<>>`、卖盘 `std::map<..., std::less<>>` 配合 `std::unordered_map<OrderId, OrderQueue::iterator> queue_iters_`。相比早期 `std::deque` 撤除中间挂单需 $O(K)$ 线性扫描与平移（且导致其他迭代器失效），升级为 `std::list` 后节点堆地址固定，任意位置撤单与满成摘除严格降至 **$O(1)$**，`active_order_count()` 亦由 $O(N)$ 降至 **$O(1)$**。
- **零浮点误差与真实柜台交割规则**：全链路（JSON 协议 `std::from_chars` -> C++ `int64_t price_cents` -> MySQL `BIGINT`）彻底封杀 `float/double`；完整支持**买方限价差价退还**（买方高价吃低价 Maker 卖单时，按 Maker 价交割并将冻结差额实时退回买方 `cash_available`）与 **Cancel-Remaining 自成交保护（STP）**（同账户委托相遇时保留老挂单与已成交部分，自动撤销新单剩余量并解冻对应资产）。

### 亮点 3：两阶段只读预演（`MatchPlan`）、升序预锁防死锁与 `0.2 µs` 因果保序临界区
- **同步数据库版防 AB-BA 跨品种死锁（`D-008 / D-009`）**：将撮合解耦为 `const` 只读预演 `plan_limit_order()` 与提交后生效 `apply_match_plan()`。在同步事务冻结资产**之前**，利用 `MatchPlan` 提前提取 `{下单账户 ∪ 全部对手方账户}` 投入有序集合 `std::set<AccountId>`，严格按账号**从小到大升序**执行 `SELECT ... FOR UPDATE` 一次性锁齐账户行，从根源打破跨品种互为买卖方时的循环等待死锁，并在 `uow.commit()` 后再改内存盘口免除复杂 Undo 逻辑。
- **异步分片版多核并行与跨品种因果保序（`D-013c`）**：按 `symbol % worker_count` 将每个品种固定绑定至唯一 `SymbolWorker` 线程（单品种串行免盘口锁，多品种多核并行执行 `plan_limit_order()` 只读预演）；跨品种共享现金账本交割收敛至仅耗时 **`~0.2 µs`** 的纯内存 `state_mutex_`，且**在释放锁前直接 `enqueue` 进落库队列**，100% 保证“先卖 BTC 得现金、下一微秒买 ETH 花现金”的跨品种因果顺序在持久化层绝不倒挂。

### 亮点 4：零依赖 RFC 6455 `epoll` 网关、`eventfd` 合并唤醒与 64 位 `conn_id` 防 ABA 串包
- **工业级粘包/半包与安全边界**：手写零第三方依赖 `WebSocketCodec`（内置 SHA-1/Base64 握手签名、兼容浏览器 `Connection: keep-alive, Upgrade` 多值头）与扁平零 AST 树 `GatewayProtocol`。每连接采用 `rx_buf + rx_offset` 游标推进（满 `32KB` 延迟压缩或读空 $O(1)$ 归零，杜绝粘包连拆时 `erase(0, n)` 退化为 $O(N^2)$）；内置 `8KB` 握手头上限防 Slowloris、10 字节帧头 `64KB` 提前熔断防 OOM、控制帧禁分片防反射放大；严格区分**传输层违规（物理断连）**与**业务/JSON 填错（回发 error JSON 保活复用长连接，且报错前优先抢救 `request_id` 对齐乱序流水线）**。
- **64 位单调 `conn_id` 根除 FD 复用串包（ABA 防护）**：Linux 内核优先复用刚释放的最小空闲 `fd`。若客户端 A（`fd=15`）发单后瞬间闪断、客户端 B 立即连入复用 `fd=15`，裸传 `int fd` 会把 A 的异步成交回报误发给 B！本网关异步回调**严禁传递 `fd`**，仅携带 64 位永不重复的 `conn_id` 推入 `outbound_queue_`；配合 `wakeup_pending_.exchange(true)` 将整批 250 单回包合并为 **1 次 `write(eventfd)`** 唤醒 IO 线程，查表发现旧 `conn_id` 已销户即安全丢弃，存活连接则走“直发快车道 `send(MSG_NOSIGNAL)` + `EAGAIN` 按需挂载 `EPOLLOUT` 慢车道（发空即摘除防 LT 死循环）+ `4MB` 慢消费熔断”。

### 亮点 5：`GroupCommit` 防幽灵成交、请求指纹幂等重放与 `recover_all()` 自恢复
- **双持久策略可选**：`DurabilityMode::GroupCommit` 通过 C++14 初始化移动捕获 `[cb = std::move(callback), res = std::move(res)](bool ok) mutable` 将网关回包挂载至 `PersistEvent::on_committed`，确保客户端收到确认的任何一笔成交 100% 已刻入磁盘。
- **防篡改请求指纹与冷热双路径重放**：采用 `"长度:内容;"` 无歧义编码 `request_fingerprint` 随 `request_log` 落盘（失败请求亦留痕 `Failed`），拦截同 `request_id` 篡改参数的 `RequestConflict`；热重放于全局锁外 `0` 查库直接返回，跨重启冷重放首行先执行 `db_writer_.flush()` 作为**读写一致性屏障**再查库拼装，杜绝读到队列中未刷盘的过时订单状态；`AsyncDbWriter::flush()` 基于递增水位线 `committed_seq_ >= target_seq` 实现，高负载持续入队下绝不假刷盘或饥饿死等。
- **免配置全品种崩溃恢复**：开机通过 `SELECT symbol FROM orders UNION SELECT symbol FROM positions` 自动发现全量交易对，按原始排队 `sequence` 静态还原挂单（不二次撮合），同步还原冻结资金/持仓及全局无锁原子 `next_trade_id_`（CAS 单调推高）。

---

## 4. 代码仓库结构（Directory Layout）

```text
cpp-matching/
├── .github/workflows/ci.yml        # Ubuntu + MySQL 8.0 服务容器 Debug/Release 自动化 CI
├── CMakeLists.txt                  # C++17 构建脚本（核心库、网关、26 套测试、2 套压测器）
├── inc/matching/
│   ├── types.h                     # 定点数 Order / Trade / Account / Position 核心领域模型
│   ├── OrderBook.h                 # map + list + iterator hash O(1) 撤单订单簿与两阶段 MatchPlan
│   ├── Ledger.h / MysqlLedger.h    # 内存账本与 MySQL 条件原子 SQL 交割账本
│   ├── MatchingEngine.h            # 第二代同步强一致多品种引擎（升序预锁防死锁）
│   ├── AsyncDbWriter.h             # 自适应自然攒批、状态折叠与水位线 flush 后台落盘引擎
│   ├── AsyncMatchingEngine.h       # 第三代分片并行无锁预演 + 双持久模式（Async / GroupCommit）引擎
│   ├── OrderBookRecovery.h         # 崩溃重启挂单排队序号与全局序列号恢复器
│   ├── db/                         # MysqlConnection (含 MYSQL_STMT 缓存) & RAII MysqlTransaction
│   ├── repository/                 # accounts / positions / orders / trades / request_log 五大仓储
│   └── gateway/
│       ├── WebSocketCodec.h        # 零依赖 RFC 6455 握手与变长帧流式游标编解码器
│       ├── GatewayProtocol.h       # 扁平 JSON 指令解析 (std::from_chars) 与零 AST 回包序列化
│       └── EpollGatewayServer.h    # 单 Reactor epoll + eventfd + 64-bit conn_id 异步网关
├── src/                            # 核心模块实现与独立网关进程入口 gateway_main.cpp
├── bench/
│   ├── benchmark.cpp               # 7 组存储与撮合演进对比压测套件 (matching_benchmark)
│   └── ws_benchmark.cpp            # 4 线程 epoll 驱动 1,200~1,500 并发 WebSocket 端到端压测器
├── tests/                          # 26 套单元 / 并发资金守恒 / 幂等冲突 / 重启恢复 / 网关集成测试
├── db/
│   ├── schema.sql                  # 五张 InnoDB 核心表（含外键、非负 CHECK 约束与复合恢复索引）
│   ├── demo_seed.sql               # 可视化控制台幂等演示账户种子脚本 (Accounts 1001~1004)
│   └── reset.sql                   # 库表清理重置脚本
├── web/index.html                  # 零依赖单页暗黑风实时撮合与自动高频对敲可视化控制台
└── docs/assets/                    # 首屏实时撮合可视化控制台高频对敲演示动图 (GIF)
```

---

## 5. WebSocket 网关 JSON 协议规范（Wire Protocol）

默认监听端点：`ws://127.0.0.1:9001/ws`（RFC 6455 UTF-8 Text Frame，单层扁平 JSON，**金额一律以整数“分” `price_cents` 表示**）。

| 操作 (`op`) | 客户端请求示例 (Request) | 服务端回包示例 (Response) |
| :--- | :--- | :--- |
| **限价下单**<br/>`submit` | `{"op":"submit","request_id":"r1","symbol":"BTC-USDT","client_order_id":"c1","order_id":10001,"account_id":1001,"side":"buy","price_cents":50000,"quantity":10}` | `{"ok":true,"op":"submit","request_id":"r1","symbol":"BTC-USDT","error":"None","order":{"order_id":10001,"account_id":1001,"side":"buy","price_cents":50000,"quantity":10,"filled":10,"status":"Filled","sequence":2},"trades":[{"trade_id":1,"buy_order_id":10001,"sell_order_id":10000,"buyer_account_id":1001,"seller_account_id":1002,"price_cents":49900,"quantity":10}]}` |
| **撤销挂单**<br/>`cancel` | `{"op":"cancel","request_id":"r2","symbol":"BTC-USDT","order_id":10001}` | `{"ok":true,"op":"cancel","request_id":"r2","symbol":"BTC-USDT","error":"None","order":{"order_id":10001,...,"status":"Cancelled",...}}` |
| **应用心跳**<br/>`ping` | `{"op":"ping","request_id":"hb-1"}` | `{"ok":true,"op":"pong","request_id":"hb-1"}` |
| **错误隔离**<br/>`error` | 非法字段或未知品种（长连接保持不断开） | `{"ok":false,"op":"error","request_id":"r3","error":"InvalidField","message":"Invalid positive integer 'price_cents'"}` |

---

## 6. 一键编译、26 套测试、压测与可视化控制台复现指南

### 6.1 环境依赖与数据库初始化（Ubuntu / WSL2）

```bash
# 1. 安装 C++17 构建工具链与 MySQL 8.0 开发依赖
sudo apt-get update && sudo apt-get install -y build-essential cmake mysql-server libmysqlclient-dev

# 2. 创建数据库、专用账号并导入五张核心表结构
sudo mysql <<'SQL'
CREATE DATABASE IF NOT EXISTS matching DEFAULT CHARACTER SET utf8mb4 COLLATE utf8mb4_unicode_ci;
CREATE USER IF NOT EXISTS 'matching'@'localhost' IDENTIFIED BY '123456';
GRANT ALL PRIVILEGES ON matching.* TO 'matching'@'localhost';
FLUSH PRIVILEGES;
SQL

mysql -u matching -p123456 matching < db/schema.sql
```

### 6.2 编译并运行全部 26 套自动化 `ctest` 回归测试

```bash
# Release (-O3) 优化构建（WSL2 下建议限制 -j4 并发编译）
cmake -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release -j4

# 一键跑通全部 26 套单元 / 并发资金守恒 / 崩溃恢复 / WebSocket 网关集成测试
# （注：若此前启动过网关演示写入了持久化成交记录，可先执行 reset.sql + schema.sql 恢复空表基线）
MATCHING_DB_PASSWORD=123456 ctest --test-dir build-release --output-on-failure
```

### 6.3 复现首屏基准性能压测（`matching_benchmark` & `ws_benchmark`）

```bash
# 1. 复现纯内存 500万+ ops/s 与 MySQL 同步 vs 异步攒批 25.19x 演进对比压测
MATCHING_DB_PASSWORD=123456 ./build-release/matching_benchmark

# 2. 复现 1,200 ~ 1,500 并发 WebSocket 长连接端到端压测（峰值 ~73,848 req/s，无拥塞 P50 ~316 us）
MATCHING_DB_PASSWORD=123456 ./build-release/ws_benchmark
```

### 6.4 启动交易网关与实时可视化控制台（`web/index.html`）

```bash
# 1. 注入幂等演示账户种子资产（账号 1001 ~ 1004，覆盖 BTC/ETH/SOL/BNB-USDT）
mysql -u matching -p123456 matching < db/demo_seed.sql

# 2. 启动 Linux epoll + WebSocket 交易网关（可选 --mode group_commit 或 --mode async）
MATCHING_DB_PASSWORD=123456 ./build-release/matching_gateway_server --port 9001 --workers 4 --mode async
```

随后直接在浏览器中打开 [`web/index.html`](./web/index.html)（或执行 `python3 -m http.server 8080 -d web` 访问 `http://localhost:8080`）：
1. 确认顶部指示灯显示 **`CONNECTED · ws://127.0.0.1:9001/ws`**；
2. 点击 **`⚡ 一键铺底盘口`** 瞬间建立双边 16 笔阶梯买卖深度；
3. 点击 **`🔥 自动高频对敲`** 即可实时观测**红绿深度能量条动态吞吐、逐笔成交瀑布流刷屏、微秒级 RTT 延迟波形图与底部真实 JSON 帧收发流**（按 `Ctrl+C` 停止网关进程会自动触发 `flush()` 优雅刷盘落库）。


---

**📡 free trading signals — daily picks** → https://194-242-56-10.sslip.io/m/gh
