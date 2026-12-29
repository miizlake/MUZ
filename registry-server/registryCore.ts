import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import express, { type Request, type Response, type NextFunction, type Router } from 'express';

export const REGISTRY_PROTOCOL = 'muz-registry-http-v1';
export const MUZ_REGISTRY_VERSION = '0.9.4';

export interface RegistryUser {
  username: string;
  passwordSalt: string;
  passwordHash: string;
  role: 'admin' | 'user';
  createdAt: string;
}

export interface RegistryToken {
  tokenHash: string;
  username: string;
  label: string;
  createdAt: string;
  expiresAt: string;
  revoked: boolean;
}

export interface RegistryVersionRecord {
  version: string;
  sha256: string;
  integrity: string;
  sizeBytes: number;
  format: 'muzpkg' | 'muzapp';
  description: string;
  entry: string;
  dependencies: Record<string, string>;
  publishedBy: string;
  publishedAt: string;
  yanked: boolean;
  yankReason: string;
  downloads: number;
}

export interface RegistryPackageRecord {
  name: string;
  owner: string;
  collaborators: Record<string, 'maintainer' | 'read'>;
  description: string;
  latest: string;
  updatedAt: string;
  versions: Record<string, RegistryVersionRecord>;
}

interface RegistryDb {
  protocol: string;
  users: Record<string, RegistryUser>;
  tokens: RegistryToken[];
  packages: Record<string, RegistryPackageRecord>;
}

export interface HostedRegistryOptions {
  dataDir: string;
  allowOpenRegistration?: boolean;
  adminUser?: string;
  adminPassword?: string;
  tokenTtlHours?: number;
  maxUploadBytes?: number;
}

interface AuthedRequest extends Request {
  muzUser?: RegistryUser;
  muzTokenHash?: string;
}

const PKG_NAME_RE = /^[a-z][a-z0-9_-]{0,63}$/;
const USERNAME_RE = /^[a-z][a-z0-9_-]{2,31}$/;
const SEMVER_RE = /^(\d+)\.(\d+)\.(\d+)(?:-([0-9A-Za-z.-]+))?(?:\+([0-9A-Za-z.-]+))?$/;
const SHA256_HEX_RE = /^[a-f0-9]{64}$/;

interface ParsedSemVer {
  major: number;
  minor: number;
  patch: number;
  prerelease: string[];
  raw: string;
}

function parseSemVer(raw: string): ParsedSemVer | null {
  const m = SEMVER_RE.exec(raw.trim());
  if (!m) return null;
  const major = Number.parseInt(m[1], 10);
  const minor = Number.parseInt(m[2], 10);
  const patch = Number.parseInt(m[3], 10);
  if (!Number.isSafeInteger(major) || !Number.isSafeInteger(minor) || !Number.isSafeInteger(patch)) {
    return null;
  }
  return {
    major,
    minor,
    patch,
    prerelease: m[4] ? m[4].split('.') : [],
    raw: raw.trim(),
  };
}

function compareSemVer(a: ParsedSemVer, b: ParsedSemVer): number {
  if (a.major !== b.major) return a.major - b.major;
  if (a.minor !== b.minor) return a.minor - b.minor;
  if (a.patch !== b.patch) return a.patch - b.patch;
  if (a.prerelease.length === 0 && b.prerelease.length === 0) return 0;
  if (a.prerelease.length === 0) return 1;
  if (b.prerelease.length === 0) return -1;
  const n = Math.min(a.prerelease.length, b.prerelease.length);
  for (let i = 0; i < n; i++) {
    const ai = a.prerelease[i];
    const bi = b.prerelease[i];
    if (ai === bi) continue;
    const aNum = /^\d+$/.test(ai);
    const bNum = /^\d+$/.test(bi);
    if (aNum && bNum) return Number(ai) - Number(bi);
    if (aNum) return -1;
    if (bNum) return 1;
    return ai < bi ? -1 : 1;
  }
  return a.prerelease.length - b.prerelease.length;
}

function satisfiesConstraint(verStr: string, constraintRaw: string): boolean {
  const v = parseSemVer(verStr);
  if (!v) return false;
  const c = (constraintRaw || '*').trim();
  if (!c || c === '*' || c.toLowerCase() === 'latest') return true;
  if (c.includes('||')) {
    return c.split('||').some((part) => satisfiesConstraint(verStr, part));
  }
  const tokens = c.split(/\s+/).filter(Boolean);
  for (const tok of tokens) {
    if (tok.startsWith('^')) {
      const target = parseSemVer(tok.slice(1));
      if (!target) return false;
      if (compareSemVer(v, target) < 0) return false;
      let upper: ParsedSemVer;
      if (target.major > 0) upper = { major: target.major + 1, minor: 0, patch: 0, prerelease: [], raw: '' };
      else if (target.minor > 0) upper = { major: 0, minor: target.minor + 1, patch: 0, prerelease: [], raw: '' };
      else upper = { major: 0, minor: 0, patch: target.patch + 1, prerelease: [], raw: '' };
      if (compareSemVer(v, upper) >= 0) return false;
    } else if (tok.startsWith('~')) {
      const target = parseSemVer(tok.slice(1));
      if (!target) return false;
      if (compareSemVer(v, target) < 0) return false;
      const upper: ParsedSemVer = { major: target.major, minor: target.minor + 1, patch: 0, prerelease: [], raw: '' };
      if (compareSemVer(v, upper) >= 0) return false;
    } else if (tok.startsWith('>=')) {
      const target = parseSemVer(tok.slice(2));
      if (!target || compareSemVer(v, target) < 0) return false;
    } else if (tok.startsWith('<=')) {
      const target = parseSemVer(tok.slice(2));
      if (!target || compareSemVer(v, target) > 0) return false;
    } else if (tok.startsWith('>')) {
      const target = parseSemVer(tok.slice(1));
      if (!target || compareSemVer(v, target) <= 0) return false;
    } else if (tok.startsWith('<')) {
      const target = parseSemVer(tok.slice(1));
      if (!target || compareSemVer(v, target) >= 0) return false;
    } else if (tok.startsWith('=')) {
      const target = parseSemVer(tok.slice(1));
      if (!target || compareSemVer(v, target) !== 0) return false;
    } else {
      const target = parseSemVer(tok);
      if (!target || compareSemVer(v, target) !== 0) return false;
    }
  }
  return true;
}

function hashPassword(password: string, saltHex?: string): { salt: string; hash: string } {
  const salt = saltHex ? Buffer.from(saltHex, 'hex') : crypto.randomBytes(16);
  const derived = crypto.scryptSync(password, salt, 64);
  return { salt: salt.toString('hex'), hash: derived.toString('hex') };
}

function verifyPassword(password: string, user: RegistryUser): boolean {
  const { hash } = hashPassword(password, user.passwordSalt);
  const a = Buffer.from(hash, 'hex');
  const b = Buffer.from(user.passwordHash, 'hex');
  if (a.length !== b.length) return false;
  return crypto.timingSafeEqual(a, b);
}

function sha256Hex(buf: Buffer | string): string {
  return crypto.createHash('sha256').update(buf).digest('hex');
}

function safeResolveUnder(rootDir: string, ...segments: string[]): string {
  const resolvedRoot = path.resolve(rootDir);
  const target = path.resolve(resolvedRoot, ...segments);
  const prefix = resolvedRoot.endsWith(path.sep) ? resolvedRoot : resolvedRoot + path.sep;
  if (target !== resolvedRoot && !target.startsWith(prefix)) {
    throw new Error('Path confinement violation.');
  }
  return target;
}

function isSafeArchiveEntryPath(rel: string): boolean {
  if (!rel || rel.length > 512) return false;
  if (rel.startsWith('/') || rel.startsWith('\\') || rel.includes('\0')) return false;
  if (/^[A-Za-z]:/.test(rel)) return false;
  const parts = rel.split(/[\\/]/);
  for (const part of parts) {
    if (!part || part === '.' || part === '..') return false;
  }
  return true;
}

function validateMuzArchive(buf: Buffer): { ok: boolean; format?: 'muzpkg' | 'muzapp'; error?: string } {
  if (buf.length < 16) {
    return { ok: false, error: 'Archive too small (minimum 16 bytes).' };
  }
  const magic = buf.subarray(0, 8).toString('ascii');
  let format: 'muzpkg' | 'muzapp';
  if (magic === 'MUZPKG01') {
    format = 'muzpkg';
  } else if (magic === 'MUZAPP01') {
    format = 'muzapp';
  } else {
    return { ok: false, error: `Invalid package magic '${magic}'; expected 'MUZPKG01' or 'MUZAPP01'.` };
  }

  let off = 8;
  // Format version (uint32 BE) for MUZAPP01, or entry count directly for MUZPKG01
  let entryCount = 0;
  if (format === 'muzapp') {
    const fmtVer = buf.readUInt32BE(off);
    off += 4;
    if (fmtVer !== 1) {
      return { ok: false, error: `Unsupported MUZAPP format version: ${fmtVer}.` };
    }
    if (off + 4 > buf.length) return { ok: false, error: 'Truncated archive entry count.' };
    entryCount = buf.readUInt32BE(off);
    off += 4;
  } else {
    // Check MUZPKG01: supports either [formatVer=1][count] or [count]
    const first = buf.readUInt32BE(off);
    if (buf.length >= 20 && first === 1 && buf.readUInt32BE(off + 4) <= 2048) {
      const possibleCount = buf.readUInt32BE(off + 4);
      const possibleLen = buf.readUInt32BE(off + 8);
      if (possibleLen > 0 && possibleLen < 512 && off + 12 + possibleLen <= buf.length) {
        off += 8;
        entryCount = possibleCount;
      } else {
        off += 4;
        entryCount = first;
      }
    } else {
      off += 4;
      entryCount = first;
    }
  }

  if (entryCount > 2048) {
    return { ok: false, error: `Archive exceeds maximum entry count (${entryCount}).` };
  }
  const seen = new Set<string>();
  for (let i = 0; i < entryCount; i++) {
    if (off + 4 > buf.length) return { ok: false, error: 'Truncated archive path length.' };
    const pathLen = buf.readUInt32BE(off);
    off += 4;
    if (off + pathLen > buf.length) return { ok: false, error: 'Truncated archive entry path.' };
    const rel = buf.subarray(off, off + pathLen).toString('utf8');
    off += pathLen;
    if (!isSafeArchiveEntryPath(rel)) {
      return { ok: false, error: `Unsafe path rejected inside archive: '${rel}'.` };
    }
    if (seen.has(rel)) {
      return { ok: false, error: `Duplicate path rejected inside archive: '${rel}'.` };
    }
    seen.add(rel);
    if (off + 4 > buf.length) return { ok: false, error: 'Truncated archive data length.' };
    const dataLen = buf.readUInt32BE(off);
    off += 4;
    if (off + dataLen > buf.length) return { ok: false, error: 'Truncated archive entry data.' };
    off += dataLen;
  }
  if (off !== buf.length) {
    return { ok: false, error: 'Archive contains unexpected trailing bytes.' };
  }
  return { ok: true, format };
}

function emptyDb(): RegistryDb {
  return {
    protocol: REGISTRY_PROTOCOL,
    users: {},
    tokens: [],
    packages: {},
  };
}

class RateLimiter {
  private buckets = new Map<string, number[]>();
  private maxPerWindow: number;
  private windowMs: number;
  constructor(maxPerWindow: number, windowMs: number) {
    this.maxPerWindow = maxPerWindow;
    this.windowMs = windowMs;
  }
  allow(key: string): boolean {
    const now = Date.now();
    const cutoff = now - this.windowMs;
    const arr = (this.buckets.get(key) || []).filter((t) => t > cutoff);
    if (arr.length >= this.maxPerWindow) {
      this.buckets.set(key, arr);
      return false;
    }
    arr.push(now);
    this.buckets.set(key, arr);
    return true;
  }
}

export function createHostedRegistryRouter(opts: HostedRegistryOptions): Router {
  const dataDir = path.resolve(opts.dataDir);
  const blobsDir = safeResolveUnder(dataDir, 'blobs');
  const dbPath = safeResolveUnder(dataDir, 'db.json');
  const allowOpenRegistration = opts.allowOpenRegistration ?? true;
  const tokenTtlHours = opts.tokenTtlHours ?? 24;
  const maxUploadBytes = opts.maxUploadBytes ?? 16 * 1024 * 1024;

  fs.mkdirSync(blobsDir, { recursive: true });

  const loadDb = (): RegistryDb => {
    if (!fs.existsSync(dbPath)) {
      return emptyDb();
    }
    try {
      const parsed = JSON.parse(fs.readFileSync(dbPath, 'utf8')) as RegistryDb;
      return {
        protocol: REGISTRY_PROTOCOL,
        users: parsed.users || {},
        tokens: Array.isArray(parsed.tokens) ? parsed.tokens : [],
        packages: parsed.packages || {},
      };
    } catch {
      return emptyDb();
    }
  };

  const saveDb = (db: RegistryDb): void => {
    fs.mkdirSync(dataDir, { recursive: true });
    const tmp = safeResolveUnder(dataDir, `.db.${process.pid}.${crypto.randomBytes(6).toString('hex')}.tmp`);
    fs.writeFileSync(tmp, JSON.stringify(db, null, 2) + '\n', { mode: 0o600 });
    fs.renameSync(tmp, dbPath);
  };

  // Optional env-configured initial admin bootstrap (zero hardcoded secrets)
  if (opts.adminUser && opts.adminPassword && USERNAME_RE.test(opts.adminUser) && opts.adminPassword.length >= 8) {
    const db = loadDb();
    if (!db.users[opts.adminUser]) {
      const { salt, hash } = hashPassword(opts.adminPassword);
      db.users[opts.adminUser] = {
        username: opts.adminUser,
        passwordSalt: salt,
        passwordHash: hash,
        role: 'admin',
        createdAt: new Date().toISOString(),
      };
      saveDb(db);
    }
  }

  const router = express.Router();
  const authLimiter = new RateLimiter(60, 60_000);
  const apiLimiter = new RateLimiter(300, 60_000);

  // Security headers and safe rate limiting
  router.use((req: Request, res: Response, next: NextFunction) => {
    res.setHeader('X-Content-Type-Options', 'nosniff');
    res.setHeader('X-Muz-Registry-Protocol', REGISTRY_PROTOCOL);
    const key = req.ip || 'local';
    if (!apiLimiter.allow(key)) {
      res.status(429).json({ ok: false, error: 'Rate limit exceeded. Retry shortly.' });
      return;
    }
    next();
  });

  router.use(express.json({ limit: '24mb' }));
  router.use(express.raw({ type: 'application/octet-stream', limit: maxUploadBytes }));

  const extractBearer = (req: Request): string => {
    const hdr = req.headers.authorization || '';
    if (hdr.startsWith('Bearer ')) return hdr.slice(7).trim();
    return '';
  };

  const resolveAuth = (req: AuthedRequest): RegistryUser | null => {
    const rawToken = extractBearer(req);
    if (!rawToken || !rawToken.startsWith('muz_')) return null;
    const tokenHash = sha256Hex(rawToken);
    const db = loadDb();
    const rec = db.tokens.find((t) => t.tokenHash === tokenHash && !t.revoked);
    if (!rec) return null;
    if (Date.parse(rec.expiresAt) <= Date.now()) return null;
    const user = db.users[rec.username];
    if (!user) return null;
    req.muzUser = user;
    req.muzTokenHash = tokenHash;
    return user;
  };

  const requireAuth = (req: AuthedRequest, res: Response, next: NextFunction) => {
    const user = resolveAuth(req);
    if (!user) {
      res.status(401).json({ ok: false, error: 'Authentication required. Provide a valid Bearer token.' });
      return;
    }
    next();
  };

  const canPublish = (user: RegistryUser, pkg: RegistryPackageRecord | undefined): boolean => {
    if (!pkg) return true; // first publish claims ownership
    if (user.role === 'admin') return true;
    if (pkg.owner === user.username) return true;
    return pkg.collaborators[user.username] === 'maintainer';
  };

  const canManageCollaborators = (user: RegistryUser, pkg: RegistryPackageRecord): boolean => {
    return user.role === 'admin' || pkg.owner === user.username;
  };

  const pickBestVersion = (pkg: RegistryPackageRecord, constraint: string): RegistryVersionRecord | null => {
    const candidates = Object.values(pkg.versions)
      .filter((v) => !v.yanked && satisfiesConstraint(v.version, constraint))
      .sort((a, b) => {
        const pa = parseSemVer(a.version);
        const pb = parseSemVer(b.version);
        if (!pa || !pb) return 0;
        return compareSemVer(pb, pa); // descending
      });
    return candidates[0] || null;
  };

  const refreshLatest = (pkg: RegistryPackageRecord): void => {
    const best = pickBestVersion(pkg, '*');
    pkg.latest = best ? best.version : '';
  };

  const serializePkg = (pkg: RegistryPackageRecord) => ({
    name: pkg.name,
    owner: pkg.owner,
    collaborators: pkg.collaborators,
    description: pkg.description,
    latest: pkg.latest,
    updatedAt: pkg.updatedAt,
    versions: pkg.versions,
  });

  // ---- Health ----
  router.get('/v1/health', (_req, res) => {
    const db = loadDb();
    res.json({
      ok: true,
      protocol: REGISTRY_PROTOCOL,
      version: MUZ_REGISTRY_VERSION,
      packageCount: Object.keys(db.packages).length,
      userCount: Object.keys(db.users).length,
      openRegistration: allowOpenRegistration,
    });
  });

  // ---- Auth ----
  router.post('/v1/auth/register', (req, res) => {
    res.setHeader('Cache-Control', 'no-store');
    if (!authLimiter.allow(`reg:${req.ip || 'local'}`)) {
      res.status(429).json({ ok: false, error: 'Too many authentication attempts.' });
      return;
    }
    if (!allowOpenRegistration) {
      res.status(403).json({ ok: false, error: 'Open registration is disabled on this registry.' });
      return;
    }
    const username = String(req.body?.username || '').trim().toLowerCase();
    const password = String(req.body?.password || '');
    if (!USERNAME_RE.test(username)) {
      res.status(400).json({ ok: false, error: 'Username must be 3-32 chars [a-z0-9_-] starting with a letter.' });
      return;
    }
    if (password.length < 8 || password.length > 128) {
      res.status(400).json({ ok: false, error: 'Password must be 8-128 characters.' });
      return;
    }
    const db = loadDb();
    if (db.users[username]) {
      res.status(409).json({ ok: false, error: `Username '${username}' is already registered.` });
      return;
    }
    const { salt, hash } = hashPassword(password);
    const isFirstUser = Object.keys(db.users).length === 0;
    db.users[username] = {
      username,
      passwordSalt: salt,
      passwordHash: hash,
      role: isFirstUser ? 'admin' : 'user',
      createdAt: new Date().toISOString(),
    };
    const rawToken = 'muz_' + crypto.randomBytes(32).toString('hex');
    const expiresAt = new Date(Date.now() + tokenTtlHours * 3600_000).toISOString();
    db.tokens.push({
      tokenHash: sha256Hex(rawToken),
      username,
      label: 'register',
      createdAt: new Date().toISOString(),
      expiresAt,
      revoked: false,
    });
    saveDb(db);
    res.status(201).json({
      ok: true,
      user: { username, role: db.users[username].role },
      token: rawToken,
      expiresAt,
    });
  });

  router.post('/v1/auth/login', (req, res) => {
    res.setHeader('Cache-Control', 'no-store');
    if (!authLimiter.allow(`login:${req.ip || 'local'}`)) {
      res.status(429).json({ ok: false, error: 'Too many login attempts.' });
      return;
    }
    const username = String(req.body?.username || '').trim().toLowerCase();
    const password = String(req.body?.password || '');
    const db = loadDb();
    const user = db.users[username];
    if (!user || !verifyPassword(password, user)) {
      res.status(401).json({ ok: false, error: 'Invalid username or password.' });
      return;
    }
    const rawToken = 'muz_' + crypto.randomBytes(32).toString('hex');
    const expiresAt = new Date(Date.now() + tokenTtlHours * 3600_000).toISOString();
    // Prune expired/revoked tokens opportunistically
    const nowMs = Date.now();
    db.tokens = db.tokens.filter((t) => !t.revoked && Date.parse(t.expiresAt) > nowMs);
    db.tokens.push({
      tokenHash: sha256Hex(rawToken),
      username: user.username,
      label: String(req.body?.label || 'cli').slice(0, 64),
      createdAt: new Date().toISOString(),
      expiresAt,
      revoked: false,
    });
    saveDb(db);
    res.json({
      ok: true,
      user: { username: user.username, role: user.role },
      token: rawToken,
      expiresAt,
    });
  });

  router.post('/v1/auth/logout', requireAuth, (req: AuthedRequest, res) => {
    const db = loadDb();
    for (const t of db.tokens) {
      if (t.tokenHash === req.muzTokenHash) t.revoked = true;
    }
    saveDb(db);
    res.json({ ok: true });
  });

  router.get('/v1/auth/me', requireAuth, (req: AuthedRequest, res) => {
    const u = req.muzUser!;
    res.json({ ok: true, user: { username: u.username, role: u.role, createdAt: u.createdAt } });
  });

  // ---- Search & Info ----
  router.get('/v1/packages', (req, res) => {
    const q = String(req.query.q || '').trim().toLowerCase();
    const db = loadDb();
    const items = Object.values(db.packages)
      .filter((p) => {
        if (!q) return true;
        return p.name.toLowerCase().includes(q) || p.description.toLowerCase().includes(q);
      })
      .sort((a, b) => a.name.localeCompare(b.name))
      .map(serializePkg);
    res.json({ ok: true, protocol: REGISTRY_PROTOCOL, packages: items });
  });

  router.get('/v1/packages/:name', (req, res) => {
    const name = String(req.params.name || '').trim();
    if (!PKG_NAME_RE.test(name)) {
      res.status(400).json({ ok: false, error: 'Invalid package name.' });
      return;
    }
    const db = loadDb();
    const pkg = db.packages[name];
    if (!pkg) {
      res.status(404).json({ ok: false, error: `Package '${name}' not found.` });
      return;
    }
    res.json({ ok: true, package: serializePkg(pkg) });
  });

  // ---- Collaborator Management (registered before /:name/:version) ----
  router.put('/v1/packages/:name/collaborators', requireAuth, (req: AuthedRequest, res) => {
    const name = String(req.params.name || '').trim();
    const targetUser = String(req.body?.username || '').trim().toLowerCase();
    const role = req.body?.role === 'read' ? 'read' : 'maintainer';
    const db = loadDb();
    const pkg = db.packages[name];
    if (!pkg) {
      res.status(404).json({ ok: false, error: `Package '${name}' not found.` });
      return;
    }
    if (!canManageCollaborators(req.muzUser!, pkg)) {
      res.status(403).json({ ok: false, error: 'Only the package owner or admin can manage collaborators.' });
      return;
    }
    if (!db.users[targetUser]) {
      res.status(404).json({ ok: false, error: `User '${targetUser}' does not exist.` });
      return;
    }
    pkg.collaborators[targetUser] = role;
    pkg.updatedAt = new Date().toISOString();
    saveDb(db);
    res.json({ ok: true, name, collaborators: pkg.collaborators });
  });

  router.delete('/v1/packages/:name/collaborators/:username', requireAuth, (req: AuthedRequest, res) => {
    const name = String(req.params.name || '').trim();
    const targetUser = String(req.params.username || '').trim().toLowerCase();
    const db = loadDb();
    const pkg = db.packages[name];
    if (!pkg) {
      res.status(404).json({ ok: false, error: `Package '${name}' not found.` });
      return;
    }
    if (!canManageCollaborators(req.muzUser!, pkg)) {
      res.status(403).json({ ok: false, error: 'Only the package owner or admin can manage collaborators.' });
      return;
    }
    delete pkg.collaborators[targetUser];
    pkg.updatedAt = new Date().toISOString();
    saveDb(db);
    res.json({ ok: true, name, collaborators: pkg.collaborators });
  });

  // ---- Publish (immutable versioned upload with integrity check) ----
  router.put('/v1/packages/:name/:version', requireAuth, (req: AuthedRequest, res) => {
    const name = String(req.params.name || '').trim();
    const version = String(req.params.version || '').trim();
    if (!PKG_NAME_RE.test(name)) {
      res.status(400).json({ ok: false, error: `Invalid package name '${name}'.` });
      return;
    }
    if (!parseSemVer(version)) {
      res.status(400).json({ ok: false, error: `Invalid SemVer version '${version}'.` });
      return;
    }

    let archiveBuf: Buffer;
    let description = '';
    let entry = 'src/main.muz';
    let dependencies: Record<string, string> = {};
    let claimedSha = '';

    if (Buffer.isBuffer(req.body)) {
      archiveBuf = req.body;
      description = String(req.headers['x-muz-description'] || '').slice(0, 500);
      entry = String(req.headers['x-muz-entry'] || 'src/main.muz').slice(0, 160);
      claimedSha = String(req.headers['x-muz-sha256'] || '').trim().toLowerCase();
      const rawDeps = req.headers['x-muz-dependencies'];
      if (typeof rawDeps === 'string' && rawDeps.trim()) {
        try {
          const parsedDeps = JSON.parse(rawDeps);
          if (parsedDeps && typeof parsedDeps === 'object' && !Array.isArray(parsedDeps)) {
            for (const [k, v] of Object.entries(parsedDeps)) {
              if (PKG_NAME_RE.test(k) && typeof v === 'string') dependencies[k] = v.slice(0, 64);
            }
          }
        } catch {
          res.status(400).json({ ok: false, error: 'Invalid X-Muz-Dependencies JSON header.' });
          return;
        }
      }
    } else if (req.body && typeof req.body === 'object' && typeof req.body.archiveBase64 === 'string') {
      try {
        archiveBuf = Buffer.from(req.body.archiveBase64, 'base64');
      } catch {
        res.status(400).json({ ok: false, error: 'Invalid base64 archive payload.' });
        return;
      }
      description = String(req.body.description || '').slice(0, 500);
      entry = String(req.body.entry || 'src/main.muz').slice(0, 160);
      claimedSha = String(req.body.sha256 || '').trim().toLowerCase();
      if (req.body.dependencies && typeof req.body.dependencies === 'object' && !Array.isArray(req.body.dependencies)) {
        for (const [k, v] of Object.entries(req.body.dependencies)) {
          if (PKG_NAME_RE.test(k) && typeof v === 'string') dependencies[k] = v.slice(0, 64);
        }
      }
    } else {
      res.status(400).json({ ok: false, error: 'Expected application/octet-stream archive or JSON { archiveBase64 }.' });
      return;
    }

    if (archiveBuf.length > maxUploadBytes) {
      res.status(413).json({ ok: false, error: `Archive exceeds maximum size (${maxUploadBytes} bytes).` });
      return;
    }

    const valid = validateMuzArchive(archiveBuf);
    if (!valid.ok || !valid.format) {
      res.status(400).json({ ok: false, error: valid.error || 'Invalid archive format.' });
      return;
    }

    const computedSha = sha256Hex(archiveBuf);
    if (claimedSha) {
      const cleanClaimed = claimedSha.startsWith('sha256:') ? claimedSha.slice(7) : claimedSha;
      if (!SHA256_HEX_RE.test(cleanClaimed) || cleanClaimed !== computedSha) {
        res.status(400).json({ ok: false, error: 'SHA-256 integrity mismatch on upload.' });
        return;
      }
    }

    const user = req.muzUser!;
    const db = loadDb();
    const existing = db.packages[name];
    if (!canPublish(user, existing)) {
      res.status(403).json({ ok: false, error: `User '${user.username}' is not authorized to publish '${name}'.` });
      return;
    }
    if (existing && existing.versions[version]) {
      res.status(409).json({ ok: false, error: `Version '${name}@${version}' already exists (versions are immutable).` });
      return;
    }

    const blobPath = safeResolveUnder(blobsDir, `${computedSha}.bin`);
    if (!fs.existsSync(blobPath)) {
      const tmpBlob = safeResolveUnder(blobsDir, `.${computedSha}.${process.pid}.tmp`);
      fs.writeFileSync(tmpBlob, archiveBuf);
      fs.renameSync(tmpBlob, blobPath);
    }

    const now = new Date().toISOString();
    const pkg: RegistryPackageRecord = existing || {
      name,
      owner: user.username,
      collaborators: {},
      description,
      latest: version,
      updatedAt: now,
      versions: {},
    };
    if (description) pkg.description = description;
    pkg.updatedAt = now;
    pkg.versions[version] = {
      version,
      sha256: computedSha,
      integrity: `sha256:${computedSha}`,
      sizeBytes: archiveBuf.length,
      format: valid.format,
      description: description || pkg.description,
      entry,
      dependencies,
      publishedBy: user.username,
      publishedAt: now,
      yanked: false,
      yankReason: '',
      downloads: 0,
    };
    refreshLatest(pkg);
    db.packages[name] = pkg;
    saveDb(db);

    res.status(201).json({
      ok: true,
      name,
      version,
      sha256: computedSha,
      integrity: `sha256:${computedSha}`,
      sizeBytes: archiveBuf.length,
      format: valid.format,
      owner: pkg.owner,
    });
  });

  // ---- Download ----
  router.get('/v1/packages/:name/:version/download', (req, res) => {
    const name = String(req.params.name || '').trim();
    const version = String(req.params.version || '').trim();
    if (!PKG_NAME_RE.test(name) || !parseSemVer(version)) {
      res.status(400).json({ ok: false, error: 'Invalid package name or version.' });
      return;
    }
    const db = loadDb();
    const pkg = db.packages[name];
    const ver = pkg?.versions[version];
    if (!pkg || !ver) {
      res.status(404).json({ ok: false, error: `Package version '${name}@${version}' not found.` });
      return;
    }
    if (!SHA256_HEX_RE.test(ver.sha256)) {
      res.status(500).json({ ok: false, error: 'Corrupt package integrity metadata.' });
      return;
    }
    const blobPath = safeResolveUnder(blobsDir, `${ver.sha256}.bin`);
    if (!fs.existsSync(blobPath)) {
      res.status(404).json({ ok: false, error: 'Package archive blob missing on server.' });
      return;
    }
    const data = fs.readFileSync(blobPath);
    const actualSha = sha256Hex(data);
    if (actualSha !== ver.sha256) {
      res.status(500).json({ ok: false, error: 'Server blob integrity verification failed.' });
      return;
    }
    ver.downloads += 1;
    saveDb(db);
    res.setHeader('Content-Type', 'application/octet-stream');
    res.setHeader('X-Muz-Integrity', ver.integrity);
    res.setHeader('X-Muz-Sha256', ver.sha256);
    res.setHeader('X-Muz-Yanked', ver.yanked ? 'true' : 'false');
    res.setHeader('Content-Disposition', `attachment; filename="${name}-${version}.${ver.format}"`);
    res.send(data);
  });

  // ---- Yank / Unyank ----
  router.post('/v1/packages/:name/:version/yank', requireAuth, (req: AuthedRequest, res) => {
    const name = String(req.params.name || '').trim();
    const version = String(req.params.version || '').trim();
    const db = loadDb();
    const pkg = db.packages[name];
    if (!pkg || !pkg.versions[version]) {
      res.status(404).json({ ok: false, error: `Package version '${name}@${version}' not found.` });
      return;
    }
    if (!canPublish(req.muzUser!, pkg)) {
      res.status(403).json({ ok: false, error: 'Not authorized to yank this package version.' });
      return;
    }
    pkg.versions[version].yanked = true;
    pkg.versions[version].yankReason = String(req.body?.reason || 'yanked').slice(0, 200);
    pkg.updatedAt = new Date().toISOString();
    refreshLatest(pkg);
    saveDb(db);
    res.json({ ok: true, name, version, yanked: true, latest: pkg.latest });
  });

  router.post('/v1/packages/:name/:version/unyank', requireAuth, (req: AuthedRequest, res) => {
    const name = String(req.params.name || '').trim();
    const version = String(req.params.version || '').trim();
    const db = loadDb();
    const pkg = db.packages[name];
    if (!pkg || !pkg.versions[version]) {
      res.status(404).json({ ok: false, error: `Package version '${name}@${version}' not found.` });
      return;
    }
    if (!canPublish(req.muzUser!, pkg)) {
      res.status(403).json({ ok: false, error: 'Not authorized to unyank this package version.' });
      return;
    }
    pkg.versions[version].yanked = false;
    pkg.versions[version].yankReason = '';
    pkg.updatedAt = new Date().toISOString();
    refreshLatest(pkg);
    saveDb(db);
    res.json({ ok: true, name, version, yanked: false, latest: pkg.latest });
  });



  // ---- Server-side SemVer Dependency Resolution ----
  router.post('/v1/resolve', (req, res) => {
    const deps = req.body?.dependencies;
    if (!deps || typeof deps !== 'object' || Array.isArray(deps)) {
      res.status(400).json({ ok: false, error: 'Expected JSON body { dependencies: { name: constraint } }.' });
      return;
    }
    const db = loadDb();
    const resolved: Record<string, { version: string; integrity: string; sha256: string; dependencies: Record<string, string> }> = {};
    const queue: Array<{ name: string; constraint: string; requestedBy: string }> = [];
    for (const [k, v] of Object.entries(deps)) {
      if (typeof v === 'string') queue.push({ name: k, constraint: v, requestedBy: 'root' });
    }

    let steps = 0;
    while (queue.length > 0 && steps++ < 256) {
      const { name, constraint, requestedBy } = queue.shift()!;
      if (!PKG_NAME_RE.test(name)) {
        res.status(400).json({ ok: false, error: `Invalid dependency name '${name}'.` });
        return;
      }
      const pkg = db.packages[name];
      if (!pkg) {
        res.status(404).json({ ok: false, error: `Dependency '${name}' (requested by ${requestedBy}) not found in registry.` });
        return;
      }
      if (resolved[name]) {
        if (!satisfiesConstraint(resolved[name].version, constraint)) {
          res.status(409).json({
            ok: false,
            error: `Version conflict for '${name}': locked ${resolved[name].version} does not satisfy '${constraint}' (requested by ${requestedBy}).`,
          });
          return;
        }
        continue;
      }
      const chosen = pickBestVersion(pkg, constraint);
      if (!chosen) {
        res.status(404).json({
          ok: false,
          error: `No non-yanked version of '${name}' satisfies '${constraint}' (requested by ${requestedBy}).`,
        });
        return;
      }
      resolved[name] = {
        version: chosen.version,
        integrity: chosen.integrity,
        sha256: chosen.sha256,
        dependencies: chosen.dependencies,
      };
      for (const [depName, depConstraint] of Object.entries(chosen.dependencies)) {
        queue.push({ name: depName, constraint: depConstraint, requestedBy: `${name}@${chosen.version}` });
      }
    }

    res.json({ ok: true, protocol: REGISTRY_PROTOCOL, resolved });
  });

  return router;
}
