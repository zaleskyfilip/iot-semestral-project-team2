//   higher: higher values are worse
//   lower:  lower values are worse
//   range:  values outside a range are worse
const DEFAULT_LIMITS = {
  voc: { kind: 'higher', warn: 150, crit: 250 },          // VOC index
  pm25: { kind: 'higher', warn: 15, crit: 35 },           // µg/m³
  temperature: { kind: 'range', ok: [20, 24], warn: [18, 26] }, // °C
  humidity: { kind: 'range', ok: [40, 60], warn: [30, 70] },    // %
  pressure: { kind: 'range', ok: [980, 1040], warn: [960, 1060] }, // hPa
  nox: { kind: 'higher', warn: 20, crit: 150 },           // NOx index
};

// How much each sensor counts in each score
const WEIGHTS = {
  focusReadiness: { co2: 0.44, light: 0.22, temperature: 0.17, voc: 0.17 },
  healthComfort: { co2: 0.25, pm25: 0.25, voc: 0.15, nox: 0.10, humidity: 0.15, temperature: 0.10 },
};

// Points per state
const POINTS = { OK: 100, WARN: 50, CRIT: 0 };

const INSIGHT_TEXTS = {
  co2: { high: { WARN: 'CO2 je zvýšené – vyvětrejte', CRIT: 'CO2 je kritické – ihned otevřete okno' } },
  voc: { high: { WARN: 'Hladina VOC je zvýšená – vyvětrejte', CRIT: 'Hladina VOC je velmi vysoká – vyvětrejte hned' } },
  pm25: { high: { WARN: 'Jemný prach (PM2.5) je zvýšený', CRIT: 'Jemný prach (PM2.5) je velmi vysoký – neotevírejte okna směrem k dopravě' } },
  temperature: {
    high: { WARN: 'Začíná být teplo', CRIT: 'Je příliš horko na soustředění' },
    low: { WARN: 'Začíná být zima – zavřít okno?', CRIT: 'Je příliš zima – zavřete okno' },
  },
  humidity: {
    high: { WARN: 'Vlhkost je vysoká', CRIT: 'Vlhkost je velmi vysoká' },
    low: { WARN: 'Vzduch je suchý – mohou pálit oči', CRIT: 'Vzduch je velmi suchý' },
  },
  light: {
    low: { WARN: 'Světla je málo – rozsviťte stolní lampu', CRIT: 'Je příliš tma na práci – rozsviťte světlo' },
    high: { WARN: 'Světla je příliš mnoho', CRIT: 'Světlo je příliš intenzivní' },
  },
  pressure: {
    high: { WARN: 'Tlak vzduchu je nezvykle vysoký', CRIT: 'Tlak vzduchu je extrémně vysoký' },
    low: { WARN: 'Tlak vzduchu je nezvykle nízký', CRIT: 'Tlak vzduchu je extrémně nízký' },
  },
  nox: { high: { WARN: 'NOx je zvýšený – vyvětrejte', CRIT: 'NOx je kritický – vyvětrejte hned' } },
};

// Daytime light: too little is worse. NightMode: too much is worse.
function lightLimits(luxMin, mode) {
  if (mode === 'NightMode') {
    return { kind: 'higher', warn: 10, crit: 50 };
  }
  const lightWarn = mode === 'DeepFocus' ? luxMin : Math.min(luxMin, 200);
  return {
    kind: 'lower',
    warn: lightWarn,
    crit: Math.min(100, Math.floor(lightWarn / 2)),
  };
}

function judge(value, limits) {
  if (limits.kind === 'higher') {
    if (value >= limits.crit) return { state: 'CRIT', direction: 'high' };
    if (value >= limits.warn) return { state: 'WARN', direction: 'high' };
    return { state: 'OK', direction: null };
  }
  if (limits.kind === 'lower') {
    if (value <= limits.crit) return { state: 'CRIT', direction: 'low' };
    if (value <= limits.warn) return { state: 'WARN', direction: 'low' };
    return { state: 'OK', direction: null };
  }

  const direction = value < limits.ok[0] ? 'low' : 'high';
  if (value >= limits.ok[0] && value <= limits.ok[1]) return { state: 'OK', direction: null };
  if (value >= limits.warn[0] && value <= limits.warn[1]) return { state: 'WARN', direction };
  return { state: 'CRIT', direction };
}

// Weighted average of the points. IGNORED sensors drop out of the denominator.
function calculateScore(states, weights) {
  let total = 0;
  let usedWeight = 0;
  for (const [sensor, weight] of Object.entries(weights)) {
    if (states[sensor] === 'IGNORED') continue;
    total += POINTS[states[sensor]] * weight;
    usedWeight += weight;
  }
  if (usedWeight === 0) return null;
  return Math.round(total / usedWeight);
}

function evaluateTelemetry(measurements, config, mode = config.operatingMode) {
  const limits = {
    co2: { kind: 'higher', warn: config.thresholds.co2Warn, crit: config.thresholds.co2Crit },
    voc: DEFAULT_LIMITS.voc,
    pm25: DEFAULT_LIMITS.pm25,
    temperature: DEFAULT_LIMITS.temperature,
    humidity: DEFAULT_LIMITS.humidity,
    light: lightLimits(config.thresholds.luxMin, mode),
    pressure: DEFAULT_LIMITS.pressure,
    nox: DEFAULT_LIMITS.nox,
  };

  const states = {};
  const insights = [];

  for (const sensor of Object.keys(limits)) {
    const value = measurements[sensor];
    const mask = config.masks[sensor];
    if (mask === 'MONITOR_ONLY' || mask === 'DISABLED' || value === null || value === undefined) {
      states[sensor] = 'IGNORED';
      continue;
    }

    const { state, direction } = judge(value, limits[sensor]);
    states[sensor] = state;

    if (state !== 'OK') {
      insights.push(INSIGHT_TEXTS[sensor][direction][state]);
    }
  }

  const scores = {
    focusReadiness: calculateScore(states, WEIGHTS.focusReadiness),
    healthComfort: calculateScore(states, WEIGHTS.healthComfort),
  };

  return { states, scores, insights: insights.slice(0, 10) };
}

module.exports = { evaluateTelemetry };
