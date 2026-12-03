const jwt = require('jsonwebtoken');
const AppError = require('../errors/app-error');

for (const name of ['JWT_SECRET', 'API_KEY_EDGE']) {
  if (!process.env[name]) {
    throw new Error(`${name} is not set. Did you add it to backend/.env?`);
  }
}

const USER_ROLES = new Set(['USER', 'ADMIN']);

function rejectUnlessAllowed(role, allowedRoles) {
  if (!allowedRoles.includes(role)) {
    throw new AppError('forbidden', `Role ${role} is not allowed to call this endpoint.`, 403, {
      role,
      allowedRoles,
    });
  }
}

function authorize(...allowedRoles) {
  return (req, res, next) => {
    const header = req.get('authorization');
    if (header && /^Bearer\b/i.test(header)) {
      const token = header.replace(/^Bearer\s+/i, '').trim();
      let payload;
      try {
        payload = jwt.verify(token, process.env.JWT_SECRET, { algorithms: ['HS256'] });
      } catch {
        throw new AppError('unauthorized', 'Invalid or expired token.', 401);
      }

      const role = payload.role;
      if (!USER_ROLES.has(role)) {
        throw new AppError('unauthorized', 'Invalid or expired token.', 401);
      }

      req.role = role;
      req.user = { id: payload.sub, email: payload.email, role };

      rejectUnlessAllowed(role, allowedRoles);
      return next();
    }

    if (req.get('x-api-key') === process.env.API_KEY_EDGE) {
      req.role = 'EDGE';
      rejectUnlessAllowed('EDGE', allowedRoles);
      return next();
    }

    throw new AppError('unauthorized', 'Missing or invalid credentials.', 401);
  };
}

module.exports = { authorize };
