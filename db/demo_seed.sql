-- db/demo_seed.sql
-- 项目意义：为 matching_gateway_server + web/index.html 可视化控制台准备开箱即用的演示账户与四品种初始资产。
-- 并发与测试隔离：固定使用 1001 ~ 1004 演示账户段，与 ctest 自动化测试使用的 900001+ 账号段完全正交隔离；
-- 支持反复重跑（ON DUPLICATE KEY UPDATE 幂等抬升可用余额，不破坏已有活跃挂单冻结约束）。

USE matching;

INSERT INTO accounts (account_id, cash_available, cash_frozen)
VALUES
    (1001, 50000000000, 0), -- 5 亿元（单位：分），主力演示账户 Alpha (Maker / Buyer / Seller)
    (1002, 50000000000, 0), -- 5 亿元（单位：分），主力演示账户 Beta  (Taker / Buyer / Seller)
    (1003, 50000000000, 0), -- 5 亿元（单位：分），高频自动对敲做市账户 MM-1
    (1004, 50000000000, 0)  -- 5 亿元（单位：分），高频自动对敲做市账户 MM-2
ON DUPLICATE KEY UPDATE
    cash_available = GREATEST(cash_available, VALUES(cash_available));

INSERT INTO positions (account_id, symbol, available, frozen)
VALUES
    (1001, 'BTC-USDT', 1000000, 0),
    (1001, 'ETH-USDT', 1000000, 0),
    (1001, 'SOL-USDT', 1000000, 0),
    (1001, 'BNB-USDT', 1000000, 0),
    (1002, 'BTC-USDT', 1000000, 0),
    (1002, 'ETH-USDT', 1000000, 0),
    (1002, 'SOL-USDT', 1000000, 0),
    (1002, 'BNB-USDT', 1000000, 0),
    (1003, 'BTC-USDT', 1000000, 0),
    (1003, 'ETH-USDT', 1000000, 0),
    (1003, 'SOL-USDT', 1000000, 0),
    (1003, 'BNB-USDT', 1000000, 0),
    (1004, 'BTC-USDT', 1000000, 0),
    (1004, 'ETH-USDT', 1000000, 0),
    (1004, 'SOL-USDT', 1000000, 0),
    (1004, 'BNB-USDT', 1000000, 0)
ON DUPLICATE KEY UPDATE
    available = GREATEST(available, VALUES(available));
