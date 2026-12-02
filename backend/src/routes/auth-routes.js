const express = require('express');
const { authorize } = require('../middleware/authorize');

const router = express.Router();

// tells the frontend which role this API key has
router.get('/me', authorize('USER', 'ADMIN'), (req, res) => {
  res.json({ role: req.role });
});

module.exports = router;