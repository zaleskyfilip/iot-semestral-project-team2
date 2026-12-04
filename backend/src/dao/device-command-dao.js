const { pool } = require('../db');

// Stores a new command with status PENDING
async function create(stationId, action, payload, db = pool) {
  const { rows } = await db.query(
    `INSERT INTO device_command (station_id, action, payload)
     VALUES ($1, $2, $3)
     RETURNING id`,
    [stationId, action, JSON.stringify(payload)]
  );
  return rows[0];
}

// Older pending SET_MODE commands are replaced by a newer one.
async function supersedePendingSetMode(stationId, db = pool) {
  await db.query(
    `UPDATE device_command
     SET status = 'DELIVERED', delivered_at = now()
     WHERE station_id = $1
       AND status = 'PENDING'
       AND action = 'SET_MODE'`,
    [stationId]
  );
}

async function takePending(stationId) {
  const { rows } = await pool.query(
    `UPDATE device_command
     SET status = 'DELIVERED', delivered_at = now()
     WHERE station_id = $1 AND status = 'PENDING'
     RETURNING id, action, payload, created_at AS "createdAt"`,
    [stationId]
  );
  // oldest command first
  return rows.sort((a, b) => a.createdAt - b.createdAt);
}

module.exports = { create, takePending, supersedePendingSetMode };