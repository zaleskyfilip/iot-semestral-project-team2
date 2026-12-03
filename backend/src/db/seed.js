const { randomBytes, scryptSync } = require('node:crypto');
const { pool } = require('./index');

// A fixed ID
const DEMO_STATION_ID = '11111111-1111-4111-8111-111111111111';

// 16-byte salt stored as hex. scrypt output is 64 bytes, also hex.
// Stored form: "<salt>:<hash>".
const SCRYPT_KEYLEN = 64;

const USERS = [
  { email: 'admin@atmodesq.local', password: 'admin123', role: 'ADMIN' },
  { email: 'user@atmodesq.local', password: 'user123', role: 'USER' },
];

function hashPassword(password) {
  const salt = randomBytes(16);
  const hash = scryptSync(password, salt, SCRYPT_KEYLEN);
  return `${salt.toString('hex')}:${hash.toString('hex')}`;
}

async function seed() {
  await pool.query(
    `INSERT INTO station (id, name)
     VALUES ($1, $2)
     ON CONFLICT (id) DO NOTHING`,
    [DEMO_STATION_ID, 'Demo station']
  );

  await pool.query(
    `INSERT INTO device_config (station_id)
     VALUES ($1)
     ON CONFLICT (station_id) DO NOTHING`,
    [DEMO_STATION_ID]
  );

  for (const user of USERS) {
    await pool.query(
      `INSERT INTO app_user (email, password_hash, role)
       VALUES ($1, $2, $3)
       ON CONFLICT (email) DO NOTHING`,
      [user.email, hashPassword(user.password), user.role]
    );
  }

  console.log(`Demo station ready: ${DEMO_STATION_ID}`);
  console.log('Users ready: admin@atmodesq.local (ADMIN), user@atmodesq.local (USER)');
}

seed()
  .catch((err) => {
    console.error('Seeding failed:', err.message);
    process.exitCode = 1;
  })
  .finally(() => pool.end());
