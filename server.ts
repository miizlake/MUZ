import express from 'express';
import { execFile, spawn, type ChildProcess } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { promisify } from 'node:util';
import { createServer as createViteServer } from 'vite';
import { createHostedRegistryRouter } from './registry-server/registryCore.ts';

const execFileAsync = promisify(execFile);
const ROOT_DIR = process.cwd();
const MUZ_BIN = path.join(ROOT_DIR, 'build', 'muz');
const MUZ_TESTS_BIN = path.join(ROOT_DIR, 'build', 'muz_tests');
const EXAMPLES_DIR = path.join(ROOT_DIR, 'examples');
const WORKBENCH_ENV_DIR = path.join(ROOT_DIR, '.muz-workbench');
const activeRuns = new Map<string, ChildProcess>();
const cancelledRuns = new Set<string>();

function ensureWorkbenchDir(): string {
  if (!fs.existsSync(WORKBENCH_ENV_DIR)) {
    fs.mkdirSync(WORKBENCH_ENV_DIR, { recursive: true });
  }
  return WORKBENCH_ENV_DIR;
}

function isValidEnvName(name: unknown): name is string {
  return typeof name === 'string' && /^[a-zA-Z0-9_-]{1,40}$/.test(name);
}

async function ensureBinariesBuilt(includeTests = false): Promise<void> {
  const missingMain = !fs.existsSync(MUZ_BIN);
  const missingTests = includeTests && !fs.existsSync(MUZ_TESTS_BIN);
  if (missingMain || missingTests) {
    const target = includeTests ? 'build/muz_tests' : 'all';
    await execFileAsync('make', ['-j2', target], { cwd: ROOT_DIR, timeout: 60000 });
  }
}

interface ProcessResult {
  stdout: string;
  stderr: string;
  exitCode: number;
  durationMs: number;
  timedOut: boolean;
  cancelled?: boolean;
}

function runProcess(
  binPath: string,
  args: string[],
  stdinText: string,
  timeoutMs = 5000,
  runId?: string
): Promise<ProcessResult> {
  return new Promise((resolve, reject) => {
    const start = performance.now();
    const child = spawn(binPath, args, {
      cwd: ROOT_DIR,
      stdio: ['pipe', 'pipe', 'pipe'],
    });

    if (runId) {
      activeRuns.set(runId, child);
    }

    let stdout = '';
    let stderr = '';
    let timedOut = false;
    let cancelled = false;
    const MAX_BYTES = 512 * 1024;

    const timer = setTimeout(() => {
      timedOut = true;
      child.kill('SIGKILL');
    }, timeoutMs);

    child.stdout.on('data', (chunk: Buffer) => {
      if (stdout.length < MAX_BYTES) {
        stdout += chunk.toString('utf8');
      }
    });

    child.stderr.on('data', (chunk: Buffer) => {
      if (stderr.length < MAX_BYTES) {
        stderr += chunk.toString('utf8');
      }
    });

    child.on('error', (err) => {
      clearTimeout(timer);
      if (runId) activeRuns.delete(runId);
      reject(err);
    });

    child.on('close', (code, signal) => {
      clearTimeout(timer);
      if (runId) {
        cancelled = cancelledRuns.has(runId) || (activeRuns.get(runId) === undefined && signal === 'SIGKILL' && !timedOut);
        cancelledRuns.delete(runId);
        activeRuns.delete(runId);
      }
      const durationMs = Math.round((performance.now() - start) * 10) / 10;
      const errSuffix = timedOut
        ? `\nExecution timed out after ${timeoutMs}ms.`
        : cancelled
          ? '\nExecution cancelled by user.'
          : '';
      resolve({
        stdout,
        stderr: `${stderr}${errSuffix}`,
        exitCode: timedOut ? 124 : cancelled ? 130 : (code ?? 1),
        durationMs,
        timedOut,
        cancelled,
      });
    });

    if (stdinText.length > 0) {
      child.stdin.write(stdinText);
    }
    child.stdin.end();
  });
}

function ensureWorkbenchRegistryDir(): string {
  const regDir = path.join(ensureWorkbenchDir(), 'registry');
  const pkgsDir = path.join(regDir, 'packages');
  if (!fs.existsSync(pkgsDir)) {
    fs.mkdirSync(pkgsDir, { recursive: true });
  }
  const indexPath = path.join(regDir, 'index.json');
  if (!fs.existsSync(indexPath)) {
    fs.writeFileSync(indexPath, JSON.stringify({ protocol: 'muz-registry-v1', packages: {} }, null, 2) + '\n', 'utf8');
  }
  return regDir;
}

async function startServer() {
  const app = express();
  app.use(express.json({ limit: '8mb' }));

  app.get('/api/health', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['--version'], '', 2000);
      res.json({ ok: true, version: result.stdout.trim() });
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Failed to verify binary' });
    }
  });

  app.get('/api/examples', (_req, res) => {
    try {
      const files = fs
        .readdirSync(EXAMPLES_DIR)
        .filter((f) => f.endsWith('.muz'))
        .sort();
      const examples = files.map((filename) => ({
        filename,
        source: fs.readFileSync(path.join(EXAMPLES_DIR, filename), 'utf8'),
      }));
      res.json({ examples });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Failed to load examples' });
    }
  });

  app.post('/api/execute', async (req, res) => {
    const {
      source,
      filename = 'program.muz',
      mode = 'run',
      inspect = 'none',
      stdin = '',
      envName,
      runId,
    } = req.body ?? {};

    if (typeof source !== 'string') {
      res.status(400).json({ error: 'Source must be a string.' });
      return;
    }

    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'program.muz');
    const finalName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-run-'));
    const tempFile = path.join(tempDir, finalName);
    const safeRunId = typeof runId === 'string' && /^[a-zA-Z0-9_-]{1,64}$/.test(runId) ? runId : undefined;

    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(tempFile, source, 'utf8');

      let args: string[];
      let runTargetPath = tempFile;
      if (mode !== 'check' && inspect === 'none' && isValidEnvName(envName)) {
        const wbDir = ensureWorkbenchDir();
        const wbEnvFile = path.join(wbDir, '.muz.envs.json');
        const projSrcDir = path.join(tempDir, 'src');
        fs.mkdirSync(projSrcDir, { recursive: true });
        runTargetPath = path.join(projSrcDir, 'main.muz');
        fs.writeFileSync(runTargetPath, source, 'utf8');
        fs.writeFileSync(
          path.join(tempDir, 'muz.toml'),
          '[package]\nname = "workbench_run"\nversion = "0.1.0"\nentry = "src/main.muz"\n',
          'utf8'
        );
        if (fs.existsSync(wbEnvFile)) {
          fs.copyFileSync(wbEnvFile, path.join(tempDir, '.muz.envs.json'));
        }
        args = ['env', 'run', '--dir', tempDir, '--env', envName];
      } else {
        let maxSteps = '5000000';
        if (mode !== 'check' && isValidEnvName(envName)) {
          try {
            const envRes = await runProcess(
              MUZ_BIN,
              ['env', 'inspect', envName, '--dir', ensureWorkbenchDir(), '--format', 'json'],
              '',
              3000
            );
            if (envRes.exitCode === 0) {
              const parsed = JSON.parse(envRes.stdout);
              const steps = parsed?.permissions?.maxSteps;
              if (typeof steps === 'number' && Number.isFinite(steps) && steps > 0) {
                maxSteps = String(Math.min(steps, 10000000));
              }
            }
          } catch {
            // Fallback to default cap if env inspection fails
          }
        }
        args = [mode === 'check' ? 'check' : 'run', '--max-steps', maxSteps];
        if (inspect === 'tokens') args.push('--tokens');
        else if (inspect === 'ast') args.push('--ast');
        else if (inspect === 'bytecode') args.push('--bytecode');
        args.push(tempFile);
      }

      const result = await runProcess(
        MUZ_BIN,
        args,
        typeof stdin === 'string' ? stdin : '',
        5000,
        safeRunId
      );

      // Normalize temp directory prefix in diagnostics to user's clean filename
      const cleanPath = (text: string) =>
        text
          .split(runTargetPath)
          .join(finalName)
          .split(path.join('src', 'main.muz'))
          .join(finalName)
          .split(tempFile)
          .join(finalName);

      res.json({
        stdout: cleanPath(result.stdout),
        stderr: cleanPath(result.stderr),
        exitCode: result.exitCode,
        durationMs: result.durationMs,
        cancelled: Boolean(result.cancelled),
      });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Execution failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/cancel', (req, res) => {
    const { runId } = req.body ?? {};
    if (typeof runId !== 'string' || !/^[a-zA-Z0-9_-]{1,64}$/.test(runId)) {
      res.status(400).json({ error: 'Invalid runId.' });
      return;
    }
    const child = activeRuns.get(runId);
    if (!child) {
      res.json({ ok: false, cancelled: false, message: 'No active process for runId.' });
      return;
    }
    cancelledRuns.add(runId);
    activeRuns.delete(runId);
    const killed = child.kill('SIGKILL');
    res.json({ ok: true, cancelled: killed });
  });

  app.post('/api/tests', async (_req, res) => {
    try {
      await ensureBinariesBuilt(true);
      const result = await runProcess(MUZ_TESTS_BIN, [], '', 15000);
      res.json({
        stdout: result.stdout,
        stderr: result.stderr,
        exitCode: result.exitCode,
        durationMs: result.durationMs,
      });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Test execution failed' });
    }
  });

  app.post('/api/fmt', async (req, res) => {
    const { source, filename = 'program.muz' } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ error: 'Source must be a string.' });
      return;
    }
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'program.muz');
    const finalName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-fmt-'));
    const tempFile = path.join(tempDir, finalName);
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(tempFile, source, 'utf8');
      const result = await runProcess(MUZ_BIN, ['fmt', '--stdout', tempFile], '', 5000);
      res.json({
        formatted: result.exitCode === 0 ? result.stdout : source,
        stderr: result.stderr.split(tempFile).join(finalName),
        exitCode: result.exitCode,
      });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Format failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/lint', async (req, res) => {
    const { source, filename = 'program.muz' } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ error: 'Source must be a string.' });
      return;
    }
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'program.muz');
    const finalName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-lint-'));
    const tempFile = path.join(tempDir, finalName);
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(tempFile, source, 'utf8');
      const result = await runProcess(MUZ_BIN, ['lint', '--format', 'json', tempFile], '', 5000);
      const cleaned = result.stdout.split(tempFile).join(finalName);
      let issues: unknown[] = [];
      try {
        issues = JSON.parse(cleaned);
      } catch {
        issues = [];
      }
      res.json({ issues, exitCode: result.exitCode, stderr: result.stderr });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Lint failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/doc', async (req, res) => {
    const { source, filename = 'program.muz', format = 'md' } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ error: 'Source must be a string.' });
      return;
    }
    const safeFormat = format === 'html' ? 'html' : 'md';
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'program.muz');
    const finalName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-doc-'));
    const tempFile = path.join(tempDir, finalName);
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(tempFile, source, 'utf8');
      const result = await runProcess(MUZ_BIN, ['doc', '--format', safeFormat, tempFile], '', 5000);
      res.json({
        output: result.stdout.split(tempFile).join(finalName),
        format: safeFormat,
        exitCode: result.exitCode,
      });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Doc generation failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/repl', async (req, res) => {
    const { commands } = req.body ?? {};
    if (!Array.isArray(commands) || commands.some((c) => typeof c !== 'string')) {
      res.status(400).json({ error: 'commands must be an array of strings.' });
      return;
    }
    const bounded = commands.slice(0, 64).join('\n') + '\n:quit\n';
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['repl'], bounded, 5000);
      res.json({ stdout: result.stdout, stderr: result.stderr, exitCode: result.exitCode });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'REPL failed' });
    }
  });

  app.post('/api/debug', async (req, res) => {
    const { source, filename = 'program.muz', breakLine = 1, commands = ['stack', 'locals', 'globals', 'gens', 'tasks', 'continue'] } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ error: 'Source must be a string.' });
      return;
    }
    const lineNum = Number.isInteger(breakLine) && breakLine > 0 ? breakLine : 1;
    const safeCmds = Array.isArray(commands)
      ? commands.filter((c): c is string => typeof c === 'string').slice(0, 32)
      : ['stack', 'locals', 'continue'];
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'program.muz');
    const finalName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-dbg-'));
    const tempFile = path.join(tempDir, finalName);
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(tempFile, source, 'utf8');
      const stdinText = `${safeCmds.join('\n')}\nquit\n`;
      const result = await runProcess(MUZ_BIN, ['debug', '--break', String(lineNum), tempFile], stdinText, 5000);
      res.json({
        stdout: result.stdout.split(tempFile).join(finalName),
        stderr: result.stderr.split(tempFile).join(finalName),
        exitCode: result.exitCode,
      });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Debug session failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/project/create', async (req, res) => {
    const { name, template = 'app' } = req.body ?? {};
    if (typeof name !== 'string' || !/^[a-z][a-z0-9_-]{0,40}$/.test(name)) {
      res.status(400).json({ error: 'Project name must match ^[a-z][a-z0-9_-]{0,40}$.' });
      return;
    }
    const allowed = new Set(['app', 'lib', 'bin', 'multi', 'test', 'docs']);
    const safeTemplate = typeof template === 'string' && allowed.has(template) ? template : 'app';
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-proj-'));
    const projDir = path.join(tempDir, name);
    try {
      await ensureBinariesBuilt(false);
      const createRes = await runProcess(MUZ_BIN, ['new', name, '--template', safeTemplate, '--dir', projDir], '', 5000);
      if (createRes.exitCode !== 0) {
        res.status(400).json({ error: createRes.stderr || 'Project creation failed.' });
        return;
      }
      const files: Array<{ path: string; content: string }> = [];
      const walk = (dir: string) => {
        for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
          const full = path.join(dir, entry.name);
          const resolved = path.resolve(full);
          if (!resolved.startsWith(path.resolve(projDir) + path.sep)) continue;
          if (entry.isDirectory()) walk(full);
          else if (entry.isFile()) {
            files.push({
              path: path.relative(projDir, full).replace(/\\/g, '/'),
              content: fs.readFileSync(full, 'utf8'),
            });
          }
        }
      };
      walk(projDir);
      files.sort((a, b) => a.path.localeCompare(b.path));
      res.json({ name, template: safeTemplate, files });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Project scaffold failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/lsp/symbols', async (req, res) => {
    const { source, filename = 'program.muz' } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ error: 'Source must be a string.' });
      return;
    }
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'program.muz');
    const uri = `file:///${safeName}`;
    const frame = (obj: unknown) => {
      const body = JSON.stringify(obj);
      return `Content-Length: ${Buffer.byteLength(body, 'utf8')}\r\n\r\n${body}`;
    };
    const stream =
      frame({ jsonrpc: '2.0', id: 1, method: 'initialize', params: { capabilities: {} } }) +
      frame({ jsonrpc: '2.0', method: 'textDocument/didOpen', params: { textDocument: { uri, languageId: 'muz', version: 1, text: source } } }) +
      frame({ jsonrpc: '2.0', id: 2, method: 'textDocument/documentSymbol', params: { textDocument: { uri } } }) +
      frame({ jsonrpc: '2.0', id: 3, method: 'shutdown' }) +
      frame({ jsonrpc: '2.0', method: 'exit' });
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['lsp'], stream, 5000);
      res.json({ raw: result.stdout, exitCode: result.exitCode });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'LSP query failed' });
    }
  });

  // --- Phase 8/8.1: Self-Hosting Compiler Routes ---
  app.get('/api/selfhost/info', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['selfhost', 'info', '--format', 'json'], '', 10000);
      if (result.exitCode !== 0) {
        res.status(500).json({ error: result.stderr || 'Failed to read selfhost info' });
        return;
      }
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Selfhost info failed' });
    }
  });

  app.get('/api/selfhost/independence', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['selfhost', 'independence', '--format', 'json'], '', 10000);
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Independence check failed' });
    }
  });

  app.post('/api/selfhost/build', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['selfhost', 'build'], '', 30000);
      res.json({
        ok: result.exitCode === 0,
        stdout: result.stdout,
        stderr: result.stderr,
        exitCode: result.exitCode,
        durationMs: result.durationMs,
      });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Stage 1 build failed' });
    }
  });

  app.post('/api/selfhost/bootstrap', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['selfhost', 'bootstrap', '--format', 'json'], '', 360000);
      try {
        const parsed = JSON.parse(result.stdout);
        res.json(parsed);
      } catch {
        res.status(500).json({
          ok: false,
          error: result.stderr || result.stdout || 'Bootstrap output was not valid JSON',
        });
      }
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Bootstrap failed' });
    }
  });

  app.post('/api/selfhost/test', async (req, res) => {
    const requestedStage = req.body?.stage;
    const allowedStages = new Set(['stage1', 'stage2', 'stage3']);
    const stage = typeof requestedStage === 'string' && allowedStages.has(requestedStage) ? requestedStage : 'stage2';
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(
        MUZ_BIN,
        ['selfhost', 'test', '--stage', stage, '--format', 'json'],
        '',
        360000
      );
      try {
        const parsed = JSON.parse(result.stdout);
        res.json({ stage, ...parsed });
      } catch {
        res.status(500).json({
          ok: false,
          error: result.stderr || result.stdout || 'Differential test output was not valid JSON',
        });
      }
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Differential tests failed' });
    }
  });

  // --- Phase 8/8.1: Execution Environment Routes ---
  app.get('/api/envs', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(
        MUZ_BIN,
        ['env', 'list', '--dir', ensureWorkbenchDir(), '--format', 'json'],
        '',
        5000
      );
      if (result.exitCode !== 0) {
        res.status(500).json({ error: result.stderr || 'Failed to list environments' });
        return;
      }
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Environment list failed' });
    }
  });

  app.post('/api/envs/inspect', async (req, res) => {
    const { name } = req.body ?? {};
    if (name !== undefined && !isValidEnvName(name)) {
      res.status(400).json({ error: 'Invalid environment name.' });
      return;
    }
    try {
      await ensureBinariesBuilt(false);
      const args = ['env', 'inspect'];
      if (name) args.push(name);
      args.push('--dir', ensureWorkbenchDir(), '--format', 'json');
      const result = await runProcess(MUZ_BIN, args, '', 5000);
      if (result.exitCode !== 0) {
        res.status(404).json({ error: result.stderr || 'Environment not found' });
        return;
      }
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Environment inspect failed' });
    }
  });

  app.post('/api/envs/create', async (req, res) => {
    const { name, profile = 'development', maxSteps, maxMemoryBytes, maxCallDepth, allowEnv = true, sandboxStrict = false } = req.body ?? {};
    if (!isValidEnvName(name)) {
      res.status(400).json({ error: 'Environment name must match ^[a-zA-Z0-9_-]{1,40}$.' });
      return;
    }
    const allowedProfiles = new Set(['development', 'testing', 'debugging', 'production', 'sandboxed', 'selfhost-dev']);
    const safeProfile = typeof profile === 'string' && allowedProfiles.has(profile) ? profile : 'development';
    const args = ['env', 'create', name, '--profile', safeProfile, '--dir', ensureWorkbenchDir()];
    if (Number.isInteger(maxSteps) && maxSteps >= 0) args.push('--max-steps', String(maxSteps));
    if (Number.isInteger(maxMemoryBytes) && maxMemoryBytes > 0) args.push('--max-memory', String(maxMemoryBytes));
    if (Number.isInteger(maxCallDepth) && maxCallDepth > 0) args.push('--max-call-depth', String(maxCallDepth));
    if (allowEnv === false) args.push('--deny-env');
    if (sandboxStrict === true) args.push('--strict');
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, args, '', 5000);
      if (result.exitCode !== 0) {
        res.status(400).json({ error: result.stderr || 'Failed to create environment' });
        return;
      }
      res.json({ ok: true, message: result.stdout.trim() });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Environment create failed' });
    }
  });

  app.post('/api/envs/select', async (req, res) => {
    const { name } = req.body ?? {};
    if (!isValidEnvName(name)) {
      res.status(400).json({ error: 'Invalid environment name.' });
      return;
    }
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(
        MUZ_BIN,
        ['env', 'select', name, '--dir', ensureWorkbenchDir()],
        '',
        5000
      );
      if (result.exitCode !== 0) {
        res.status(400).json({ error: result.stderr || 'Failed to select environment' });
        return;
      }
      res.json({ ok: true, message: result.stdout.trim() });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Environment select failed' });
    }
  });

  app.post('/api/envs/delete', async (req, res) => {
    const { name } = req.body ?? {};
    if (!isValidEnvName(name)) {
      res.status(400).json({ error: 'Invalid environment name.' });
      return;
    }
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(
        MUZ_BIN,
        ['env', 'delete', name, '--dir', ensureWorkbenchDir()],
        '',
        5000
      );
      if (result.exitCode !== 0) {
        res.status(400).json({ error: result.stderr || 'Failed to delete environment' });
        return;
      }
      res.json({ ok: true, message: result.stdout.trim() });
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Environment delete failed' });
    }
  });

  // --- Phase 8/8.1: Build Pipeline Route ---
  app.post('/api/build', async (req, res) => {
    const { source, filename = 'main.muz', envName = 'production', projectName = 'workbench_app' } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ error: 'Source must be a string.' });
      return;
    }
    const safeEnv = isValidEnvName(envName) ? envName : 'production';
    const safeProj = typeof projectName === 'string' && /^[a-z][a-z0-9_-]{0,40}$/.test(projectName)
      ? projectName
      : 'workbench_app';
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'main.muz');
    const finalName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-build-'));
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(path.join(tempDir, finalName), source, 'utf8');
      const manifest = [
        '[package]',
        `name = "${safeProj}"`,
        'version = "0.9.4"',
        `entry = "${finalName}"`,
        '',
      ].join('\n');
      fs.writeFileSync(path.join(tempDir, 'muz.toml'), manifest, 'utf8');
      const result = await runProcess(
        MUZ_BIN,
        ['build', '--dir', tempDir, '--env', safeEnv, '--out', path.join(tempDir, 'dist'), '--no-pkg', '--format', 'json'],
        '',
        15000
      );
      try {
        res.json(JSON.parse(result.stdout));
      } catch {
        res.status(500).json({ ok: false, error: result.stderr || result.stdout || 'Build failed' });
      }
    } catch (err) {
      res.status(500).json({ error: err instanceof Error ? err.message : 'Build failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  // --- Phase 9: Platform, Deployment, Packaging, Native/FFI & Distribution Routes ---
  app.get('/api/platform', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['platform', '--format', 'json'], '', 5000);
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Platform inspection failed' });
    }
  });

  app.get('/api/targets', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['targets', '--format', 'json'], '', 5000);
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Target list failed' });
    }
  });

  app.post('/api/deploy/build', async (req, res) => {
    const {
      source,
      filename = 'main.muz',
      projectName = 'workbench_app',
      version = '0.9.4',
      envName = 'production',
      targetId = '',
      mode = 'bytecode',
      release = true,
      includePackage = false,
    } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ ok: false, error: 'Source must be a string.' });
      return;
    }
    const safeEnv = isValidEnvName(envName) ? envName : 'production';
    const safeProj = typeof projectName === 'string' && /^[a-z][a-z0-9_-]{0,40}$/.test(projectName)
      ? projectName
      : 'workbench_app';
    const safeVer = typeof version === 'string' && /^\d+\.\d+\.\d+(-[a-zA-Z0-9.-]+)?$/.test(version)
      ? version
      : '0.9.4';
    const safeMode = mode === 'launcher' || mode === 'executable' ? 'launcher' : 'bytecode';
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'main.muz');
    const finalName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-deploy-'));
    try {
      await ensureBinariesBuilt(false);
      const wbEnvFile = path.join(ensureWorkbenchDir(), '.muz.envs.json');
      if (fs.existsSync(wbEnvFile)) {
        fs.copyFileSync(wbEnvFile, path.join(tempDir, '.muz.envs.json'));
      }
      fs.writeFileSync(path.join(tempDir, finalName), source, 'utf8');
      const manifest = [
        '[package]',
        `name = "${safeProj}"`,
        `version = "${safeVer}"`,
        `entry = "${finalName}"`,
        '',
      ].join('\n');
      fs.writeFileSync(path.join(tempDir, 'muz.toml'), manifest, 'utf8');

      const args = [
        'build',
        '--dir', tempDir,
        '--env', safeEnv,
        '--out', path.join(tempDir, 'dist'),
        safeMode === 'launcher' ? '--launcher' : '--bytecode',
        release !== false ? '--release' : '--debug',
        '--format', 'json',
      ];
      args.push(includePackage ? '--with-pkg' : '--no-pkg');
      if (typeof targetId === 'string' && /^[a-z0-9_-]{2,40}$/.test(targetId)) {
        args.push('--target', targetId);
      }
      const result = await runProcess(MUZ_BIN, args, '', 45000);
      try {
        const parsed = JSON.parse(result.stdout);
        res.status(parsed.ok ? 200 : 400).json(parsed);
      } catch {
        res.status(500).json({ ok: false, error: result.stderr || result.stdout || 'Deployment build failed' });
      }
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Deployment build failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/package/create', async (req, res) => {
    const {
      source,
      filename = 'main.muz',
      projectName = 'workbench_app',
      version = '0.9.4',
      description = 'Packaged MUZ application',
      envName = 'production',
      targetId = '',
      portable = false,
      release = true,
    } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ ok: false, error: 'Source must be a string.' });
      return;
    }
    const safeEnv = isValidEnvName(envName) ? envName : 'production';
    const safeProj = typeof projectName === 'string' && /^[a-z][a-z0-9_-]{0,40}$/.test(projectName)
      ? projectName
      : 'workbench_app';
    const safeVer = typeof version === 'string' && /^\d+\.\d+\.\d+(-[a-zA-Z0-9.-]+)?$/.test(version)
      ? version
      : '0.9.4';
    const safeDesc = typeof description === 'string' ? description.replace(/["\r\n]/g, ' ').slice(0, 160) : '';
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'main.muz');
    const finalName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-pkg-'));
    const outPkg = path.join(tempDir, `${safeProj}-${safeVer}.muzapp`);
    try {
      await ensureBinariesBuilt(false);
      const wbEnvFile = path.join(ensureWorkbenchDir(), '.muz.envs.json');
      if (fs.existsSync(wbEnvFile)) {
        fs.copyFileSync(wbEnvFile, path.join(tempDir, '.muz.envs.json'));
      }
      fs.writeFileSync(path.join(tempDir, finalName), source, 'utf8');
      const manifest = [
        '[package]',
        `name = "${safeProj}"`,
        `version = "${safeVer}"`,
        `description = "${safeDesc}"`,
        `entry = "${finalName}"`,
        '',
      ].join('\n');
      fs.writeFileSync(path.join(tempDir, 'muz.toml'), manifest, 'utf8');

      const args = [
        'package', 'create',
        '--dir', tempDir,
        '--env', safeEnv,
        '--out', outPkg,
        release !== false ? '--release' : '--debug',
        '--format', 'json',
      ];
      if (portable) args.push('--portable');
      if (typeof targetId === 'string' && /^[a-z0-9_-]{2,40}$/.test(targetId)) {
        args.push('--target', targetId);
      }
      const result = await runProcess(MUZ_BIN, args, '', 45000);
      try {
        const parsed = JSON.parse(result.stdout);
        if (parsed.ok && fs.existsSync(outPkg)) {
          parsed.packageBase64 = fs.readFileSync(outPkg).toString('base64');
          parsed.packageFilename = path.basename(outPkg);
        }
        res.status(parsed.ok ? 200 : 400).json(parsed);
      } catch {
        res.status(500).json({ ok: false, error: result.stderr || result.stdout || 'Package creation failed' });
      }
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Package creation failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/package/inspect', async (req, res) => {
    const { packageBase64 } = req.body ?? {};
    if (typeof packageBase64 !== 'string' || packageBase64.length === 0) {
      res.status(400).json({ ok: false, error: 'packageBase64 is required.' });
      return;
    }
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-pinsp-'));
    const pkgPath = path.join(tempDir, 'inspect.muzapp');
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(pkgPath, Buffer.from(packageBase64, 'base64'));
      const result = await runProcess(MUZ_BIN, ['package', 'inspect', pkgPath, '--format', 'json'], '', 5000);
      try {
        const parsed = JSON.parse(result.stdout);
        res.status(parsed.ok ? 200 : 400).json(parsed);
      } catch {
        res.status(400).json({ ok: false, error: result.stderr || 'Failed to inspect package' });
      }
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Inspect failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/package/verify', async (req, res) => {
    const { packageBase64, expectedSha256 = '' } = req.body ?? {};
    if (typeof packageBase64 !== 'string' || packageBase64.length === 0) {
      res.status(400).json({ ok: false, error: 'packageBase64 is required.' });
      return;
    }
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-pver-'));
    const pkgPath = path.join(tempDir, 'verify.muzapp');
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(pkgPath, Buffer.from(packageBase64, 'base64'));
      const args = ['package', 'verify', pkgPath, '--format', 'json'];
      if (typeof expectedSha256 === 'string' && expectedSha256.trim().length > 0) {
        args.push('--sha256', expectedSha256.trim());
      }
      const result = await runProcess(MUZ_BIN, args, '', 5000);
      try {
        const parsed = JSON.parse(result.stdout);
        res.status(parsed.ok ? 200 : 400).json(parsed);
      } catch {
        res.status(400).json({ ok: false, error: result.stderr || 'Package verification failed' });
      }
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Verify failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.get('/api/registry/info', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const regDir = ensureWorkbenchRegistryDir();
      const result = await runProcess(MUZ_BIN, ['registry', 'info', '--registry', regDir, '--format', 'json'], '', 5000);
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Registry info failed' });
    }
  });

  app.get('/api/registry/search', async (req, res) => {
    const query = typeof req.query.q === 'string' ? req.query.q.slice(0, 64) : '';
    try {
      await ensureBinariesBuilt(false);
      const regDir = ensureWorkbenchRegistryDir();
      const result = await runProcess(
        MUZ_BIN,
        ['registry', 'search', '--registry', regDir, '--format', 'json', ...(query ? [query] : [])],
        '',
        5000
      );
      if (result.exitCode !== 0) {
        res.status(400).json({ ok: false, error: result.stderr || 'Registry search failed' });
        return;
      }
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Registry search failed' });
    }
  });

  app.post('/api/registry/publish', async (req, res) => {
    const {
      source,
      filename = 'lib.muz',
      projectName = 'workbench_pkg',
      version = '0.1.0',
      description = 'MUZ Workbench package',
      dryRun = true,
    } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ ok: false, error: 'Source must be a string.' });
      return;
    }
    const safeProj = typeof projectName === 'string' && /^[a-z][a-z0-9_-]{0,40}$/.test(projectName)
      ? projectName
      : 'workbench_pkg';
    const safeVer = typeof version === 'string' && /^\d+\.\d+\.\d+(-[a-zA-Z0-9.-]+)?$/.test(version)
      ? version
      : '0.1.0';
    const safeDesc = typeof description === 'string' ? description.replace(/["\r\n]/g, ' ').slice(0, 160) : '';
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'lib.muz');
    const finalName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-pub-'));
    try {
      await ensureBinariesBuilt(false);
      const regDir = ensureWorkbenchRegistryDir();
      fs.mkdirSync(path.join(tempDir, 'src'), { recursive: true });
      fs.writeFileSync(path.join(tempDir, 'src', finalName), source, 'utf8');
      const manifest = [
        '[package]',
        `name = "${safeProj}"`,
        `version = "${safeVer}"`,
        `description = "${safeDesc}"`,
        `entry = "src/${finalName}"`,
        'kind = "lib"',
        '',
      ].join('\n');
      fs.writeFileSync(path.join(tempDir, 'muz.toml'), manifest, 'utf8');
      const args = [
        'publish',
        '--dir', tempDir,
        '--registry', regDir,
        '--format', 'json',
        ...(dryRun !== false ? ['--dry-run'] : []),
      ];
      const result = await runProcess(MUZ_BIN, args, '', 10000);
      if (result.exitCode !== 0) {
        res.status(400).json({ ok: false, error: result.stderr || result.stdout || 'Publish failed' });
        return;
      }
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Publish failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.get('/api/native/info', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['native', 'info', '--format', 'json'], '', 5000);
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Native info failed' });
    }
  });

  app.post('/api/native/build', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['native', 'build', '--format', 'json'], '', 90000);
      try {
        const parsed = JSON.parse(result.stdout);
        res.status(parsed.ok ? 200 : 500).json(parsed);
      } catch {
        res.status(500).json({ ok: false, error: result.stderr || result.stdout || 'Native build failed' });
      }
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Native build failed' });
    }
  });

  app.get('/api/embed/example', async (req, res) => {
    const lang = req.query.lang === 'cpp' ? 'cpp' : 'c';
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['embed', 'example', '--lang', lang], '', 5000);
      res.json({ ok: result.exitCode === 0, lang, code: result.stdout });
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'Failed to generate example' });
    }
  });

  // ---- MUZ 0.9.2: Genuine WebAssembly (.wasm) & WASI Routes ----
  app.get('/api/wasm/info', async (_req, res) => {
    try {
      await ensureBinariesBuilt(false);
      const result = await runProcess(MUZ_BIN, ['wasm', 'info', '--format', 'json'], '', 5000);
      res.json(JSON.parse(result.stdout));
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'WASM info failed' });
    }
  });

  app.post('/api/wasm/compile', async (req, res) => {
    const { source, filename = 'main.muz', wasi = true, maxMemoryPages = 16 } = req.body ?? {};
    if (typeof source !== 'string') {
      res.status(400).json({ ok: false, error: 'source must be a string.' });
      return;
    }
    const safeName = path.basename(typeof filename === 'string' && filename.trim() ? filename.trim() : 'main.muz');
    const srcName = safeName.endsWith('.muz') ? safeName : `${safeName}.muz`;
    const pages = Math.max(1, Math.min(256, Number.parseInt(String(maxMemoryPages), 10) || 16));
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-wasm-c-'));
    const inPath = path.join(tempDir, srcName);
    const outPath = path.join(tempDir, srcName.replace(/\.muz$/, '.wasm'));
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(inPath, source, 'utf8');
      const args = [
        'wasm', 'compile', inPath, '-o', outPath,
        wasi !== false ? '--wasi' : '--standalone',
        '--max-memory-pages', String(pages),
        '--format', 'json',
      ];
      const result = await runProcess(MUZ_BIN, args, '', 10000);
      const parsed = JSON.parse(result.stdout || '{}');
      if (parsed.ok && fs.existsSync(outPath)) {
        const wasmBytes = fs.readFileSync(outPath);
        parsed.wasmBase64 = wasmBytes.toString('base64');
        parsed.wasmFilename = path.basename(outPath);
        // Also run pure-C++20 section inspection for UI details
        const insp = await runProcess(MUZ_BIN, ['wasm', 'inspect', outPath, '--format', 'json'], '', 5000);
        try {
          parsed.inspection = JSON.parse(insp.stdout);
        } catch {
          // ignore optional inspection parse error
        }
      }
      res.status(parsed.ok ? 200 : 400).json(parsed);
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'WASM compile failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/wasm/validate', async (req, res) => {
    const { wasmBase64 } = req.body ?? {};
    if (typeof wasmBase64 !== 'string' || wasmBase64.length === 0) {
      res.status(400).json({ ok: false, error: 'wasmBase64 is required.' });
      return;
    }
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-wasm-v-'));
    const wasmPath = path.join(tempDir, 'module.wasm');
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(wasmPath, Buffer.from(wasmBase64, 'base64'));
      const result = await runProcess(MUZ_BIN, ['wasm', 'inspect', wasmPath, '--format', 'json'], '', 5000);
      const parsed = JSON.parse(result.stdout || '{}');
      res.status(parsed.valid ? 200 : 400).json(parsed);
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'WASM validate failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  app.post('/api/wasm/run', async (req, res) => {
    const { wasmBase64, exportName = '', args = [], maxMemoryPages = 64, timeoutMs = 5000 } = req.body ?? {};
    if (typeof wasmBase64 !== 'string' || wasmBase64.length === 0) {
      res.status(400).json({ ok: false, error: 'wasmBase64 is required.' });
      return;
    }
    const pages = Math.max(1, Math.min(256, Number.parseInt(String(maxMemoryPages), 10) || 64));
    const timeout = Math.max(100, Math.min(15000, Number.parseInt(String(timeoutMs), 10) || 5000));
    const tempDir = fs.mkdtempSync(path.join(os.tmpdir(), 'muz-wasm-r-'));
    const wasmPath = path.join(tempDir, 'module.wasm');
    try {
      await ensureBinariesBuilt(false);
      fs.writeFileSync(wasmPath, Buffer.from(wasmBase64, 'base64'));
      const cliArgs = [
        'wasm', 'run', wasmPath,
        '--max-memory-pages', String(pages),
        '--timeout-ms', String(timeout),
        '--format', 'json',
      ];
      if (typeof exportName === 'string' && /^[a-zA-Z_][a-zA-Z0-9_]*$/.test(exportName)) {
        cliArgs.push('--export', exportName);
        if (Array.isArray(args)) {
          for (const a of args.slice(0, 16)) {
            cliArgs.push('--arg', String(a).slice(0, 64));
          }
        }
      }
      const result = await runProcess(MUZ_BIN, cliArgs, '', timeout + 2000);
      const parsed = JSON.parse(result.stdout || '{}');
      res.status(parsed.ok ? 200 : 400).json(parsed);
    } catch (err) {
      res.status(500).json({ ok: false, error: err instanceof Error ? err.message : 'WASM execution failed' });
    } finally {
      fs.rmSync(tempDir, { recursive: true, force: true });
    }
  });

  // ---- MUZ 0.9.2: Self-Hostable Hosted HTTP Package Registry ----
  const hostedRegDir = path.join(ensureWorkbenchDir(), 'hosted-registry');
  app.use(
    '/api/hosted-registry',
    createHostedRegistryRouter({
      dataDir: hostedRegDir,
      allowOpenRegistration: true,
      adminUser: process.env.MUZ_REGISTRY_ADMIN_USER,
      adminPassword: process.env.MUZ_REGISTRY_ADMIN_PASSWORD,
      tokenTtlHours: 24,
      maxUploadBytes: 16 * 1024 * 1024,
    })
  );

  if (process.env.NODE_ENV !== 'production') {
    const vite = await createViteServer({
      server: { middlewareMode: true },
      appType: 'spa',
    });
    app.use(vite.middlewares);
  } else {
    const distDir = path.join(ROOT_DIR, 'dist');
    app.use(express.static(distDir));
    app.get('*', (_req, res) => {
      res.sendFile(path.join(distDir, 'index.html'));
    });
  }

  const PORT = 3000;
  app.listen(PORT, '0.0.0.0', () => {
    console.log(`MUZ Workbench server listening on http://0.0.0.0:${PORT}`);
  });
}

startServer();
