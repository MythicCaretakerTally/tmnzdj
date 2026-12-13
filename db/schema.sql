USE matching;

SET NAMES utf8mb4;
SET time_zone = '+00:00';

-- accounts

CREATE TABLE accounts(
    account_id BIGINT UNSIGNED NOT NULL,
    cash_available BIGINT NOT NULL DEFAULT 0,
    cash_frozen BIGINT NOT NULL DEFAULT 0,
    created_at DATETIME(6) NOT NULL DEFAULT CURRENT_TIMESTAMP(6),
    updated_at DATETIME(6) NOT NULL DEFAULT CURRENT_TIMESTAMP(6) ON UPDATE CURRENT_TIMESTAMP(6),

    PRIMARY KEY(account_id),
    CONSTRAINT chk_accounts_cash_available
        CHECK(cash_available>=0),
    CONSTRAINT chk_accounts_cash_frozen
        CHECK(cash_frozen>=0)
)ENGINE = InnoDB
 DEFAULT CHARSET = utf8mb4
 COLLATE=utf8mb4_unicode_ci;
-- 这里的collate是比较规则 当前规则是忽略大小写

CREATE TABLE positions(
    account_id  BIGINT UNSIGNED NOT NULL,
    symbol      VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    available   BIGINT NOT NULL DEFAULT 0,
    frozen      BIGINT NOT NULL DEFAULT 0,

    PRIMARY KEY (account_id, symbol),

    CONSTRAINT fk_positions_account FOREIGN KEY (account_id) REFERENCES accounts(account_id) ON UPDATE RESTRICT ON DELETE RESTRICT,

    CONSTRAINT chk_positions_available
        CHECK (available >= 0),
    CONSTRAINT chk_positions_frozen
        CHECK (frozen >= 0)
)ENGINE=InnoDB
  DEFAULT CHARSET=utf8mb4
  COLLATE=utf8mb4_unicode_ci;


-- orders：订单
-- 一行 = 一笔订单
-- side:   0=Buy, 1=Sell
-- status: 0=New, 1=PartiallyFilled, 2=Filled,
--         3=Cancelled, 4=Rejected
CREATE TABLE orders(
    order_id BIGINT UNSIGNED NOT NULL,
    account_id BIGINT UNSIGNED NOT NULL,
    client_order_id  VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    symbol VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    side TINYINT NOT NULL,
    price_cents BIGINT NOT NULL,
    quantity BIGINT NOT NULL,
    filled BIGINT NOT NULL DEFAULT 0,
    status TINYINT NOT NULL DEFAULT 0,
    sequence BIGINT UNSIGNED NOT NULL,
    created_at       DATETIME(6) NOT NULL DEFAULT CURRENT_TIMESTAMP(6),
    updated_at       DATETIME(6) NOT NULL DEFAULT CURRENT_TIMESTAMP(6)
                     ON UPDATE CURRENT_TIMESTAMP(6),

    PRIMARY KEY (order_id),
    -- 同一个账户下，客户端订单号不能重复
    UNIQUE KEY uk_orders_account_client (account_id,client_order_id),

    -- 同一个品种下 入队序号不重复
    UNIQUE KEY uk_orders_symbol_sequence(symbol,sequence),

    -- 查历史订单的索引
    KEY idx_orders_account_created (account_id,created_at,order_id),

    -- 查当前委托 账户＋状态＋时间
     KEY idx_orders_account_status_created(account_id, status, created_at, order_id),
    
     -- 重启重建 OrderBook：按品种 + 状态 + 序号
    KEY idx_orders_symbol_status_sequence(symbol, status, sequence),

     CONSTRAINT fk_orders_account
        FOREIGN KEY (account_id)
        REFERENCES accounts (account_id)
        ON UPDATE RESTRICT
        ON DELETE RESTRICT,

    CONSTRAINT chk_orders_side
        CHECK (side IN (0, 1)),
    CONSTRAINT chk_orders_status
        CHECK (status IN (0, 1, 2, 3, 4)),
    CONSTRAINT chk_orders_price
        CHECK (price_cents > 0),
    CONSTRAINT chk_orders_quantity
        CHECK (quantity > 0),
    CONSTRAINT chk_orders_filled
        CHECK (filled >= 0 AND filled <= quantity),
    CONSTRAINT chk_orders_sequence
        CHECK (sequence > 0)
)ENGINE=InnoDB
  DEFAULT CHARSET=utf8mb4
  COLLATE=utf8mb4_unicode_ci;

  -- =========================================================
-- trades：成交
-- 一行 = 一次成交
-- =========================================================
CREATE TABLE trades (
    trade_id           BIGINT UNSIGNED NOT NULL,
    buy_order_id       BIGINT UNSIGNED NOT NULL,
    sell_order_id      BIGINT UNSIGNED NOT NULL,
    buyer_account_id   BIGINT UNSIGNED NOT NULL,
    seller_account_id  BIGINT UNSIGNED NOT NULL,
    symbol             VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    price_cents        BIGINT NOT NULL,
    quantity           BIGINT NOT NULL,
    created_at         DATETIME(6) NOT NULL DEFAULT CURRENT_TIMESTAMP(6),

    PRIMARY KEY (trade_id),

    KEY idx_trades_buy_order (buy_order_id),
    KEY idx_trades_sell_order (sell_order_id),

    KEY idx_trades_buyer_created
        (buyer_account_id, created_at, trade_id),
    KEY idx_trades_seller_created
        (seller_account_id, created_at, trade_id),
    KEY idx_trades_symbol_created
        (symbol, created_at, trade_id),

    CONSTRAINT fk_trades_buy_order
        FOREIGN KEY (buy_order_id)
        REFERENCES orders (order_id)
        ON UPDATE RESTRICT
        ON DELETE RESTRICT,

    CONSTRAINT fk_trades_sell_order
        FOREIGN KEY (sell_order_id)
        REFERENCES orders (order_id)
        ON UPDATE RESTRICT
        ON DELETE RESTRICT,

    CONSTRAINT fk_trades_buyer_account
        FOREIGN KEY (buyer_account_id)
        REFERENCES accounts (account_id)
        ON UPDATE RESTRICT
        ON DELETE RESTRICT,

    CONSTRAINT fk_trades_seller_account
        FOREIGN KEY (seller_account_id)
        REFERENCES accounts (account_id)
        ON UPDATE RESTRICT
        ON DELETE RESTRICT,

    CONSTRAINT chk_trades_accounts
        CHECK (buyer_account_id <> seller_account_id),
    CONSTRAINT chk_trades_orders
        CHECK (buy_order_id <> sell_order_id),
    CONSTRAINT chk_trades_price
        CHECK (price_cents > 0),
    CONSTRAINT chk_trades_quantity
        CHECK (quantity > 0)
) ENGINE=InnoDB
  DEFAULT CHARSET=utf8mb4
  COLLATE=utf8mb4_unicode_ci;


-- =========================================================
-- request_log：幂等请求记录
-- 一行 = 一次 API 请求
-- command_type: 1=submit, 2=cancel
-- status:       0=PENDING, 1=DONE, 2=FAILED
-- =========================================================
CREATE TABLE request_log (
    request_id      VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    request_fingerprint VARCHAR(512)
        CHARACTER SET ascii COLLATE ascii_bin
        NOT NULL DEFAULT '',
    account_id      BIGINT UNSIGNED NOT NULL,
    command_type    TINYINT NOT NULL,
    order_id        BIGINT UNSIGNED NULL,
    status          TINYINT NOT NULL DEFAULT 0,
    response_code   INT NOT NULL DEFAULT 0,
    created_at      DATETIME(6) NOT NULL DEFAULT CURRENT_TIMESTAMP(6),

    PRIMARY KEY (request_id),

    KEY idx_request_log_account_created (account_id, created_at),

    CONSTRAINT chk_request_log_command
        CHECK (command_type IN (1, 2)),
    CONSTRAINT chk_request_log_status
        CHECK (status IN (0, 1, 2))
) ENGINE=InnoDB
  DEFAULT CHARSET=utf8mb4
  COLLATE=utf8mb4_unicode_ci;