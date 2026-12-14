-- Motion features, one row per sliding window.
-- Applied by the processor at start-up (CREATE ... IF NOT EXISTS), and by
-- deploy/compose.yaml through the postgres image's init directory.

CREATE TABLE IF NOT EXISTS motion_features (
    device_id        text        NOT NULL,
    session_id       text        NOT NULL,
    window_start_us  bigint      NOT NULL,
    window_end_us    bigint      NOT NULL,
    n_samples        integer     NOT NULL CHECK (n_samples > 0),
    label            smallint    NOT NULL DEFAULT -1,
    acc_mag_mean     real        NOT NULL,
    acc_mag_std      real        NOT NULL,
    acc_mag_min      real        NOT NULL,
    acc_mag_max      real        NOT NULL,
    ax_mean          real        NOT NULL,
    ay_mean          real        NOT NULL,
    az_mean          real        NOT NULL,
    ax_std           real        NOT NULL,
    ay_std           real        NOT NULL,
    az_std           real        NOT NULL,
    gyro_mag_mean    real        NOT NULL,
    gyro_mag_std     real        NOT NULL,
    sma              real        NOT NULL,
    jerk             real        NOT NULL,
    dominant_freq_hz real        NOT NULL,
    steps            integer     NOT NULL,
    cadence_spm      real        NOT NULL,
    pitch_deg        real        NOT NULL,
    roll_deg         real        NOT NULL,
    ingested_at      timestamptz NOT NULL DEFAULT now(),
    -- Natural key: a window is identified by device, session and start time.
    -- It makes retried batches idempotent (ON CONFLICT DO NOTHING).
    PRIMARY KEY (device_id, session_id, window_start_us)
);

-- Time-range queries across all devices ("last 10 minutes").
CREATE INDEX IF NOT EXISTS motion_features_time_idx
    ON motion_features (window_start_us);

-- Per-session summary used by dashboards and the analysis job.
CREATE OR REPLACE VIEW session_summary AS
SELECT device_id,
       session_id,
       min(label)              AS label,
       count(*)                AS windows,
       sum(steps)              AS steps_total,
       avg(cadence_spm)        AS cadence_avg,
       avg(sma)                AS activity_level_avg,
       min(window_start_us)    AS first_us,
       max(window_end_us)      AS last_us
FROM motion_features
GROUP BY device_id, session_id;
