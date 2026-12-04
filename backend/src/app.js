const express = require('express');
const { pool } = require('./db');
const stationRoutes = require('./routes/station-routes');
const AppError = require('./errors/app-error');
const telemetryRoutes = require('./routes/telemetry-routes');
const configRoutes = require('./routes/config-routes');
const dashboardRoutes = require('./routes/dashboard-routes');
const controlRoutes = require('./routes/control-routes');
const authRoutes = require('./routes/auth-routes');
const { rateLimit } = require('express-rate-limit');
const cors = require('cors');

const app = express();

// Railway sits in front of the app as a proxy.
// Without this, every request looks like it comes from Railway's address
app.set('trust proxy', 1);

// Only active when CORS_ORIGIN is set (on Railway). Locally the Vite proxy
if (process.env.CORS_ORIGIN) {
  app.use(cors({ origin: process.env.CORS_ORIGIN }));
}

// 600 requests per minute per IP. Edge uplink is not counted.
app.use(
  rateLimit({
    windowMs: 60 * 1000,
    limit: 600,
    standardHeaders: 'draft-8',
    legacyHeaders: false,
    skip: (req) => req.get('x-api-key') === process.env.API_KEY_EDGE,
    handler: (req, res, next) => {
      next(new AppError('tooManyRequests', 'Too many requests, try again later.', 429));
    },
  })
);

// 20 requests per minute per IP, only POST /api/v1/auth/login.
app.use(
  '/api/v1/auth/login',
  rateLimit({
    windowMs: 60 * 1000,
    limit: 20,
    standardHeaders: 'draft-8',
    legacyHeaders: false,
    skip: (req) => req.method !== 'POST',
    handler: (req, res, next) => {
      next(new AppError('tooManyRequests', 'Too many requests, try again later.', 429));
    },
  })
);

app.use(express.json({ limit: '1mb' }));

// Health check
app.get('/api/v1/health', async (req, res) => {
  await pool.query('SELECT 1');
  res.json({ status: 'OK', database: 'connected' });
});

// Routes
app.use('/api/v1/stations', stationRoutes);
app.use('/api/v1/telemetry', telemetryRoutes);
app.use('/api/v1/config', configRoutes);
app.use('/api/v1/dashboard', dashboardRoutes);
app.use('/api/v1/control', controlRoutes);
app.use('/api/v1/auth', authRoutes);

app.use((req, res) => {
  res.status(404).json({
    error: { code: 'notFound', message: `Route ${req.method} ${req.path} not found.` },
  });
});


app.use((err, req, res, next) => {

  if (err instanceof AppError) {
    return res.status(err.status).json({
      error: { code: err.code, message: err.message, details: err.details },
    });
  }


  if (err.status && err.status < 500) {
    return res.status(err.status).json({
      error: { code: 'badRequest', message: err.message },
    });
  }

  console.error(err);
  res.status(500).json({
    error: { code: 'internalError', message: 'Internal server error.' },
  });
});

module.exports = app;