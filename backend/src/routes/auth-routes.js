const express = require('express');
const { scryptSync, timingSafeEqual } = require('node:crypto');
const jwt = require('jsonwebtoken');
const { pool } = require('../db');
const { authorize } = require('../middleware/authorize');
const AppError = require('../errors/app-error');

const router = express.Router();

// Must match seed.js: 16-byte salt as hex, 64-byte scrypt hash as hex.
const SCRYPT_KEYLEN = 64;
const EMAIL_RE = /^[^\s@]+@[^\s@]+\.[^\s@]+$/;

function passwordMatches(password, passwordHash) {
  let salt = Buffer.alloc(16);
  let expected = Buffer.alloc(SCRYPT_KEYLEN);

  if (typeof passwordHash === 'string') {
    const separator = passwordHash.indexOf(':');
    if (separator > 0) {
      const parsedSalt = Buffer.from(passwordHash.slice(0, separator), 'hex');
      const parsedHash = Buffer.from(passwordHash.slice(separator + 1), 'hex');
      if (parsedSalt.length > 0) salt = parsedSalt;
      if (parsedHash.length === SCRYPT_KEYLEN) expected = parsedHash;
    }
  }

  const actual = scryptSync(password, salt, SCRYPT_KEYLEN);
  return timingSafeEqual(actual, expected);
}

// POST /api/v1/auth/login
router.post('/login', async (req, res) => {
  const email = typeof req.body?.email === 'string' ? req.body.email.trim().toLowerCase() : '';
  const password = typeof req.body?.password === 'string' ? req.body.password : '';

  if (!EMAIL_RE.test(email) || password.length === 0) {
    throw new AppError('unauthorized', 'Invalid email or password.', 401);
  }

  const { rows } = await pool.query(
    `SELECT id, email, password_hash, role
     FROM app_user
     WHERE email = $1`,
    [email]
  );
  const user = rows[0];
  const matches = passwordMatches(password, user?.password_hash);

  if (!user || !matches) {
    throw new AppError('unauthorized', 'Invalid email or password.', 401);
  }

  const token = jwt.sign(
    { sub: user.id, email: user.email, role: user.role },
    process.env.JWT_SECRET,
    { expiresIn: '24h', algorithm: 'HS256' }
  );

  res.json({ token, user: { email: user.email, role: user.role } });
});

// tells the frontend which user this token belongs to
router.get('/me', authorize('USER', 'ADMIN'), (req, res) => {
  res.json({ email: req.user.email, role: req.role });
});

module.exports = router;
