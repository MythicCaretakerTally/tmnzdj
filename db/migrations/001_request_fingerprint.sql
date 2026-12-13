USE matching;

ALTER TABLE request_log
    ADD COLUMN request_fingerprint VARCHAR(512)
        CHARACTER SET ascii COLLATE ascii_bin
        NOT NULL DEFAULT ''
        AFTER request_id;
