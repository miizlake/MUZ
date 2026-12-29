# MUZ Self-Hostable Hosted Package Registry (`muz-registry-http-v1`)

A standalone HTTP package registry for MUZ 0.9.2 supporting:
- User registration and login (`scrypt` salted password hashing + `timingSafeEqual`)
- Opaque Bearer tokens (`muz_<hex>`) stored **only as SHA-256 hashes** with expiry and revocation
- Package ownership and collaborator permissions (`owner`, `maintainer`, `read`)
- Immutable versioned publishing with `MUZPKG01`/`MUZAPP01` archive validation & traversal protection
- Content-addressed SHA-256 blob storage and integrity verification on upload and download (`X-Muz-Integrity`)
- Yank / unyank version lifecycle
- Server-side SemVer dependency resolution (`POST /v1/resolve`) skipping yanked versions

## Quick Start (Local)

```bash
node --experimental-strip-types registry-server/server.ts
```

Or via MUZ CLI:

```bash
./build/muz registry serve --port 4873 --data-dir ./registry-data
```

## Quick Start (Docker Compose)

```bash
cp registry-server/.env.example registry-server/.env
# Edit MUZ_REGISTRY_ADMIN_USER and MUZ_REGISTRY_ADMIN_PASSWORD in .env
docker compose -f registry-server/docker-compose.yml up -d --build
```

## Production Notes
- Place behind a TLS-terminating reverse proxy (e.g., Caddy or Nginx) when exposing outside localhost.
- Set `MUZ_REGISTRY_OPEN_REGISTRATION=false` for private team registries.
- Back up `MUZ_REGISTRY_DATA_DIR` (`db.json` and `blobs/`).
- No hosted cloud registry is operated by this repository; operators run their own instance.
