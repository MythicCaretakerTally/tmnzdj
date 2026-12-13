USE matching;

INSERT INTO accounts
    (account_id, cash_available, cash_frozen)
VALUES
    (1, 100000, 0),
    (2, 0, 0);

INSERT INTO positions
    (account_id, symbol, available, frozen)
VALUES
    (2, 'BTC-CNY', 10, 0);