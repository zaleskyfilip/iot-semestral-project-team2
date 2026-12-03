const { pool } = require('../db');

function toConfig(row) {
  return {
    id: row.id,
    stationId: row.station_id,
    operatingMode: row.operating_mode,
    masks: {
      co2: row.co2_mask,
      voc: row.voc_mask,
      pm25: row.pm25_mask,
      temperature: row.temperature_mask,
      humidity: row.humidity_mask,
      light: row.light_mask,
      pressure: row.pressure_mask,
      nox: row.nox_mask,
    },
    thresholds: {
      co2Warn: row.co2_warn,
      co2Crit: row.co2_crit,
      co2VentOk: row.co2_vent_ok,
      luxMin: row.lux_min,
    },
    schedule: row.schedule,
    sendIntervalSec: row.send_interval_sec,
    serviceModeUntil: row.service_mode_until,
    timezoneOffsetMin: row.timezone_offset_min,
    configVersion: row.config_version,
    confirmedConfigVersion: row.confirmed_config_version,
    updatedAt: row.updated_at,
  };
}

// Whole seconds left in service mode. 0 when inactive or already expired.
function toDownlinkConfig(config) {
  const until = config.serviceModeUntil ? new Date(config.serviceModeUntil).getTime() : NaN;
  const remainingMs = until - Date.now();
  const serviceModeRemainingSec =
    Number.isFinite(remainingMs) && remainingMs > 0 ? Math.ceil(remainingMs / 1000) : 0;
  return { ...config, serviceModeRemainingSec };
}

async function findByStationId(stationId) {
  const { rows } = await pool.query('SELECT * FROM device_config WHERE station_id = $1', [stationId]);
  return rows[0] ? toConfig(rows[0]) : null;
}

async function createDefault(stationId) {
  await pool.query(
    'INSERT INTO device_config (station_id) VALUES ($1) ON CONFLICT (station_id) DO NOTHING',
    [stationId]
  );
}

// Saves all fields of a config. Omitted new columns keep their current value.
async function update(stationId, config, db = pool) {
  const { rows } = await db.query(
    `UPDATE device_config
     SET operating_mode = $2,
         co2_mask = $3, voc_mask = $4, pm25_mask = $5, temperature_mask = $6,
         humidity_mask = $7, light_mask = $8, pressure_mask = $9,
         nox_mask = COALESCE($10, nox_mask),
         co2_warn = $11, co2_crit = $12,
         co2_vent_ok = COALESCE($13, co2_vent_ok),
         lux_min = COALESCE($14, lux_min),
         schedule = $15,
         send_interval_sec = COALESCE($16, send_interval_sec),
         service_mode_until = COALESCE($17::timestamptz, service_mode_until),
         timezone_offset_min = COALESCE($18, timezone_offset_min),
         confirmed_config_version = COALESCE($19, confirmed_config_version),
         config_version = config_version + 1,
         updated_at = now()
     WHERE station_id = $1
     RETURNING *`,
    [
      stationId,
      config.operatingMode,
      config.masks.co2, config.masks.voc, config.masks.pm25, config.masks.temperature,
      config.masks.humidity, config.masks.light, config.masks.pressure,
      config.masks.nox ?? null,
      config.thresholds.co2Warn, config.thresholds.co2Crit,
      config.thresholds.co2VentOk ?? null,
      config.thresholds.luxMin ?? null,
      JSON.stringify(config.schedule),
      config.sendIntervalSec ?? null,
      config.serviceModeUntil ?? null,
      config.timezoneOffsetMin ?? null,
      config.confirmedConfigVersion ?? null,
    ]
  );
  return rows[0] ? toConfig(rows[0]) : null;
}

// Changes the operating mode and bumps the config version.
async function updateOperatingMode(stationId, mode, db = pool) {
  await db.query(
    `UPDATE device_config
     SET operating_mode = $2,
         config_version = config_version + 1,
         updated_at = now()
     WHERE station_id = $1`,
    [stationId, mode]
  );
}

// Device ack. Writes only when version is a number.
async function confirmConfigVersion(stationId, version) {
  if (typeof version !== 'number' || !Number.isFinite(version)) return null;
  const { rows } = await pool.query(
    `UPDATE device_config
     SET confirmed_config_version = $2
     WHERE station_id = $1
     RETURNING *`,
    [stationId, version]
  );
  return rows[0] ? toConfig(rows[0]) : null;
}

async function enableServiceMode(stationId, db = pool) {
  const { rows } = await db.query(
    `UPDATE device_config
     SET service_mode_until = now() + interval '60 minutes',
         config_version = config_version + 1,
         updated_at = now()
     WHERE station_id = $1
     RETURNING *`,
    [stationId]
  );
  return rows[0] ? toConfig(rows[0]) : null;
}

module.exports = {
  findByStationId,
  createDefault,
  update,
  updateOperatingMode,
  confirmConfigVersion,
  enableServiceMode,
  toDownlinkConfig,
};
