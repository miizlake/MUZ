# MUZ 0.9.2 — Hosted Package Registry (`muz-registry-http-v1`)

MUZ 0.9.2 extends the local directory registry (`muz-registry-v1`) with a **self-hostable HTTP registry server and CLI client** (`registry-server/`).

## Security Design
- Passwords hashed with `crypto.scryptSync` + 16-byte random salt, verified with `crypto.timingSafeEqual`.
- Opaque Bearer tokens (`muz_<64 hex>`) stored **only as SHA-256 hashes** with expiry and revocation (`POST /v1/auth/logout`).
- Workbench UI keeps auth tokens strictly in React memory (never `localStorage` or `sessionStorage`).
- CLI passes Bearer tokens via `curl --config -` over stdin pipe (never in process `argv`).
- Atomic JSON metadata writes + content-addressed SHA-256 blob storage under `MUZ_REGISTRY_DATA_DIR`, strictly confined via `path.resolve` + trailing `path.sep`.
- Validates `MUZPKG01` and `MUZAPP01` archive headers and rejects path traversal, duplicate entries, trailing bytes, and SHA-256 mismatches.
- Enforces immutable versions (`409 Conflict` on re-publish), ownership/collaborator permissions (`owner`, `maintainer`, `read`), sliding-window rate limiting, and `X-Content-Type-Options: nosniff`.
- Zero hardcoded secrets and zero wildcard CORS on authenticated routes.

## API Endpoints
- `GET /v1/health`
- `POST /v1/auth/register` / `POST /v1/auth/login` / `POST /v1/auth/logout` / `GET /v1/auth/me`
- `GET /v1/packages?q=...` / `GET /v1/packages/:name`
- `PUT /v1/packages/:name/:version` (raw `application/octet-stream` or `{ archiveBase64, sha256, ... }`)
- `GET /v1/packages/:name/:version/download` (returns `X-Muz-Integrity` & `X-Muz-Sha256`)
- `POST /v1/packages/:name/:version/yank` / `POST /v1/packages/:name/:version/unyank`
- `PUT /v1/packages/:name/collaborators` / `DELETE /v1/packages/:name/collaborators/:username`
- `POST /v1/resolve` (transitive SemVer resolution skipping yanked versions)

## CLI Usage
```bash
# Start standalone server
./build/muz registry serve --port 4873 --data-dir ./registry-data

# Client operations
./build/muz registry register --url http://127.0.0.1:4873 --user alice --password '<password>'
./build/muz registry publish myapp 0.9.2 --file dist/myapp-0.9.2.muzapp --url http://127.0.0.1:4873 --token '<token>'
./build/muz registry search myapp --url http://127.0.0.1:4873
./build/muz registry download myapp 0.9.2 --url http://127.0.0.1:4873 --out myapp.muzapp
./build/muz registry yank myapp 0.9.2 --url http://127.0.0.1:4873 --token '<token>'
./build/muz registry resolve myapp=^0.9.0 --url http://127.0.0.1:4873
```

## Self-Hosting with Docker Compose
See `registry-server/Dockerfile`, `registry-server/docker-compose.yml`, and `registry-server/.env.example`.
No public cloud registry is operated by this repository; teams deploy their own instance behind TLS.
