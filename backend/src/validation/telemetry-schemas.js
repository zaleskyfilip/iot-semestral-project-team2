const sensor = { type: 'number', required: true, nullable: true };

const measurements = {
  type: 'object',
  required: true,
  properties: {
    co2: sensor,
    voc: sensor,
    pm25: sensor,
    temperature: sensor,
    humidity: sensor,
    light: sensor,
    pressure: sensor,
    nox: sensor,
  },
};

const MODES = ['DeepFocus', 'StandardOffice', 'VentilationAssist', 'NightMode'];
const TRIGGERS = ['periodic', 'service', 'delta', 'offline_sync'];

const trigger = { type: 'string', required: false, enum: TRIGGERS };
const configVersion = { type: 'number', required: false, integer: true, min: 0 };
const batteryPct = {
  type: 'number',
  required: false,
  integer: true,
  min: 0,
  max: 100,
  nullable: true,
};

// POST /api/telemetry
const receiveSchema = {
  stationId: { type: 'string', required: true, format: 'uuid' },
  timestamp: { type: 'string', required: true, format: 'date-time' },
  mode: { type: 'string', required: false, enum: MODES },
  measurements,
  trigger,
  configVersion,
  batteryPct,
};

// POST /api/telemetry/batch
const batchSchema = {
  stationId: { type: 'string', required: true, format: 'uuid' },
  configVersion,
  records: {
    type: 'array',
    required: true,
    minItems: 1,
    maxItems: 1000,
    items: {
      type: 'object',
      properties: {
        timestamp: { type: 'string', required: true, format: 'date-time' },
        mode: { type: 'string', required: false, enum: MODES },
        measurements,
        trigger,
        batteryPct,
      },
    },
  },
};

// GET /api/telemetry/history
const historySchema = {
  stationId: { type: 'string', required: true, format: 'uuid' },
  range: { type: 'string', required: false, enum: ['24h', '7d', '30d'] },
};

module.exports = { receiveSchema, batchSchema, historySchema, measurements, MODES };
