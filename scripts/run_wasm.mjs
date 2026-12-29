#!/usr/bin/env node
// MUZ 0.9.4 — Genuine WebAssembly + WASI Runtime Executor
// Executes real .wasm binaries using Node.js native WebAssembly engine and node:wasi
// with strict capability isolation: zero filesystem preopens, zero host env vars.
import fs from 'node:fs';
import { WASI } from 'node:wasi';

function parseArgs(argv) {
  const opts = {
    wasmPath: '',
    exportName: '',
    fnArgs: [],
    maxMemoryPages: 256,
    json: false,
    wasiArgs: [],
  };
  let i = 0;
  while (i < argv.length) {
    const a = argv[i];
    if (a === '--export' && i + 1 < argv.length) {
      opts.exportName = argv[++i];
    } else if (a === '--max-memory-pages' && i + 1 < argv.length) {
      opts.maxMemoryPages = Math.max(1, Number.parseInt(argv[++i], 10) || 256);
    } else if (a === '--arg' && i + 1 < argv.length) {
      opts.fnArgs.push(argv[++i]);
    } else if (a === '--json') {
      opts.json = true;
    } else if (a === '--') {
      opts.wasiArgs = argv.slice(i + 1);
      break;
    } else if (!opts.wasmPath) {
      opts.wasmPath = a;
    } else {
      throw new Error(`Unknown argument: ${a}`);
    }
    i++;
  }
  return opts;
}

function parseNumericArg(raw) {
  if (raw === 'true') return 1;
  if (raw === 'false') return 0;
  if (raw.includes('.') || raw.includes('e') || raw.includes('E')) {
    const f = Number(raw);
    if (!Number.isFinite(f)) throw new Error(`Invalid float argument: ${raw}`);
    return f;
  }
  if (/^-?\d+$/.test(raw)) {
    return BigInt(raw);
  }
  throw new Error(`Unsupported WASM CLI argument (expected int/float/bool): ${raw}`);
}

function convertArgForParam(raw, paramKind) {
  const v = parseNumericArg(raw);
  if (paramKind === 'i32') return Number(v) | 0;
  if (paramKind === 'i64') return typeof v === 'bigint' ? v : BigInt(Math.trunc(Number(v)));
  if (paramKind === 'f64' || paramKind === 'f32') return Number(v);
  return v;
}

function inspectMemoryLimitsFromBytes(bytes) {
  // Scan section 5 (Memory) quickly to verify declared initial/max pages before instantiation
  let off = 8;
  const readULEB = () => {
    let result = 0;
    let shift = 0;
    while (off < bytes.length) {
      const b = bytes[off++];
      result |= (b & 0x7f) << shift;
      if ((b & 0x80) === 0) return result >>> 0;
      shift += 7;
      if (shift > 35) throw new Error('Malformed LEB128 in WASM memory section');
    }
    throw new Error('Truncated LEB128 in WASM');
  };
  let initialPages = 0;
  let maxPages = null;
  while (off < bytes.length) {
    const id = bytes[off++];
    const size = readULEB();
    const end = off + size;
    if (end > bytes.length) break;
    if (id === 5) {
      const count = readULEB();
      if (count > 0) {
        const flags = bytes[off++];
        initialPages = readULEB();
        if (flags & 1) {
          maxPages = readULEB();
        }
      }
      break;
    }
    off = end;
  }
  return { initialPages, maxPages };
}

async function main() {
  const t0 = performance.now();
  const opts = parseArgs(process.argv.slice(2));
  if (!opts.wasmPath) {
    throw new Error('Usage: run_wasm.mjs <file.wasm> [--export <fn>] [--arg <val>] [--max-memory-pages <N>] [--json]');
  }

  const bytes = fs.readFileSync(opts.wasmPath);
  if (bytes.length < 8 || bytes[0] !== 0x00 || bytes[1] !== 0x61 || bytes[2] !== 0x73 || bytes[3] !== 0x6d) {
    throw new Error('Invalid WebAssembly binary: missing \\0asm magic header.');
  }

  if (!WebAssembly.validate(bytes)) {
    throw new Error('WebAssembly.validate() rejected module binary.');
  }

  const memLimits = inspectMemoryLimitsFromBytes(bytes);
  if (memLimits.initialPages > opts.maxMemoryPages) {
    throw new Error(`WASM initial memory (${memLimits.initialPages} pages) exceeds limit (${opts.maxMemoryPages} pages).`);
  }

  const module = await WebAssembly.compile(bytes);
  const importsMeta = WebAssembly.Module.imports(module);
  const usesWasi = importsMeta.some((imp) => imp.module === 'wasi_snapshot_preview1');

  let wasi = null;
  const importObject = {};
  if (usesWasi) {
    // Reject any unexpected non-WASI imports for strict isolation
    for (const imp of importsMeta) {
      if (imp.module !== 'wasi_snapshot_preview1') {
        throw new Error(`Disallowed WASM import module: '${imp.module}.${imp.name}'.`);
      }
      if (imp.kind === 'function' && !['fd_write', 'proc_exit'].includes(imp.name)) {
        throw new Error(`Disallowed WASI import function: '${imp.name}'. Only fd_write and proc_exit are permitted.`);
      }
    }
    wasi = new WASI({
      version: 'preview1',
      args: [opts.wasmPath, ...opts.wasiArgs],
      env: {},        // Zero host environment variable leakage
      preopens: {},   // Zero host filesystem access
      returnOnExit: true,
    });
    importObject.wasi_snapshot_preview1 = wasi.wasiImport;
  } else if (importsMeta.length > 0) {
    const first = importsMeta[0];
    throw new Error(`Unexpected import '${first.module}.${first.name}' in standalone WASM module.`);
  }

  const instance = await WebAssembly.instantiate(module, importObject);
  const mem = instance.exports.memory;
  if (mem && mem instanceof WebAssembly.Memory) {
    const pages = mem.buffer.byteLength / 65536;
    if (pages > opts.maxMemoryPages) {
      throw new Error(`WASM runtime memory (${pages} pages) exceeds limit (${opts.maxMemoryPages} pages).`);
    }
  }

  let exitCode = 0;
  let returnValue = '';
  if (opts.exportName) {
    const fn = instance.exports[opts.exportName];
    if (typeof fn !== 'function') {
      throw new Error(`Exported function '${opts.exportName}' not found in WASM module.`);
    }
    const callArgs = opts.fnArgs.map((a) => parseNumericArg(a));
    // Reconcile int64 vs number if needed on first attempt
    let result;
    try {
      result = fn(...callArgs);
    } catch (err) {
      if (String(err).includes('BigInt')) {
        const coerced = callArgs.map((v) => (typeof v === 'bigint' ? Number(v) : BigInt(Math.trunc(Number(v)))));
        result = fn(...coerced);
      } else {
        throw err;
      }
    }
    if (result !== undefined) {
      returnValue = typeof result === 'bigint' ? result.toString() : String(result);
    }
  } else if (wasi && typeof instance.exports._start === 'function') {
    const rc = wasi.start(instance);
    exitCode = typeof rc === 'number' ? rc : 0;
  } else if (typeof instance.exports._start === 'function') {
    instance.exports._start();
  } else if (typeof instance.exports.main === 'function') {
    const rc = instance.exports.main();
    if (typeof rc === 'bigint') {
      returnValue = rc.toString();
      exitCode = Number(rc);
    } else if (typeof rc === 'number') {
      returnValue = String(rc);
      exitCode = rc | 0;
    }
  } else {
    throw new Error('WASM module has no _start or main export. Specify --export <fn>.');
  }

  if (mem && mem instanceof WebAssembly.Memory) {
    const pages = mem.buffer.byteLength / 65536;
    if (pages > opts.maxMemoryPages) {
      throw new Error(`WASM final memory (${pages} pages) exceeds limit (${opts.maxMemoryPages} pages).`);
    }
  }

  const durationMs = performance.now() - t0;
  if (opts.json) {
    process.stdout.write(
      JSON.stringify({
        ok: true,
        exitCode,
        returnValue,
        durationMs,
        runtimeName: `node-${process.version}-wasi`,
        usesWasi,
      }) + '\n'
    );
  } else if (returnValue && !opts.exportName) {
    // Only emit exit code via process.exitCode for non-explicit entry
  } else if (returnValue && opts.exportName) {
    process.stdout.write(returnValue + '\n');
  }
  process.exitCode = exitCode;
}

main().catch((err) => {
  const msg = err instanceof Error ? err.message : String(err);
  process.stderr.write(`[MUZ WASM Runtime Error] ${msg}\n`);
  process.exitCode = 1;
});
