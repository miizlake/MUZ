import React, { useCallback, useEffect, useState } from 'react';
import { CheckCircle2, Cpu, Package, Play, Plus, RefreshCw, Shield, Trash2, XCircle } from 'lucide-react';

interface IndependenceReport {
  ok: boolean;
  filesScanned: number;
  findings: string[];
  allowedNativeDeps: string[];
}

interface SelfhostInfo {
  version: string;
  entry: string;
  moduleCount: number;
  totalSourceBytes: number;
  stage1Exists: boolean;
  stage2Exists: boolean;
  stage3Exists: boolean;
  modules: string[];
  independence?: IndependenceReport;
}

interface StageResult {
  stage: number;
  ok: boolean;
  bytecodeBytes: number;
  sha256: string;
  durationMs: number;
  outputPath: string;
  error: string;
}

interface BootstrapReport {
  ok: boolean;
  fixpointReached: boolean;
  stage1: StageResult;
  stage2: StageResult;
  stage3: StageResult;
  error: string;
}

interface DiffCase {
  name: string;
  kind: string;
  ok: boolean;
  cppExitCode: number;
  selfhostExitCode: number;
  cppOutput: string;
  selfhostOutput: string;
  diffNote: string;
}

interface DiffReport {
  stage?: string;
  ok: boolean;
  total: number;
  passed: number;
  failed: number;
  cases: DiffCase[];
  error: string;
}

interface EnvItem {
  name: string;
  profile: string;
  isPreset: boolean;
  maxMemoryBytes: number;
  maxSteps: number;
  maxCallDepth: number;
  maxFileBytes?: number;
  allowEnv?: boolean;
  sandboxStrict?: boolean;
}

interface EnvStoreResponse {
  activeEnvironment: string;
  environments: EnvItem[];
}

interface EnvInspectResponse {
  permissions: {
    envName: string;
    profile: string;
    resolvedWorkingDir: string;
    envAccessMode: string;
    allowChdir: boolean;
    sandboxStrict: boolean;
    maxMemoryBytes: number;
    maxSteps: number;
    maxCallDepth: number;
    maxFileBytes: number;
    fsRoots?: string[];
  };
  diagnostics: Array<{ severity: string; field: string; message: string }>;
}

interface BuildReport {
  ok: boolean;
  projectName?: string;
  version?: string;
  environment?: string;
  hostPlatform?: string;
  bytecodeBytes?: number;
  bytecodeSha256?: string;
  error?: string;
}

export function SelfHostPanel() {
  const [info, setInfo] = useState<SelfhostInfo | null>(null);
  const [bootstrap, setBootstrap] = useState<BootstrapReport | null>(null);
  const [diff, setDiff] = useState<DiffReport | null>(null);
  const [stageSelect, setStageSelect] = useState<'stage1' | 'stage2'>('stage2');
  const [busyAction, setBusyAction] = useState<string | null>(null);
  const [statusMsg, setStatusMsg] = useState<string>('');
  const [errorMsg, setErrorMsg] = useState<string>('');

  const loadInfo = useCallback(async () => {
    try {
      const res = await fetch('/api/selfhost/info');
      const data = await res.json();
      if (res.ok) setInfo(data);
      else setErrorMsg(data.error ?? 'Failed to load self-hosting info.');
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Network error loading selfhost info.');
    }
  }, []);

  useEffect(() => {
    void loadInfo();
  }, [loadInfo]);

  const runStage1Build = async () => {
    setBusyAction('build');
    setErrorMsg('');
    setStatusMsg('');
    try {
      const res = await fetch('/api/selfhost/build', { method: 'POST' });
      const data = await res.json();
      if (data.ok) {
        setStatusMsg(`Stage 1 built in ${data.durationMs} ms.`);
        await loadInfo();
      } else {
        setErrorMsg(data.stderr || data.error || 'Stage 1 build failed.');
      }
    } finally {
      setBusyAction(null);
    }
  };

  const runBootstrap = async () => {
    setBusyAction('bootstrap');
    setErrorMsg('');
    setStatusMsg('Running Stage 1 -> Stage 2 -> Stage 3 self-compilation (this may take a few minutes)...');
    try {
      const res = await fetch('/api/selfhost/bootstrap', { method: 'POST' });
      const data = await res.json();
      setBootstrap(data);
      if (data.ok && data.fixpointReached) {
        setStatusMsg('Fixpoint reached: Stage 2 and Stage 3 SHA-256 hashes match exactly.');
      } else {
        setErrorMsg(data.error || 'Bootstrap did not reach fixpoint.');
      }
      await loadInfo();
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Bootstrap request failed.');
    } finally {
      setBusyAction(null);
    }
  };

  const runDiffSuite = async () => {
    setBusyAction('test');
    setErrorMsg('');
    setStatusMsg('');
    try {
      const res = await fetch('/api/selfhost/test', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ stage: stageSelect }),
      });
      const data = await res.json();
      setDiff(data);
      if (data.ok) {
        setStatusMsg(`Differential suite passed: ${data.passed}/${data.total} cases matched C++ compiler.`);
      } else {
        setErrorMsg(data.error || `${data.failed} differential test case(s) differed.`);
      }
    } finally {
      setBusyAction(null);
    }
  };

  return (
    <main className="flex-1 max-w-6xl w-full mx-auto px-6 py-8 space-y-6">
      <div className="flex flex-wrap items-start justify-between gap-4 border-b border-slate-800 pb-5">
        <div>
          <h1 className="text-2xl font-bold text-slate-100 flex items-center gap-2.5">
            <Cpu className="w-6 h-6 text-amber-400" />
            Self-Hosting Compiler (muzc)
          </h1>
          <p className="text-sm text-slate-400 mt-1 max-w-2xl">
            Pure-MUZ compiler pipeline (lexer, parser, semantic analyzer, module resolver, and bytecode compiler) compiling itself to canonical <span className="font-mono text-slate-300">MUZBC001</span> bytecode executed on the MUZ VM.
          </p>
        </div>
        <button
          type="button"
          onClick={() => void loadInfo()}
          disabled={Boolean(busyAction)}
          className="inline-flex items-center gap-1.5 px-3 py-2 text-xs font-medium rounded-md border border-slate-700 text-slate-200 hover:bg-slate-800 disabled:opacity-60 cursor-pointer"
        >
          <RefreshCw className="w-3.5 h-3.5" />
          Refresh Status
        </button>
      </div>

      {statusMsg && (
        <div className="p-3 rounded-md border border-emerald-900/60 bg-emerald-950/30 text-xs text-emerald-300">
          {statusMsg}
        </div>
      )}
      {errorMsg && (
        <div className="p-3 rounded-md border border-red-900/60 bg-red-950/30 text-xs text-red-300 whitespace-pre-wrap">
          {errorMsg}
        </div>
      )}

      <div className="grid grid-cols-1 lg:grid-cols-3 gap-5">
        <div className="p-4 rounded-lg border border-slate-800 bg-slate-900/40 space-y-2">
          <div className="text-xs font-semibold text-slate-400">Source Modules</div>
          <div className="text-xl font-bold text-slate-100 tabular-nums">
            {info ? `${info.moduleCount} files` : '—'}
          </div>
          <div className="text-xs text-slate-400 font-mono">
            {info ? `${info.totalSourceBytes.toLocaleString()} bytes · ${info.entry}` : 'Loading...'}
          </div>
          {info && (
            <ul className="mt-2 pt-2 border-t border-slate-800 space-y-1 text-xs font-mono text-slate-300">
              {info.modules.map((m) => (
                <li key={m}>{m}</li>
              ))}
            </ul>
          )}
        </div>

        <div className="p-4 rounded-lg border border-slate-800 bg-slate-900/40 space-y-3">
          <div className="text-xs font-semibold text-slate-400">Bootstrap Artifacts</div>
          <div className="space-y-2 text-xs">
            {[
              { label: 'stage1.mbc (C++ → MUZ)', ok: info?.stage1Exists },
              { label: 'stage2.mbc (Stage 1 → MUZ)', ok: info?.stage2Exists },
              { label: 'stage3.mbc (Stage 2 → MUZ)', ok: info?.stage3Exists },
            ].map((item) => (
              <div key={item.label} className="flex items-center justify-between px-3 py-2 rounded bg-slate-950 border border-slate-800">
                <span className="font-mono text-slate-300">{item.label}</span>
                <span className={item.ok ? 'text-emerald-400 font-semibold' : 'text-slate-500'}>
                  {item.ok ? 'Present' : 'Missing'}
                </span>
              </div>
            ))}
          </div>
          <div className="flex flex-wrap gap-2 pt-2">
            <button
              type="button"
              onClick={() => void runStage1Build()}
              disabled={Boolean(busyAction)}
              className="px-3 py-2 text-xs font-semibold rounded-md border border-slate-700 text-slate-100 hover:bg-slate-800 disabled:opacity-60 cursor-pointer"
            >
              {busyAction === 'build' ? 'Building...' : 'Build Stage 1'}
            </button>
            <button
              type="button"
              onClick={() => void runBootstrap()}
              disabled={Boolean(busyAction)}
              className="px-3 py-2 text-xs font-semibold rounded-md bg-amber-500 text-slate-950 hover:bg-amber-400 disabled:opacity-60 cursor-pointer"
            >
              {busyAction === 'bootstrap' ? 'Bootstrapping...' : 'Run Full Bootstrap'}
            </button>
          </div>
        </div>

        <div className="p-4 rounded-lg border border-slate-800 bg-slate-900/40 space-y-2">
          <div className="text-xs font-semibold text-slate-400">Independence Audit</div>
          {info?.independence ? (
            <>
              <div className={`flex items-center gap-2 text-sm font-semibold ${info.independence.ok ? 'text-emerald-400' : 'text-red-400'}`}>
                {info.independence.ok ? <CheckCircle2 className="w-4 h-4" /> : <XCircle className="w-4 h-4" />}
                {info.independence.ok ? 'No C++ Compiler Delegation' : 'Delegation Findings'}
              </div>
              <div className="text-xs text-slate-400">
                Scanned {info.independence.filesScanned} `.muz` files ({info.independence.findings.length} finding(s)).
              </div>
              <div className="pt-2 border-t border-slate-800">
                <div className="text-xs font-semibold text-slate-300 mb-1">Remaining Native Dependencies</div>
                <ul className="text-xs text-slate-400 space-y-1 list-disc list-inside">
                  {info.independence.allowedNativeDeps.map((dep) => (
                    <li key={dep}>{dep}</li>
                  ))}
                </ul>
              </div>
            </>
          ) : (
            <div className="text-xs text-slate-500">Loading audit...</div>
          )}
        </div>
      </div>

      {bootstrap && (
        <div className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-4">
          <div className="flex flex-wrap items-center justify-between gap-2">
            <h2 className="text-base font-semibold text-slate-100">Bootstrap Verification Results</h2>
            <span className={`text-xs font-mono font-semibold ${bootstrap.fixpointReached ? 'text-emerald-400' : 'text-red-400'}`}>
              Fixpoint (Stage 2 == Stage 3): {bootstrap.fixpointReached ? 'REACHED' : 'MISMATCH'}
            </span>
          </div>
          <div className="overflow-x-auto border border-slate-800 rounded-md">
            <table className="w-full text-left text-xs font-mono">
              <thead className="bg-slate-900 text-slate-300 border-b border-slate-800">
                <tr>
                  <th className="py-2 px-3">Stage</th>
                  <th className="py-2 px-3">Status</th>
                  <th className="py-2 px-3">Bytes</th>
                  <th className="py-2 px-3">Time (ms)</th>
                  <th className="py-2 px-3">SHA-256</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-slate-800">
                {[bootstrap.stage1, bootstrap.stage2, bootstrap.stage3].map((st) => (
                  <tr key={st.stage}>
                    <td className="py-2 px-3 text-slate-200">Stage {st.stage}</td>
                    <td className={`py-2 px-3 font-semibold ${st.ok ? 'text-emerald-400' : 'text-red-400'}`}>
                      {st.ok ? 'PASS' : 'FAIL'}
                    </td>
                    <td className="py-2 px-3 text-slate-300 tabular-nums">{st.bytecodeBytes.toLocaleString()}</td>
                    <td className="py-2 px-3 text-slate-300 tabular-nums">{Math.round(st.durationMs)}</td>
                    <td className="py-2 px-3 text-slate-400 break-all">{st.sha256 || '—'}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        </div>
      )}

      <div className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-4">
        <div className="flex flex-wrap items-center justify-between gap-4">
          <div>
            <h2 className="text-base font-semibold text-slate-100">Differential Compiler Test Suite</h2>
            <p className="text-xs text-slate-400 mt-0.5">
              Compiles and executes the same test corpus through both C++20 reference compiler and self-hosted <span className="font-mono">muzc</span> bytecode, comparing exit codes and stdout.
            </p>
          </div>
          <div className="flex items-center gap-2">
            <select
              aria-label="Compiler stage for differential tests"
              value={stageSelect}
              onChange={(e) => setStageSelect(e.target.value as 'stage1' | 'stage2')}
              className="bg-slate-950 border border-slate-700 rounded-md px-2.5 py-1.5 text-xs font-mono text-slate-200"
            >
              <option value="stage2">stage2.mbc</option>
              <option value="stage1">stage1.mbc</option>
            </select>
            <button
              type="button"
              onClick={() => void runDiffSuite()}
              disabled={Boolean(busyAction)}
              className="inline-flex items-center gap-1.5 px-3 py-1.5 text-xs font-semibold rounded-md bg-amber-500 text-slate-950 hover:bg-amber-400 disabled:opacity-60 cursor-pointer"
            >
              <Play className="w-3.5 h-3.5" />
              {busyAction === 'test' ? 'Running...' : 'Run Differential Tests'}
            </button>
          </div>
        </div>

        {diff && (
          <div className="space-y-3">
            <div className="text-xs text-slate-300 tabular-nums">
              Stage: <span className="font-mono">{diff.stage ?? stageSelect}</span> · Passed:{' '}
              <span className={diff.failed === 0 ? 'text-emerald-400 font-semibold' : 'text-red-400 font-semibold'}>
                {diff.passed}/{diff.total}
              </span>
            </div>
            <div className="overflow-x-auto border border-slate-800 rounded-md max-h-[380px]">
              <table className="w-full text-left text-xs font-mono">
                <thead className="bg-slate-900 text-slate-300 border-b border-slate-800 sticky top-0">
                  <tr>
                    <th className="py-2 px-3">Result</th>
                    <th className="py-2 px-3">Test Case</th>
                    <th className="py-2 px-3">Kind</th>
                    <th className="py-2 px-3">Exit (C++ / MUZ)</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-slate-800">
                  {diff.cases.map((c) => (
                    <tr key={c.name}>
                      <td className={`py-2 px-3 font-semibold ${c.ok ? 'text-emerald-400' : 'text-red-400'}`}>
                        {c.ok ? 'PASS' : 'FAIL'}
                      </td>
                      <td className="py-2 px-3 text-slate-200">{c.name}</td>
                      <td className="py-2 px-3 text-slate-400">{c.kind}</td>
                      <td className="py-2 px-3 text-slate-300 tabular-nums">
                        {c.cppExitCode} / {c.selfhostExitCode}
                      </td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </div>
        )}
      </div>
    </main>
  );
}

interface EnvPanelProps {
  activeEnv: string;
  onSelectEnv: (name: string) => void;
  source: string;
  filename: string;
}

export function EnvPanel({ activeEnv, onSelectEnv, source, filename }: EnvPanelProps) {
  const [store, setStore] = useState<EnvStoreResponse | null>(null);
  const [inspected, setInspected] = useState<EnvInspectResponse | null>(null);
  const [buildReport, setBuildReport] = useState<BuildReport | null>(null);
  const [newName, setNewName] = useState<string>('');
  const [newProfile, setNewProfile] = useState<string>('sandboxed');
  const [newMaxSteps, setNewMaxSteps] = useState<string>('500000');
  const [newStrict, setNewStrict] = useState<boolean>(true);
  const [msg, setMsg] = useState<string>('');
  const [err, setErr] = useState<string>('');
  const [busy, setBusy] = useState<boolean>(false);

  const loadEnvs = useCallback(async () => {
    try {
      const res = await fetch('/api/envs');
      const data = await res.json();
      if (res.ok) {
        setStore(data);
        if (data.activeEnvironment) onSelectEnv(data.activeEnvironment);
      } else {
        setErr(data.error ?? 'Failed to load environments.');
      }
    } catch (e) {
      setErr(e instanceof Error ? e.message : 'Network error loading environments.');
    }
  }, [onSelectEnv]);

  const inspectEnv = useCallback(async (name: string) => {
    try {
      const res = await fetch('/api/envs/inspect', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name }),
      });
      const data = await res.json();
      if (res.ok) setInspected(data);
      else setErr(data.error ?? 'Failed to inspect environment.');
    } catch (e) {
      setErr(e instanceof Error ? e.message : 'Inspect failed.');
    }
  }, []);

  useEffect(() => {
    void loadEnvs();
  }, [loadEnvs]);

  useEffect(() => {
    if (activeEnv) void inspectEnv(activeEnv);
  }, [activeEnv, inspectEnv]);

  const selectEnv = async (name: string) => {
    setBusy(true);
    setErr('');
    setMsg('');
    try {
      const res = await fetch('/api/envs/select', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name }),
      });
      const data = await res.json();
      if (res.ok) {
        onSelectEnv(name);
        setMsg(`Active environment switched to '${name}'.`);
        await loadEnvs();
        await inspectEnv(name);
      } else {
        setErr(data.error ?? 'Failed to select environment.');
      }
    } finally {
      setBusy(false);
    }
  };

  const createEnv = async (e: React.FormEvent) => {
    e.preventDefault();
    if (!newName.trim()) return;
    setBusy(true);
    setErr('');
    setMsg('');
    try {
      const stepsNum = Number.parseInt(newMaxSteps, 10);
      const res = await fetch('/api/envs/create', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          name: newName.trim(),
          profile: newProfile,
          maxSteps: Number.isFinite(stepsNum) && stepsNum >= 0 ? stepsNum : undefined,
          sandboxStrict: newStrict,
          allowEnv: !newStrict,
        }),
      });
      const data = await res.json();
      if (res.ok) {
        setMsg(data.message || `Created '${newName.trim()}'.`);
        setNewName('');
        await loadEnvs();
      } else {
        setErr(data.error ?? 'Failed to create environment.');
      }
    } finally {
      setBusy(false);
    }
  };

  const deleteEnv = async (name: string) => {
    setBusy(true);
    setErr('');
    setMsg('');
    try {
      const res = await fetch('/api/envs/delete', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name }),
      });
      const data = await res.json();
      if (res.ok) {
        setMsg(`Deleted custom environment '${name}'.`);
        await loadEnvs();
      } else {
        setErr(data.error ?? 'Failed to delete environment.');
      }
    } finally {
      setBusy(false);
    }
  };

  const runBuild = async () => {
    setBusy(true);
    setErr('');
    setMsg('');
    try {
      const res = await fetch('/api/build', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ source, filename, envName: activeEnv || 'production' }),
      });
      const data = await res.json();
      setBuildReport(data);
      if (data.ok) setMsg(`Built '${data.projectName}' into ${data.bytecodeBytes} bytes of MUZBC001 bytecode.`);
      else setErr(data.error ?? 'Build failed.');
    } finally {
      setBusy(false);
    }
  };

  return (
    <main className="flex-1 max-w-6xl w-full mx-auto px-6 py-8 space-y-6">
      <div className="flex flex-wrap items-start justify-between gap-4 border-b border-slate-800 pb-5">
        <div>
          <h1 className="text-2xl font-bold text-slate-100 flex items-center gap-2.5">
            <Shield className="w-6 h-6 text-amber-400" />
            Execution Environments &amp; Build
          </h1>
          <p className="text-sm text-slate-400 mt-1 max-w-2xl">
            Manage execution profiles, inspect effective resource limits, and build canonical bytecode artifacts. Enforcement is application-level (VM limits, authorized filesystem roots, and environment filtering), not OS-level containerization.
          </p>
        </div>
        <button
          type="button"
          onClick={() => void runBuild()}
          disabled={busy}
          className="inline-flex items-center gap-1.5 px-4 py-2 text-xs font-semibold rounded-md bg-amber-500 text-slate-950 hover:bg-amber-400 disabled:opacity-60 cursor-pointer"
        >
          <Package className="w-3.5 h-3.5" />
          {busy ? 'Building...' : `Build ${filename} (${activeEnv || 'production'})`}
        </button>
      </div>

      {msg && <div className="p-3 rounded-md border border-emerald-900/60 bg-emerald-950/30 text-xs text-emerald-300">{msg}</div>}
      {err && <div className="p-3 rounded-md border border-red-900/60 bg-red-950/30 text-xs text-red-300">{err}</div>}

      {buildReport && buildReport.ok && (
        <div className="p-4 rounded-lg border border-slate-800 bg-slate-900/40 text-xs font-mono space-y-1">
          <div className="text-emerald-400 font-semibold">Build Succeeded — {buildReport.projectName} v{buildReport.version}</div>
          <div className="text-slate-300">Environment: {buildReport.environment} · Platform: {buildReport.hostPlatform}</div>
          <div className="text-slate-300">Bytecode: {buildReport.bytecodeBytes} bytes · SHA-256: <span className="break-all text-slate-400">{buildReport.bytecodeSha256}</span></div>
        </div>
      )}

      <div className="grid grid-cols-1 lg:grid-cols-2 gap-6">
        <div className="p-4 rounded-lg border border-slate-800 bg-slate-900/40 space-y-3">
          <h2 className="text-sm font-semibold text-slate-200">Available Environments</h2>
          <div className="space-y-2">
            {(store?.environments ?? []).map((env) => {
              const isActive = env.name === activeEnv;
              return (
                <div
                  key={env.name}
                  className={`flex items-center justify-between gap-2 p-3 rounded-md border ${
                    isActive ? 'border-amber-500/60 bg-amber-500/10' : 'border-slate-800 bg-slate-950'
                  }`}
                >
                  <div>
                    <div className="text-xs font-mono font-semibold text-slate-100">
                      {env.name}{' '}
                      <span className="text-slate-400 font-normal">({env.profile}{env.isPreset ? ' · preset' : ' · custom'})</span>
                    </div>
                    <div className="text-[11px] font-mono text-slate-400 mt-0.5 tabular-nums">
                      maxSteps={env.maxSteps || 'unlimited'} · maxMem={Math.round(env.maxMemoryBytes / (1024 * 1024))}MB · depth={env.maxCallDepth}
                    </div>
                  </div>
                  <div className="flex items-center gap-1.5">
                    <button
                      type="button"
                      onClick={() => void selectEnv(env.name)}
                      disabled={busy || isActive}
                      className="px-2.5 py-1 text-xs rounded border border-slate-700 text-slate-200 hover:bg-slate-800 disabled:opacity-50 cursor-pointer"
                    >
                      {isActive ? 'Active' : 'Select'}
                    </button>
                    {!env.isPreset && (
                      <button
                        type="button"
                        aria-label={`Delete ${env.name}`}
                        onClick={() => void deleteEnv(env.name)}
                        disabled={busy}
                        className="p-1.5 rounded border border-slate-800 text-slate-400 hover:text-red-400 cursor-pointer"
                      >
                        <Trash2 className="w-3.5 h-3.5" />
                      </button>
                    )}
                  </div>
                </div>
              );
            })}
          </div>
        </div>

        <div className="space-y-5">
          {inspected && (
            <div className="p-4 rounded-lg border border-slate-800 bg-slate-900/40 space-y-2 text-xs font-mono">
              <h2 className="text-sm font-sans font-semibold text-slate-200 mb-2">
                Effective Permissions: {inspected.permissions.envName}
              </h2>
              <div className="grid grid-cols-2 gap-y-1.5 text-slate-300">
                <span className="text-slate-400">Profile</span><span>{inspected.permissions.profile}</span>
                <span className="text-slate-400">Env Access</span><span>{inspected.permissions.envAccessMode}</span>
                <span className="text-slate-400">Strict Sandbox</span><span>{inspected.permissions.sandboxStrict ? 'true' : 'false'}</span>
                <span className="text-slate-400">Allow chdir</span><span>{inspected.permissions.allowChdir ? 'true' : 'false'}</span>
                <span className="text-slate-400">Max Steps</span><span className="tabular-nums">{inspected.permissions.maxSteps || 'unlimited'}</span>
                <span className="text-slate-400">Max Memory</span><span className="tabular-nums">{inspected.permissions.maxMemoryBytes.toLocaleString()} B</span>
                <span className="text-slate-400">Max Call Depth</span><span className="tabular-nums">{inspected.permissions.maxCallDepth}</span>
                <span className="text-slate-400">Max File Bytes</span><span className="tabular-nums">{inspected.permissions.maxFileBytes.toLocaleString()} B</span>
              </div>
              {inspected.diagnostics.length > 0 && (
                <div className="pt-2 border-t border-slate-800 space-y-1">
                  {inspected.diagnostics.map((d, i) => (
                    <div key={i} className="text-amber-300">[{d.severity}] {d.field}: {d.message}</div>
                  ))}
                </div>
              )}
            </div>
          )}

          <form onSubmit={(e) => void createEnv(e)} className="p-4 rounded-lg border border-slate-800 bg-slate-900/40 space-y-3">
            <h2 className="text-sm font-semibold text-slate-200 flex items-center gap-1.5">
              <Plus className="w-4 h-4 text-amber-400" /> Create Custom Environment
            </h2>
            <div className="grid grid-cols-1 sm:grid-cols-2 gap-3 text-xs">
              <input
                type="text"
                placeholder="env name (e.g. ci_strict)"
                value={newName}
                onChange={(e) => setNewName(e.target.value)}
                className="bg-slate-950 border border-slate-800 rounded px-2.5 py-1.5 font-mono text-slate-100"
              />
              <select
                value={newProfile}
                onChange={(e) => setNewProfile(e.target.value)}
                className="bg-slate-950 border border-slate-800 rounded px-2.5 py-1.5 font-mono text-slate-100"
              >
                <option value="development">development</option>
                <option value="testing">testing</option>
                <option value="debugging">debugging</option>
                <option value="production">production</option>
                <option value="sandboxed">sandboxed</option>
                <option value="selfhost-dev">selfhost-dev</option>
              </select>
              <input
                type="number"
                min={0}
                placeholder="maxSteps"
                value={newMaxSteps}
                onChange={(e) => setNewMaxSteps(e.target.value)}
                className="bg-slate-950 border border-slate-800 rounded px-2.5 py-1.5 font-mono text-slate-100"
              />
              <label className="flex items-center gap-2 text-slate-300 px-1">
                <input
                  type="checkbox"
                  checked={newStrict}
                  onChange={(e) => setNewStrict(e.target.checked)}
                  className="accent-amber-500"
                />
                Strict sandbox (deny env)
              </label>
            </div>
            <button
              type="submit"
              disabled={busy || !newName.trim()}
              className="px-3 py-1.5 text-xs font-semibold rounded-md bg-slate-100 text-slate-950 hover:bg-white disabled:opacity-50 cursor-pointer"
            >
              Create Environment
            </button>
          </form>
        </div>
      </div>
    </main>
  );
}
