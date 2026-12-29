import express from 'express';
import path from 'node:path';
import { createHostedRegistryRouter, REGISTRY_PROTOCOL, MUZ_REGISTRY_VERSION } from './registryCore.ts';

const PORT = Number.parseInt(process.env.PORT || '4873', 10);
const HOST = process.env.HOST || '127.0.0.1';
const DATA_DIR = path.resolve(process.env.MUZ_REGISTRY_DATA_DIR || './registry-data');
const OPEN_REG = (process.env.MUZ_REGISTRY_OPEN_REGISTRATION || 'true').toLowerCase() !== 'false';
const TOKEN_TTL_HOURS = Number.parseInt(process.env.MUZ_REGISTRY_TOKEN_TTL_HOURS || '24', 10);
const MAX_UPLOAD_BYTES = Number.parseInt(process.env.MUZ_REGISTRY_MAX_UPLOAD_BYTES || String(16 * 1024 * 1024), 10);

const app = express();
app.disable('x-powered-by');
app.set('trust proxy', 1);

const allowedOrigins = (process.env.MUZ_REGISTRY_CORS_ORIGINS || '')
  .split(',')
  .map((s) => s.trim())
  .filter(Boolean);

if (allowedOrigins.length > 0) {
  app.use((req, res, next) => {
    const origin = req.headers.origin;
    if (origin && allowedOrigins.includes(origin)) {
      res.setHeader('Access-Control-Allow-Origin', origin);
      res.setHeader('Vary', 'Origin');
      res.setHeader('Access-Control-Allow-Headers', 'Authorization, Content-Type, X-Muz-Sha256, X-Muz-Description, X-Muz-Entry, X-Muz-Dependencies');
      res.setHeader('Access-Control-Allow-Methods', 'GET, POST, PUT, DELETE, OPTIONS');
    }
    if (req.method === 'OPTIONS') {
      res.status(204).end();
      return;
    }
    next();
  });
}

app.use(
  createHostedRegistryRouter({
    dataDir: DATA_DIR,
    allowOpenRegistration: OPEN_REG,
    adminUser: process.env.MUZ_REGISTRY_ADMIN_USER,
    adminPassword: process.env.MUZ_REGISTRY_ADMIN_PASSWORD,
    tokenTtlHours: TOKEN_TTL_HOURS,
    maxUploadBytes: MAX_UPLOAD_BYTES,
  })
);

app.listen(PORT, HOST, () => {
  console.log(
    `MUZ Hosted Package Registry (${REGISTRY_PROTOCOL} v${MUZ_REGISTRY_VERSION}) listening on http://${HOST}:${PORT}`
  );
  console.log(`Data directory: ${DATA_DIR} (open registration: ${OPEN_REG})`);
});
