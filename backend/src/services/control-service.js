const { pool } = require('../db');
const stationDao = require('../dao/station-dao');
const deviceConfigDao = require('../dao/device-config-dao');
const deviceCommandDao = require('../dao/device-command-dao');
const { validateInput } = require('../validation/validate');
const { actionSchema, pendingSchema } = require('../validation/control-schemas');
const AppError = require('../errors/app-error');

const CONFIG_VERSION = /^\d+$/;

async function checkStationExists(stationId) {
  const station = await stationDao.findById(stationId);
  if (!station) {
    throw new AppError('stationNotFound', 'Station does not exist.', 404, { stationId });
  }
}

async function sendAction(input, role) {
  const warnings = validateInput(input, actionSchema);
  const payload = input.payload ?? {};

  if (input.action === 'SET_MODE' && !payload.mode) {
    throw new AppError('modeRequired', 'SET_MODE requires payload.mode.', 400, {
      action: input.action,
    });
  }

  if (input.action === 'ENABLE_SERVICE_MODE' && role !== 'ADMIN') {
    throw new AppError('forbidden', 'ENABLE_SERVICE_MODE requires role ADMIN.', 403, {
      role,
      action: input.action,
    });
  }

  // user can set modes but cannot do hardware tests (LED, buzzer etc.) - admin only
  if (role === 'USER' && input.action !== 'SET_MODE') {
    throw new AppError('forbidden', 'Role USER may only send SET_MODE.', 403, {
      role,
      action: input.action,
    });
  }

  await checkStationExists(input.stationId);

  const client = await pool.connect();
  let command;
  try {
    await client.query('BEGIN');
    if (input.action === 'SET_MODE') {
      await deviceCommandDao.supersedePendingSetMode(input.stationId, client);
    }
    command = await deviceCommandDao.create(input.stationId, input.action, payload, client);
    if (input.action === 'SET_MODE') {
      await deviceConfigDao.updateOperatingMode(input.stationId, payload.mode, client);
    }
    if (input.action === 'ENABLE_SERVICE_MODE') {
      await deviceConfigDao.enableServiceMode(input.stationId, client);
    }
    await client.query('COMMIT');
  } catch (err) {
    await client.query('ROLLBACK');
    throw err;
  } finally {
    client.release();
  }

  const output = { status: 'OK', commandId: command.id };
  if (warnings.length > 0) {
    output.warnings = warnings;
  }
  return output;
}

async function takePending(query) {
  const warnings = validateInput(query, pendingSchema);

  let parsedVersion;
  if (query.configVersion !== undefined) {
    if (typeof query.configVersion !== 'string' || !CONFIG_VERSION.test(query.configVersion)) {
      throw new AppError('invalidConfigVersion', 'configVersion must match /^\\d+$/.', 400, {
        configVersion: query.configVersion,
      });
    }
    parsedVersion = Number(query.configVersion);
  }

  await checkStationExists(query.stationId);

  const output = {};
  if (parsedVersion !== undefined) {
    const config = await deviceConfigDao.findByStationId(query.stationId);
    if (!config) {
      throw new AppError('configNotFound', 'Station has no config.', 404, {
        stationId: query.stationId,
      });
    }
    await deviceConfigDao.confirmConfigVersion(query.stationId, parsedVersion);
    await stationDao.touchLastSeen(query.stationId);
    output.configChanged = parsedVersion !== config.configVersion;
    if (output.configChanged) {
      output.config = deviceConfigDao.toDownlinkConfig(config);
    }
  }

  output.commands = await deviceCommandDao.takePending(query.stationId);
  if (warnings.length > 0) {
    output.warnings = warnings;
  }
  return output;
}

module.exports = { sendAction, takePending };
