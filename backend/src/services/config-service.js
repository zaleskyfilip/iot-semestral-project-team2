const { pool } = require('../db');
const stationDao = require('../dao/station-dao');
const deviceConfigDao = require('../dao/device-config-dao');
const deviceCommandDao = require('../dao/device-command-dao');
const { validateInput } = require('../validation/validate');
const { getSchema, updateSchema } = require('../validation/config-schemas');
const AppError = require('../errors/app-error');

function toOutput(config, warnings) {
  const output = {
    stationId: config.stationId,
    operatingMode: config.operatingMode,
    masks: config.masks,
    thresholds: config.thresholds,
    schedule: config.schedule,
    sendIntervalSec: config.sendIntervalSec,
    serviceModeUntil: config.serviceModeUntil,
    timezoneOffsetMin: config.timezoneOffsetMin,
    configVersion: config.configVersion,
    confirmedConfigVersion: config.confirmedConfigVersion,
  };
  if (warnings.length > 0) {
    output.warnings = warnings;
  }
  return output;
}

// GET /api/config
async function get(input) {
  const warnings = validateInput(input, getSchema);

  const config = await deviceConfigDao.findByStationId(input.stationId);
  if (!config) {
    throw new AppError('configNotFound', 'Station has no config.', 404, {
      stationId: input.stationId,
    });
  }

  return toOutput(config, warnings);
}

// PUT /api/config
async function update(input) {
  const warnings = validateInput(input, updateSchema);

  const station = await stationDao.findById(input.stationId);
  if (!station) {
    throw new AppError('stationNotFound', 'Station does not exist.', 404, {
      stationId: input.stationId,
    });
  }

  await deviceConfigDao.createDefault(input.stationId);
  const current = await deviceConfigDao.findByStationId(input.stationId);

  const merged = {
    operatingMode: input.operatingMode ?? current.operatingMode,
    masks: { ...current.masks, ...input.masks },
    thresholds: { ...current.thresholds, ...input.thresholds },
    schedule: input.schedule ?? current.schedule,
    sendIntervalSec: input.sendIntervalSec ?? current.sendIntervalSec,
    timezoneOffsetMin: input.timezoneOffsetMin ?? current.timezoneOffsetMin,
  };

  const { co2Warn, co2Crit, co2VentOk, luxMin } = merged.thresholds;
  if (co2Warn >= co2Crit) {
    throw new AppError('invalidThresholds', 'co2Warn must be lower than co2Crit.', 400, {
      co2Warn,
      co2Crit,
    });
  }
  if (!(co2VentOk >= 400 && co2VentOk < co2Warn)) {
    throw new AppError(
      'invalidThresholds',
      'co2VentOk must be at least 400 and lower than co2Warn.',
      400,
      { co2VentOk, co2Warn }
    );
  }
  if (!(luxMin >= 10)) {
    throw new AppError('invalidThresholds', 'luxMin must be at least 10.', 400, { luxMin });
  }
  for (const item of merged.schedule ?? []) {
    if (item.from === item.to) {
      throw new AppError('invalidSchedule', 'Schedule from and to must be different.', 400, {
        from: item.from,
        to: item.to,
      });
    }
  }

  const client = await pool.connect();
  let saved;
  try {
    await client.query('BEGIN');
    await deviceCommandDao.supersedePendingSetMode(input.stationId, client);
    saved = await deviceConfigDao.update(input.stationId, merged, client);
    await client.query('COMMIT');
  } catch (err) {
    await client.query('ROLLBACK');
    throw err;
  } finally {
    client.release();
  }

  const output = { status: 'OK', configId: saved.id };
  if (warnings.length > 0) {
    output.warnings = warnings;
  }
  return output;
}

module.exports = { get, update };
