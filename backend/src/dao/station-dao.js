const { pool } = require('../db');

const COLUMNS = `
  id, name,
  CASE WHEN last_seen_at > now() - interval '12 minutes'
       THEN 'ONLINE' ELSE 'OFFLINE' END AS status,
  last_seen_at AS "lastSeenAt",
  last_battery_pct AS "batteryPct",
  created_at   AS "createdAt",
  updated_at   AS "updatedAt"
`;

async function findAll() {
  const { rows } = await pool.query(`SELECT ${COLUMNS} FROM station ORDER BY name`);
  return rows;
}

//returns the station
async function findById(id) {
  const { rows } = await pool.query(`SELECT ${COLUMNS} FROM station WHERE id = $1`, [id]);
  return rows[0] ?? null;
}

async function touchLastSeen(id, batteryPct = null) {
  await pool.query(
    `UPDATE station
     SET last_seen_at = now(),
         last_battery_pct = COALESCE($2, last_battery_pct)
     WHERE id = $1`,
    [id, batteryPct]
  );
}

module.exports = { findAll, findById, touchLastSeen };