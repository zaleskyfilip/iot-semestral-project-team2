-- 1. Rozšíření domény sensor_mask o DISABLED
ALTER DOMAIN sensor_mask DROP CONSTRAINT sensor_mask_values;
ALTER DOMAIN sensor_mask ADD CONSTRAINT sensor_mask_values
  CHECK (VALUE IN ('ACTIVE', 'MONITOR_ONLY', 'DISABLED'));

-- 2. Rozšíření device_command.action o ENABLE_SERVICE_MODE
ALTER TABLE device_command DROP CONSTRAINT device_command_action_values;
ALTER TABLE device_command ADD CONSTRAINT device_command_action_values
  CHECK (action IN ('SET_MODE', 'TEST_LED', 'TEST_BUZZER', 'ENABLE_SERVICE_MODE'));

-- 3. Doplnění poslední známé baterie do station
ALTER TABLE station
  ADD COLUMN last_battery_pct smallint CHECK (last_battery_pct BETWEEN 0 AND 100);

-- 4. Rozšíření device_config (NOx, prahy, adaptivní uplink, timezone, verzování)
ALTER TABLE device_config
  ADD COLUMN nox_mask sensor_mask NOT NULL DEFAULT 'ACTIVE',
  ADD COLUMN co2_vent_ok integer NOT NULL DEFAULT 600,
  ADD COLUMN lux_min integer NOT NULL DEFAULT 300,
  ADD COLUMN send_interval_sec integer NOT NULL DEFAULT 300,
  ADD COLUMN service_mode_until timestamptz,
  ADD COLUMN timezone_offset_min integer NOT NULL DEFAULT 60,
  ADD COLUMN config_version integer NOT NULL DEFAULT 1,
  ADD COLUMN confirmed_config_version integer NOT NULL DEFAULT 0,
  ADD CONSTRAINT device_config_co2_vent_ok_check CHECK (co2_vent_ok >= 400 AND co2_vent_ok < co2_warn),
  ADD CONSTRAINT device_config_lux_min_check CHECK (lux_min >= 10),
  ADD CONSTRAINT device_config_timezone_check CHECK (timezone_offset_min BETWEEN -720 AND 840);

-- 5. Rozšíření telemetry (NOx, baterie, trigger + povolení NULL pro DISABLED/warmup)
ALTER TABLE telemetry
  ADD COLUMN nox real,
  ADD COLUMN nox_state sensor_state,
  ADD COLUMN battery_pct smallint CHECK (battery_pct BETWEEN 0 AND 100),
  ADD COLUMN trigger text NOT NULL DEFAULT 'periodic'
    CHECK (trigger IN ('periodic', 'service', 'delta', 'offline_sync')),
  ALTER COLUMN co2 DROP NOT NULL,
  ALTER COLUMN voc DROP NOT NULL,
  ALTER COLUMN pm25 DROP NOT NULL,
  ALTER COLUMN temperature DROP NOT NULL,
  ALTER COLUMN humidity DROP NOT NULL,
  ALTER COLUMN light DROP NOT NULL,
  ALTER COLUMN pressure DROP NOT NULL;

-- 6. Tabulka uživatelů pro JWT autentizaci
CREATE TABLE app_user (
  id            uuid PRIMARY KEY DEFAULT uuidv7(),
  email         text UNIQUE NOT NULL,
  password_hash text NOT NULL,
  role          text NOT NULL CHECK (role IN ('USER', 'ADMIN')),
  created_at    timestamptz NOT NULL DEFAULT now()
);

-- 7. Parciální index pro rychlý polling čekajících příkazů
CREATE INDEX IF NOT EXISTS idx_device_command_pending
  ON device_command (station_id)
  WHERE status = 'PENDING';
