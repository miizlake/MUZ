#!/usr/bin/env node
// MUZ 0.9.4 — Standalone Hosted Package Registry HTTP Integration & Security Tests
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';

function makeValidMuzAppArchive(entries) {
  const parts = [];
  const header = Buffer.alloc(16);
  header.write('MUZAPP01', 0, 'ascii');
  header.writeUInt32BE(1, 8);
  header.writeUInt32BE(entries.length, 12);
  parts.push(header);
  for (const [rel, data] of entries) {
    const rb = Buffer.from(rel, 'utf8');
    const db = Buffer.isBuffer(data) ? data : Buffer.from(data, 'utf8');
    const rlen = Buffer.alloc(4); rlen.writeUInt32BE(rb.length, 0);
    const dlen = Buffer.alloc(4); dlen.writeUInt32BE(db.length, 0);
    parts.push(rlen, rb, dlen, db);
  }
  return Buffer.concat(parts);
}

function sha256(buf) {
  return crypto.createHash('sha256').update(buf).digest('hex');
}

async function waitForHealth(baseUrl, timeoutMs = 8000) {
  const start = Date.now();
  while (Date.now() - start < timeoutMs) {
    try {
      const r = await fetch(`${baseUrl}/v1/health`);
      if (r.ok) return await r.json();
    } catch {
      // retry
    }
    await new Promise((r) => setTimeout(r, 100));
  }
  throw new Error('Registry server failed to become healthy in time.');
}

async function run() {
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-reg-test-'));
  const port = 14873 + Math.floor(Math.random() * 1000);
  const baseUrl = `http://127.0.0.1:${port}`;
  const proc = spawn(process.execPath, ['--experimental-strip-types', 'registry-server/server.ts'], {
    env: {
      ...process.env,
      PORT: String(port),
      HOST: '127.0.0.1',
      MUZ_REGISTRY_DATA_DIR: tmpDir,
      MUZ_REGISTRY_OPEN_REGISTRATION: 'true',
    },
    stdio: ['ignore', 'pipe', 'pipe'],
  });

  try {
    const health = await waitForHealth(baseUrl);
    assert.equal(health.ok, true);
    assert.equal(health.protocol, 'muz-registry-http-v1');
    assert.equal(health.version, '0.9.4');

    // 1. Register alice (first user -> admin) and bob (user)
    const regAlice = await fetch(`${baseUrl}/v1/auth/register`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ username: 'alice', password: 'password1234' }),
    });
    assert.equal(regAlice.status, 201);
    const alice = await regAlice.json();
    assert.equal(alice.user.role, 'admin');
    assert.ok(alice.token.startsWith('muz_'));

    // Duplicate registration rejected
    const dup = await fetch(`${baseUrl}/v1/auth/register`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ username: 'alice', password: 'password1234' }),
    });
    assert.equal(dup.status, 409);

    // Wrong password rejected
    const badLogin = await fetch(`${baseUrl}/v1/auth/login`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ username: 'alice', password: 'wrongpassword' }),
    });
    assert.equal(badLogin.status, 401);

    const regBob = await fetch(`${baseUrl}/v1/auth/register`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ username: 'bob', password: 'bobpassword123' }),
    });
    assert.equal(regBob.status, 201);
    const bob = await regBob.json();
    assert.equal(bob.user.role, 'user');

    // Ensure plaintext tokens are NOT persisted in db.json (only SHA-256 hashes!)
    const dbRaw = fs.readFileSync(path.join(tmpDir, 'db.json'), 'utf8');
    assert.equal(dbRaw.includes(alice.token), false, 'Plaintext token leaked in db.json!');
    assert.equal(dbRaw.includes('password1234'), false, 'Plaintext password leaked in db.json!');
    assert.ok(dbRaw.includes(sha256(alice.token)), 'Hashed token missing in db.json!');

    // 2. Unauthenticated publish rejected
    const pkgV1 = makeValidMuzAppArchive([['app-manifest.json', '{}'], ['app.mbc', 'MUZBC001']]);
    const pkgV1Sha = sha256(pkgV1);
    const unauth = await fetch(`${baseUrl}/v1/packages/mathlib/1.0.0`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/octet-stream' },
      body: pkgV1,
    });
    assert.equal(unauth.status, 401);

    // 3. Path traversal archive rejected
    const evilArchive = makeValidMuzAppArchive([['../escape.txt', 'boom']]);
    const evilResp = await fetch(`${baseUrl}/v1/packages/evil/1.0.0`, {
      method: 'PUT',
      headers: {
        'Content-Type': 'application/octet-stream',
        Authorization: `Bearer ${bob.token}`,
      },
      body: evilArchive,
    });
    assert.equal(evilResp.status, 400);

    // 4. Integrity mismatch rejected
    const badShaResp = await fetch(`${baseUrl}/v1/packages/mathlib/1.0.0`, {
      method: 'PUT',
      headers: {
        'Content-Type': 'application/octet-stream',
        Authorization: `Bearer ${bob.token}`,
        'X-Muz-Sha256': '0'.repeat(64),
      },
      body: pkgV1,
    });
    assert.equal(badShaResp.status, 400);

    // 5. Bob publishes mathlib@1.0.0 (claims ownership) and 1.2.0
    const pub1 = await fetch(`${baseUrl}/v1/packages/mathlib/1.0.0`, {
      method: 'PUT',
      headers: {
        'Content-Type': 'application/octet-stream',
        Authorization: `Bearer ${bob.token}`,
        'X-Muz-Sha256': pkgV1Sha,
        'X-Muz-Description': 'Math helpers',
      },
      body: pkgV1,
    });
    assert.equal(pub1.status, 201);

    // Duplicate immutable version rejected (409)
    const pubDup = await fetch(`${baseUrl}/v1/packages/mathlib/1.0.0`, {
      method: 'PUT',
      headers: {
        'Content-Type': 'application/octet-stream',
        Authorization: `Bearer ${bob.token}`,
      },
      body: pkgV1,
    });
    assert.equal(pubDup.status, 409);

    // Unauthorized user (charlie) cannot publish or yank bob's package
    const regCharlie = await fetch(`${baseUrl}/v1/auth/register`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ username: 'charlie', password: 'charliepassword' }),
    });
    const charlie = await regCharlie.json();
    const unauthPub = await fetch(`${baseUrl}/v1/packages/mathlib/1.1.0`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/octet-stream', Authorization: `Bearer ${charlie.token}` },
      body: pkgV1,
    });
    assert.equal(unauthPub.status, 403);

    const unauthYank = await fetch(`${baseUrl}/v1/packages/mathlib/1.0.0/yank`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', Authorization: `Bearer ${charlie.token}` },
      body: JSON.stringify({ reason: 'hijack' }),
    });
    assert.equal(unauthYank.status, 403);

    // Collaborator grant allows charlie to publish mathlib@1.2.0
    const grant = await fetch(`${baseUrl}/v1/packages/mathlib/collaborators`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/json', Authorization: `Bearer ${bob.token}` },
      body: JSON.stringify({ username: 'charlie', role: 'maintainer' }),
    });
    assert.equal(grant.status, 200);
    const pkgV2 = makeValidMuzAppArchive([['app-manifest.json', '{"v":2}'], ['app.mbc', 'MUZBC001v2']]);
    const pub2 = await fetch(`${baseUrl}/v1/packages/mathlib/1.2.0`, {
      method: 'PUT',
      headers: { 'Content-Type': 'application/octet-stream', Authorization: `Bearer ${charlie.token}` },
      body: pkgV2,
    });
    assert.equal(pub2.status, 201);

    // 6. Download + SHA-256 verification
    const dl = await fetch(`${baseUrl}/v1/packages/mathlib/1.2.0/download`);
    assert.equal(dl.status, 200);
    const dlBuf = Buffer.from(await dl.arrayBuffer());
    assert.equal(sha256(dlBuf), dl.headers.get('x-muz-sha256'));
    assert.equal(dl.headers.get('x-muz-integrity'), `sha256:${sha256(pkgV2)}`);

    // 7. Dependency resolution picks 1.2.0, then after yanking 1.2.0 picks 1.0.0!
    const res1 = await (await fetch(`${baseUrl}/v1/resolve`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ dependencies: { mathlib: '^1.0.0' } }),
    })).json();
    assert.equal(res1.resolved.mathlib.version, '1.2.0');

    const yankResp = await fetch(`${baseUrl}/v1/packages/mathlib/1.2.0/yank`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json', Authorization: `Bearer ${bob.token}` },
      body: JSON.stringify({ reason: 'regression' }),
    });
    assert.equal(yankResp.status, 200);

    const res2 = await (await fetch(`${baseUrl}/v1/resolve`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ dependencies: { mathlib: '^1.0.0' } }),
    })).json();
    assert.equal(res2.resolved.mathlib.version, '1.0.0');

    // 8. Transitive dependency resolution
    const pubApp = await fetch(`${baseUrl}/v1/packages/myapp/0.1.0`, {
      method: 'PUT',
      headers: {
        'Content-Type': 'application/octet-stream',
        Authorization: `Bearer ${bob.token}`,
        'X-Muz-Dependencies': JSON.stringify({ mathlib: '>=1.0.0' }),
      },
      body: pkgV1,
    });
    assert.equal(pubApp.status, 201);
    const resTrans = await (await fetch(`${baseUrl}/v1/resolve`, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ dependencies: { myapp: '^0.1.0' } }),
    })).json();
    assert.equal(resTrans.resolved.myapp.version, '0.1.0');
    assert.equal(resTrans.resolved.mathlib.version, '1.0.0');

    // 9. Token revocation on logout
    const logout = await fetch(`${baseUrl}/v1/auth/logout`, {
      method: 'POST',
      headers: { Authorization: `Bearer ${bob.token}` },
    });
    assert.equal(logout.status, 200);
    const afterLogout = await fetch(`${baseUrl}/v1/auth/me`, {
      headers: { Authorization: `Bearer ${bob.token}` },
    });
    assert.equal(afterLogout.status, 401);

    console.log('ALL hosted registry integration & security tests PASSED!');
  } finally {
    if (proc.exitCode === null) {
      proc.kill('SIGTERM');
      await new Promise((r) => proc.once('exit', r));
    }
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
}

run().catch((err) => {
  console.error(err);
  process.exit(1);
});
