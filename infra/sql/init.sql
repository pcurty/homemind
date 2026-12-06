-- HomeMind schema. Works on TimescaleDB (hypertable) and, for local development, on plain PostgreSQL.
-- All `ts` columns hold SIMULATED time (the devices' clock); `received_at` / `created_at` are real time.

DO $$
BEGIN
  IF EXISTS (SELECT 1 FROM pg_available_extensions WHERE name = 'timescaledb') THEN
    CREATE EXTENSION IF NOT EXISTS timescaledb;
  END IF;
END $$;

CREATE TABLE IF NOT EXISTS readings (
  ts          timestamptz      NOT NULL,
  room        text             NOT NULL,
  sensor      text             NOT NULL,
  device_id   text             NOT NULL,
  value       double precision,
  unit        text             NOT NULL,
  received_at timestamptz      NOT NULL DEFAULT now()
);

DO $$
BEGIN
  IF EXISTS (SELECT 1 FROM pg_extension WHERE extname = 'timescaledb') THEN
    -- One chunk per simulated day: at x600 that is a new chunk every 2.4 real minutes.
    PERFORM create_hypertable('readings', 'ts', chunk_time_interval => INTERVAL '1 day', if_not_exists => TRUE);
  ELSE
    CREATE INDEX IF NOT EXISTS readings_ts_idx ON readings (ts DESC);
  END IF;
END $$;

CREATE INDEX IF NOT EXISTS readings_series_idx ON readings (room, sensor, ts DESC);

-- Catalogue of known series, maintained by the gateway, so that the UI never scans `readings` to list them.
CREATE TABLE IF NOT EXISTS sensors (
  room      text        NOT NULL,
  sensor    text        NOT NULL,
  device_id text        NOT NULL,
  unit      text        NOT NULL,
  last_seen timestamptz NOT NULL,
  PRIMARY KEY (room, sensor)
);

-- Ground truth of the anomalies injected by the simulator (used only to evaluate the AI).
CREATE TABLE IF NOT EXISTS truth_events (
  id          text PRIMARY KEY,
  type        text        NOT NULL,
  room        text,
  sensor      text,
  start_ts    timestamptz NOT NULL,
  end_ts      timestamptz,
  details     jsonb       NOT NULL DEFAULT '{}'::jsonb,
  received_at timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS truth_events_start_idx ON truth_events (start_ts DESC);

-- Anomalies detected by the AI service.
CREATE TABLE IF NOT EXISTS alerts (
  id         text PRIMARY KEY,
  type       text        NOT NULL,
  room       text,
  sensor     text,
  start_ts   timestamptz NOT NULL,
  detected_ts timestamptz,
  end_ts     timestamptz,
  score      double precision,
  message    text,
  details    jsonb       NOT NULL DEFAULT '{}'::jsonb,
  created_at timestamptz NOT NULL DEFAULT now(),
  updated_at timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX IF NOT EXISTS alerts_start_idx ON alerts (start_ts DESC);
