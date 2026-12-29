import React, { useCallback, useEffect, useState } from 'react';
import { Box, CheckCircle2, Code2, Cpu, Download, Globe, Hammer, LogOut, Package, Play, RefreshCw, Search, ShieldCheck, Upload, XCircle } from 'lucide-react';

interface DeployPanelProps {
  source: string;
  filename: string;
  activeEnv: string;
}

interface ToolchainItem {
  name: string;
  path: string;
  version: string;
  available: boolean;
}

interface PlatformInfo {
  targetId: string;
  osName: string;
  archName: string;
  osDetail: string;
  isTermux: boolean;
  compilerName: string;
  compilerVersion: string;
  bytecodeVersion: number;
  packageVersion: number;
  cApiVersion: string;
  ffiVersion: number;
  toolchains: ToolchainItem[];
}

interface TargetItem {
  id: string;
  displayName: string;
  osName: string;
  archName: string;
  backendKind: string;
  buildMode: string;
  available: boolean;
  testedOnHost: boolean;
  requiredToolchain: string;
  notes: string;
}

interface DeployBuildResult {
  ok: boolean;
  projectName?: string;
  version?: string;
  targetId?: string;
  mode?: string;
  buildProfile?: string;
  environment?: string;
  bytecodeBytes?: number;
  launcherBytes?: number;
  bytecodeSha256?: string;
  launcherSha256?: string;
  durationMs?: number;
  error?: string;
}

interface PackageCreateResult {
  ok: boolean;
  sha256?: string;
  sizeBytes?: number;
  fileCount?: number;
  durationMs?: number;
  packageBase64?: string;
  packageFilename?: string;
  manifest?: {
    name: string;
    version: string;
    formatVersion: number;
    targetPlatform: string;
    portable: boolean;
    environment: string;
    permissions?: {
      sandboxStrict?: boolean;
      allowEnv?: boolean;
      allowFfi?: boolean;
      maxMemoryBytes?: number;
      maxSteps?: number;
    };
  };
  error?: string;
}

interface PackageVerifyResult {
  ok: boolean;
  formatKind?: string;
  formatVersion?: number;
  sizeBytes?: number;
  sha256?: string;
  fileCount?: number;
  files?: string[];
  manifest?: {
    name: string;
    version: string;
    targetPlatform: string;
    environment: string;
    portable: boolean;
    runtimeRequirement?: string;
    permissions?: {
      sandboxStrict?: boolean;
      allowEnv?: boolean;
      allowFfi?: boolean;
    };
  };
  error?: string;
}

interface NativeInfo {
  ok: boolean;
  cApiVersion: string;
  ffiVersion: number;
  sharedLibrary: string;
  sharedLibraryExists: boolean;
  staticLibrary: string;
  staticLibraryExists: boolean;
  header: string;
  dynamicLoadingSupported: boolean;
}

interface RegistrySearchItem {
  name: string;
  version: string;
  integrity: string;
}

interface RegistryInfo {
  ok: boolean;
  protocolVersion: number;
  mode: string;
  registryDir: string;
  exists: boolean;
  packageCount: number;
}

interface WasmCompileResp {
  ok: boolean;
  sizeBytes?: number;
  sha256?: string;
  functionCount?: number;
  globalCount?: number;
  dataBytes?: number;
  usesWasi?: boolean;
  imports?: string[];
  exports?: string[];
  wasmBase64?: string;
  wasmFilename?: string;
  inspection?: {
    valid: boolean;
    version: number;
    memoryMinPages: number;
    memoryMaxPages: number;
    sections: Array<{ id: number; name: string; offset: number; size: number }>;
  };
  error?: string;
}

interface WasmRunResp {
  ok: boolean;
  exitCode?: number;
  stdout?: string;
  stderr?: string;
  returnValue?: string;
  durationMs?: number;
  runtimeName?: string;
  error?: string;
}

interface HostedPkgItem {
  name: string;
  owner: string;
  description: string;
  latest: string;
  collaborators: Record<string, string>;
  versions: Record<string, {
    version: string;
    sha256: string;
    integrity: string;
    sizeBytes: number;
    format: string;
    yanked: boolean;
    downloads: number;
    publishedBy: string;
  }>;
}

type SubTab = 'deploy' | 'wasm' | 'native' | 'distribution';

export default function DeployPanel({ source, filename, activeEnv }: DeployPanelProps) {
  const [subTab, setSubTab] = useState<SubTab>('deploy');
  const [platform, setPlatform] = useState<PlatformInfo | null>(null);
  const [targets, setTargets] = useState<TargetItem[]>([]);
  const [nativeInfo, setNativeInfo] = useState<NativeInfo | null>(null);
  const [registryInfo, setRegistryInfo] = useState<RegistryInfo | null>(null);
  const [registryResults, setRegistryResults] = useState<RegistrySearchItem[]>([]);

  const [projectName, setProjectName] = useState<string>('workbench_app');
  const [projectVersion, setProjectVersion] = useState<string>('0.9.4');
  const [targetId, setTargetId] = useState<string>('');
  const [buildMode, setBuildMode] = useState<'bytecode' | 'launcher'>('bytecode');
  const [releaseMode, setReleaseMode] = useState<boolean>(true);
  const [portablePkg, setPortablePkg] = useState<boolean>(false);

  const [buildResult, setBuildResult] = useState<DeployBuildResult | null>(null);
  const [pkgResult, setPkgResult] = useState<PackageCreateResult | null>(null);
  const [verifyResult, setVerifyResult] = useState<PackageVerifyResult | null>(null);
  const [inspectResult, setInspectResult] = useState<PackageVerifyResult | null>(null);
  const [expectedSha, setExpectedSha] = useState<string>('');

  // Genuine WebAssembly (.wasm) state
  const [wasmWasi, setWasmWasi] = useState<boolean>(true);
  const [wasmExportName, setWasmExportName] = useState<string>('');
  const [wasmExportArgs, setWasmExportArgs] = useState<string>('');
  const [wasmCompileRes, setWasmCompileRes] = useState<WasmCompileResp | null>(null);
  const [wasmRunRes, setWasmRunRes] = useState<WasmRunResp | null>(null);

  // Hosted HTTP Registry state (Bearer token stored strictly in React memory, never localStorage)
  const [hostedHealth, setHostedHealth] = useState<{ ok: boolean; protocol?: string; version?: string; packageCount?: number; userCount?: number } | null>(null);
  const [hostedUser, setHostedUser] = useState<{ username: string; role: string } | null>(null);
  const [hostedToken, setHostedToken] = useState<string>('');
  const [authUser, setAuthUser] = useState<string>('');
  const [authPass, setAuthPass] = useState<string>('');
  const [hostedPackages, setHostedPackages] = useState<HostedPkgItem[]>([]);
  const [hostedQuery, setHostedQuery] = useState<string>('');
  const [hostedMsg, setHostedMsg] = useState<string>('');
  const [resolveInput, setResolveInput] = useState<string>('workbench_app=^0.9.0');
  const [resolveOut, setResolveOut] = useState<string>('');

  const [embedLang, setEmbedLang] = useState<'c' | 'cpp'>('c');
  const [embedCode, setEmbedCode] = useState<string>('');
  const [searchQuery, setSearchQuery] = useState<string>('');
  const [publishOut, setPublishOut] = useState<string>('');

  const [busy, setBusy] = useState<string | null>(null);
  const [errorMsg, setErrorMsg] = useState<string>('');

  const loadMetadata = useCallback(async () => {
    try {
      const [pRes, tRes, nRes, rRes, sRes] = await Promise.all([
        fetch('/api/platform'),
        fetch('/api/targets'),
        fetch('/api/native/info'),
        fetch('/api/registry/info'),
        fetch('/api/registry/search'),
      ]);
      const pData = await pRes.json();
      const tData = await tRes.json();
      const nData = await nRes.json();
      const rData = await rRes.json();
      const sData = await sRes.json();
      if (pData && pData.platform && pData.platform.targetId) {
        const versions = pData.versions || {};
        setPlatform({
          targetId: pData.platform.targetId,
          osName: pData.platform.osName,
          archName: pData.platform.archName,
          osDetail: pData.platform.osDetail || '',
          isTermux: Boolean(pData.platform.isTermux),
          compilerName: pData.platform.compilerName || 'unknown',
          compilerVersion: pData.platform.compilerVersion || '',
          bytecodeVersion: Number(versions.bytecodeFormatVersion ?? 1),
          packageVersion: Number(versions.packageFormatVersion ?? 1),
          cApiVersion: String(versions.cApiVersion ?? '1.0.0'),
          ffiVersion: Number(versions.ffiInterfaceVersion ?? 1),
          toolchains: Array.isArray(pData.toolchains) ? pData.toolchains : [],
        });
        setTargetId((prev) => prev || pData.platform.targetId);
      } else if (pData && pData.targetId) {
        setPlatform(pData);
        setTargetId((prev) => prev || pData.targetId);
      }
      const targetList = Array.isArray(tData?.targets)
        ? tData.targets
        : Array.isArray(tData)
        ? tData
        : [];
      setTargets(targetList);
      if (nData && nData.ok) setNativeInfo(nData);
      if (rData && rData.ok) setRegistryInfo(rData);
      if (sData && Array.isArray(sData.results)) setRegistryResults(sData.results);
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Failed to load deployment metadata.');
    }
  }, []);

  const loadEmbedExample = useCallback(async (lang: 'c' | 'cpp') => {
    setEmbedLang(lang);
    try {
      const res = await fetch(`/api/embed/example?lang=${lang}`);
      const data = await res.json();
      if (data.ok && typeof data.code === 'string') setEmbedCode(data.code);
    } catch {
      // Ignore transient error
    }
  }, []);

  const refreshHostedRegistry = useCallback(async (q = '') => {
    try {
      const [hRes, pRes] = await Promise.all([
        fetch('/api/hosted-registry/v1/health'),
        fetch(`/api/hosted-registry/v1/packages${q ? `?q=${encodeURIComponent(q)}` : ''}`),
      ]);
      const hData = await hRes.json();
      const pData = await pRes.json();
      if (hData.ok) setHostedHealth(hData);
      if (pData.ok && Array.isArray(pData.packages)) setHostedPackages(pData.packages);
    } catch {
      // Ignore transient error
    }
  }, []);

  useEffect(() => {
    void loadMetadata();
    void loadEmbedExample('c');
    void refreshHostedRegistry();
  }, [loadMetadata, loadEmbedExample, refreshHostedRegistry]);

  const compileWasm = async () => {
    setBusy('wasm-compile');
    setErrorMsg('');
    setWasmRunRes(null);
    try {
      const res = await fetch('/api/wasm/compile', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ source, filename, wasi: wasmWasi, maxMemoryPages: 16 }),
      });
      const data = await res.json();
      setWasmCompileRes(data);
      if (!data.ok) setErrorMsg(data.error || 'WASM compilation failed.');
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'WASM compile request failed');
    } finally {
      setBusy(null);
    }
  };

  const runWasm = async () => {
    if (!wasmCompileRes?.wasmBase64) return;
    setBusy('wasm-run');
    setErrorMsg('');
    try {
      const args = wasmExportArgs.trim() ? wasmExportArgs.trim().split(/\s+/) : [];
      const res = await fetch('/api/wasm/run', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          wasmBase64: wasmCompileRes.wasmBase64,
          exportName: wasmExportName.trim(),
          args,
          maxMemoryPages: 64,
          timeoutMs: 5000,
        }),
      });
      const data = await res.json();
      setWasmRunRes(data);
      if (!data.ok) setErrorMsg(data.error || 'WASM execution failed.');
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'WASM run request failed');
    } finally {
      setBusy(null);
    }
  };

  const downloadWasm = () => {
    if (!wasmCompileRes?.wasmBase64) return;
    const raw = atob(wasmCompileRes.wasmBase64);
    const bytes = new Uint8Array(raw.length);
    for (let i = 0; i < raw.length; i++) bytes[i] = raw.charCodeAt(i);
    const blob = new Blob([bytes], { type: 'application/wasm' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = wasmCompileRes.wasmFilename || 'module.wasm';
    a.click();
    URL.revokeObjectURL(url);
  };

  const hostedAuthAction = async (mode: 'register' | 'login') => {
    setBusy(`hosted-${mode}`);
    setErrorMsg('');
    setHostedMsg('');
    try {
      const res = await fetch(`/api/hosted-registry/v1/auth/${mode}`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ username: authUser.trim(), password: authPass }),
      });
      const data = await res.json();
      if (!data.ok) {
        setErrorMsg(data.error || `${mode} failed.`);
        return;
      }
      setHostedToken(data.token);
      setHostedUser(data.user);
      setAuthPass('');
      setHostedMsg(`Authenticated as '${data.user.username}' (${data.user.role}). Token held in memory only.`);
      await refreshHostedRegistry(hostedQuery);
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : `${mode} request failed`);
    } finally {
      setBusy(null);
    }
  };

  const hostedLogout = async () => {
    if (!hostedToken) return;
    try {
      await fetch('/api/hosted-registry/v1/auth/logout', {
        method: 'POST',
        headers: { Authorization: `Bearer ${hostedToken}` },
      });
    } catch {
      // ignore
    }
    setHostedToken('');
    setHostedUser(null);
    setHostedMsg('Signed out and revoked session token.');
  };

  const hostedPublishCurrent = async () => {
    if (!hostedToken) {
      setErrorMsg('Sign in or register on the hosted registry first.');
      return;
    }
    setBusy('hosted-publish');
    setErrorMsg('');
    setHostedMsg('');
    try {
      const pkgRes = await fetch('/api/package/create', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          source,
          filename,
          projectName,
          version: projectVersion,
          envName: activeEnv,
          targetId,
          release: releaseMode,
          portable: false,
        }),
      });
      const pkgData = await pkgRes.json();
      if (!pkgData.ok || !pkgData.packageBase64) {
        setErrorMsg(pkgData.error || 'Failed to build package archive before publishing.');
        return;
      }
      const pubRes = await fetch(
        `/api/hosted-registry/v1/packages/${encodeURIComponent(projectName)}/${encodeURIComponent(projectVersion)}`,
        {
          method: 'PUT',
          headers: {
            'Content-Type': 'application/json',
            Authorization: `Bearer ${hostedToken}`,
          },
          body: JSON.stringify({
            archiveBase64: pkgData.packageBase64,
            sha256: pkgData.sha256,
            description: `Published from MUZ Workbench (${filename})`,
            entry: filename,
          }),
        }
      );
      const pubData = await pubRes.json();
      if (!pubData.ok) {
        setErrorMsg(pubData.error || 'Hosted publish failed.');
        return;
      }
      setHostedMsg(`Published ${pubData.name}@${pubData.version} (${pubData.sizeBytes} bytes, sha256=${pubData.sha256.slice(0, 16)}...)`);
      await refreshHostedRegistry(hostedQuery);
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Hosted publish failed');
    } finally {
      setBusy(null);
    }
  };

  const hostedToggleYank = async (name: string, ver: string, yanked: boolean) => {
    if (!hostedToken) {
      setErrorMsg('Sign in to yank or unyank versions.');
      return;
    }
    setBusy('hosted-yank');
    setErrorMsg('');
    try {
      const action = yanked ? 'unyank' : 'yank';
      const res = await fetch(`/api/hosted-registry/v1/packages/${encodeURIComponent(name)}/${encodeURIComponent(ver)}/${action}`, {
        method: 'POST',
        headers: { 'Content-Type': 'application/json', Authorization: `Bearer ${hostedToken}` },
        body: JSON.stringify({ reason: yanked ? '' : 'yanked from Workbench' }),
      });
      const data = await res.json();
      if (!data.ok) setErrorMsg(data.error || `Failed to ${action} version.`);
      else await refreshHostedRegistry(hostedQuery);
    } finally {
      setBusy(null);
    }
  };

  const hostedResolve = async () => {
    setBusy('hosted-resolve');
    setErrorMsg('');
    setResolveOut('');
    try {
      const deps: Record<string, string> = {};
      for (const part of resolveInput.split(',')) {
        const trimmed = part.trim();
        if (!trimmed) continue;
        const eq = trimmed.indexOf('=');
        if (eq > 0) deps[trimmed.slice(0, eq).trim()] = trimmed.slice(eq + 1).trim();
        else deps[trimmed] = '*';
      }
      const res = await fetch('/api/hosted-registry/v1/resolve', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ dependencies: deps }),
      });
      const data = await res.json();
      setResolveOut(JSON.stringify(data, null, 2));
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Resolve failed');
    } finally {
      setBusy(null);
    }
  };

  const runDeployBuild = async () => {
    setBusy('build');
    setErrorMsg('');
    try {
      const res = await fetch('/api/deploy/build', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          source,
          filename,
          projectName,
          version: projectVersion,
          envName: activeEnv,
          targetId,
          mode: buildMode,
          release: releaseMode,
          includePackage: false,
        }),
      });
      const data = await res.json();
      setBuildResult(data);
      if (!data.ok) setErrorMsg(data.error || 'Build failed');
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Build request failed');
    } finally {
      setBusy(null);
    }
  };

  const runPackageCreate = async () => {
    setBusy('package');
    setErrorMsg('');
    setVerifyResult(null);
    setInspectResult(null);
    try {
      const res = await fetch('/api/package/create', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          source,
          filename,
          projectName,
          version: projectVersion,
          envName: activeEnv,
          targetId,
          portable: portablePkg,
          release: releaseMode,
        }),
      });
      const data: PackageCreateResult = await res.json();
      setPkgResult(data);
      if (data.ok && data.sha256) {
        setExpectedSha(data.sha256);
      } else if (!data.ok) {
        setErrorMsg(data.error || 'Packaging failed');
      }
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Package request failed');
    } finally {
      setBusy(null);
    }
  };

  const runPackageVerify = async () => {
    if (!pkgResult?.packageBase64) return;
    setBusy('verify');
    setErrorMsg('');
    try {
      const res = await fetch('/api/package/verify', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          packageBase64: pkgResult.packageBase64,
          expectedSha256: expectedSha.trim(),
        }),
      });
      const data: PackageVerifyResult = await res.json();
      setVerifyResult(data);
      if (!data.ok) setErrorMsg(data.error || 'Verification failed');
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Verification request failed');
    } finally {
      setBusy(null);
    }
  };

  const runPackageInspect = async () => {
    if (!pkgResult?.packageBase64) return;
    setBusy('inspect');
    setErrorMsg('');
    try {
      const res = await fetch('/api/package/inspect', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ packageBase64: pkgResult.packageBase64 }),
      });
      const data: PackageVerifyResult = await res.json();
      setInspectResult(data);
      if (!data.ok) setErrorMsg(data.error || 'Package inspection failed');
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Inspection request failed');
    } finally {
      setBusy(null);
    }
  };

  const downloadPackage = () => {
    if (!pkgResult?.packageBase64) return;
    const raw = atob(pkgResult.packageBase64);
    const bytes = new Uint8Array(raw.length);
    for (let i = 0; i < raw.length; ++i) bytes[i] = raw.charCodeAt(i);
    const blob = new Blob([bytes], { type: 'application/octet-stream' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = pkgResult.packageFilename || 'app.muzapp';
    a.click();
    URL.revokeObjectURL(url);
  };

  const buildNativeLibs = async () => {
    setBusy('native');
    setErrorMsg('');
    try {
      const res = await fetch('/api/native/build', { method: 'POST' });
      const data = await res.json();
      if (!data.ok) {
        setErrorMsg(data.error || 'Failed to build native libraries');
      } else {
        await loadMetadata();
      }
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Native build failed');
    } finally {
      setBusy(null);
    }
  };

  const searchRegistry = async () => {
    setBusy('search');
    setErrorMsg('');
    try {
      const res = await fetch(`/api/registry/search?q=${encodeURIComponent(searchQuery)}`);
      const data = await res.json();
      if (data.ok && Array.isArray(data.results)) {
        setRegistryResults(data.results);
      } else {
        setErrorMsg(data.error || 'Search failed');
      }
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Registry search failed');
    } finally {
      setBusy(null);
    }
  };

  const publishPackage = async (dryRun: boolean) => {
    setBusy(dryRun ? 'dryrun' : 'publish');
    setErrorMsg('');
    setPublishOut('');
    try {
      const res = await fetch('/api/registry/publish', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          source,
          filename,
          projectName,
          version: projectVersion,
          dryRun,
        }),
      });
      const data = await res.json();
      if (!data.ok) {
        setErrorMsg(data.error || 'Publish failed');
      } else {
        setPublishOut(JSON.stringify(data, null, 2));
        await loadMetadata();
      }
    } catch (err) {
      setErrorMsg(err instanceof Error ? err.message : 'Publish failed');
    } finally {
      setBusy(null);
    }
  };

  return (
    <main className="flex-1 max-w-6xl w-full mx-auto px-6 py-8 space-y-6">
      <div className="flex flex-wrap items-center justify-between gap-4 border-b border-slate-800 pb-5">
        <div>
          <h1 className="text-2xl font-bold text-slate-100">Deployment, Native ABI &amp; Distribution</h1>
          <p className="text-sm text-slate-400 mt-1">
            Build validated bytecode or standalone native executables, package deterministic SHA-256 <span className="font-mono text-slate-300">.muzapp</span> archives, inspect the C ABI &amp; FFI boundaries, and publish to the local registry.
          </p>
        </div>

        <div className="flex items-center gap-2 bg-slate-900 border border-slate-800 rounded-lg p-1 text-xs">
          <button
            type="button"
            onClick={() => setSubTab('deploy')}
            className={`px-3 py-1.5 rounded-md font-medium transition-colors cursor-pointer ${
              subTab === 'deploy' ? 'bg-amber-500 text-slate-950' : 'text-slate-300 hover:bg-slate-800'
            }`}
          >
            Build &amp; Package
          </button>
          <button
            type="button"
            onClick={() => setSubTab('wasm')}
            className={`px-3 py-1.5 rounded-md font-medium transition-colors cursor-pointer ${
              subTab === 'wasm' ? 'bg-amber-500 text-slate-950' : 'text-slate-300 hover:bg-slate-800'
            }`}
          >
            WebAssembly (.wasm)
          </button>
          <button
            type="button"
            onClick={() => setSubTab('native')}
            className={`px-3 py-1.5 rounded-md font-medium transition-colors cursor-pointer ${
              subTab === 'native' ? 'bg-amber-500 text-slate-950' : 'text-slate-300 hover:bg-slate-800'
            }`}
          >
            Native &amp; FFI
          </button>
          <button
            type="button"
            onClick={() => setSubTab('distribution')}
            className={`px-3 py-1.5 rounded-md font-medium transition-colors cursor-pointer ${
              subTab === 'distribution' ? 'bg-amber-500 text-slate-950' : 'text-slate-300 hover:bg-slate-800'
            }`}
          >
            Distribution Registry
          </button>
        </div>
      </div>

      {errorMsg && (
        <div className="p-3.5 rounded-lg border border-red-900/60 bg-red-950/30 text-xs text-red-300 flex items-start gap-2 whitespace-pre-wrap">
          <XCircle className="w-4 h-4 shrink-0 mt-0.5 text-red-400" />
          <span>{errorMsg}</span>
        </div>
      )}

      {subTab === 'deploy' && (
        <div className="space-y-6">
          {/* Host & Build Configuration */}
          <div className="grid grid-cols-1 lg:grid-cols-3 gap-6">
            <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-3">
              <div className="flex items-center justify-between">
                <h2 className="text-sm font-semibold text-slate-100 flex items-center gap-2">
                  <Cpu className="w-4 h-4 text-amber-400" />
                  <span>Host Platform</span>
                </h2>
                <button
                  type="button"
                  onClick={() => void loadMetadata()}
                  className="text-xs text-slate-400 hover:text-slate-200 cursor-pointer"
                  title="Refresh platform detection"
                >
                  <RefreshCw className="w-3.5 h-3.5" />
                </button>
              </div>
              {platform ? (
                <dl className="text-xs space-y-1.5">
                  <div className="flex justify-between gap-2">
                    <dt className="text-slate-400">Target ID</dt>
                    <dd className="font-mono text-emerald-400">{platform.targetId}</dd>
                  </div>
                  <div className="flex justify-between gap-2">
                    <dt className="text-slate-400">OS / Arch</dt>
                    <dd className="font-mono text-slate-200">{platform.osName} / {platform.archName}</dd>
                  </div>
                  <div className="flex justify-between gap-2">
                    <dt className="text-slate-400">Compiler</dt>
                    <dd className="font-mono text-slate-200">{platform.compilerName} {platform.compilerVersion}</dd>
                  </div>
                  <div className="flex justify-between gap-2">
                    <dt className="text-slate-400">Bytecode ABI</dt>
                    <dd className="font-mono text-slate-200">MUZBC001 v{platform.bytecodeVersion}</dd>
                  </div>
                  <div className="flex justify-between gap-2">
                    <dt className="text-slate-400">App Format</dt>
                    <dd className="font-mono text-slate-200">MUZAPP01 v{platform.packageVersion}</dd>
                  </div>
                  <div className="flex justify-between gap-2">
                    <dt className="text-slate-400">Policy Env</dt>
                    <dd className="font-mono text-amber-300">{activeEnv}</dd>
                  </div>
                  {platform.toolchains.length > 0 && (
                    <div className="pt-2 mt-2 border-t border-slate-800 space-y-1">
                      <div className="text-[11px] uppercase tracking-wider text-slate-500">Detected Toolchains</div>
                      <ul className="space-y-1 font-mono text-[11px]">
                        {platform.toolchains.map((tc) => (
                          <li key={tc.name} className="flex items-center justify-between gap-2">
                            <span className="text-slate-300 truncate">{tc.name}</span>
                            <span className={tc.available ? 'text-emerald-400 shrink-0' : 'text-slate-500 shrink-0'}>
                              {tc.available ? 'available' : 'missing'}
                            </span>
                          </li>
                        ))}
                      </ul>
                    </div>
                  )}
                </dl>
              ) : (
                <div className="text-xs text-slate-500">Detecting host capabilities...</div>
              )}
            </section>

            <section className="lg:col-span-2 p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-4">
              <h2 className="text-sm font-semibold text-slate-100 flex items-center gap-2">
                <Hammer className="w-4 h-4 text-amber-400" />
                <span>Build &amp; Package Configuration</span>
              </h2>
              <div className="grid grid-cols-1 sm:grid-cols-2 lg:grid-cols-3 gap-3 text-xs">
                <label className="space-y-1">
                  <span className="text-slate-400 block">App / Package Name</span>
                  <input
                    value={projectName}
                    onChange={(e) => setProjectName(e.target.value)}
                    className="w-full px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                  />
                </label>
                <label className="space-y-1">
                  <span className="text-slate-400 block">SemVer Version</span>
                  <input
                    value={projectVersion}
                    onChange={(e) => setProjectVersion(e.target.value)}
                    className="w-full px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                  />
                </label>
                <label className="space-y-1">
                  <span className="text-slate-400 block">Target Platform</span>
                  <select
                    value={targetId}
                    onChange={(e) => setTargetId(e.target.value)}
                    className="w-full px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                  >
                    {targets.map((t) => (
                      <option key={t.id} value={t.id}>
                        {t.id} ({t.available ? (t.testedOnHost ? 'tested' : 'available') : 'unavailable'})
                      </option>
                    ))}
                  </select>
                </label>
                <label className="space-y-1">
                  <span className="text-slate-400 block">Build Output Mode</span>
                  <select
                    value={buildMode}
                    onChange={(e) => setBuildMode(e.target.value === 'launcher' ? 'launcher' : 'bytecode')}
                    className="w-full px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 text-slate-100"
                  >
                    <option value="bytecode">Bytecode (.mbc)</option>
                    <option value="launcher">Standalone Native Launcher</option>
                  </select>
                </label>
                <label className="space-y-1">
                  <span className="text-slate-400 block">Optimization Profile</span>
                  <select
                    value={releaseMode ? 'release' : 'debug'}
                    onChange={(e) => setReleaseMode(e.target.value === 'release')}
                    className="w-full px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 text-slate-100"
                  >
                    <option value="release">Release (-O2)</option>
                    <option value="debug">Debug (-O0 -g)</option>
                  </select>
                </label>
                <label className="flex items-center gap-2 pt-5 cursor-pointer select-none">
                  <input
                    type="checkbox"
                    checked={portablePkg}
                    onChange={(e) => setPortablePkg(e.target.checked)}
                    className="rounded border-slate-700 bg-slate-950"
                  />
                  <span className="text-slate-300">Include launcher in .muzapp</span>
                </label>
              </div>

              <div className="flex flex-wrap items-center gap-3 pt-1">
                <button
                  type="button"
                  disabled={busy !== null}
                  onClick={() => void runDeployBuild()}
                  className="inline-flex items-center gap-2 px-4 py-2 rounded-lg text-xs font-semibold bg-amber-500 text-slate-950 hover:bg-amber-400 disabled:opacity-60 cursor-pointer"
                >
                  <Hammer className="w-3.5 h-3.5" />
                  <span>{busy === 'build' ? 'Building...' : 'Build Application'}</span>
                </button>
                <button
                  type="button"
                  disabled={busy !== null}
                  onClick={() => void runPackageCreate()}
                  className="inline-flex items-center gap-2 px-4 py-2 rounded-lg text-xs font-semibold bg-slate-800 text-slate-100 hover:bg-slate-700 border border-slate-700 disabled:opacity-60 cursor-pointer"
                >
                  <Package className="w-3.5 h-3.5" />
                  <span>{busy === 'package' ? 'Packaging...' : 'Create .muzapp Package'}</span>
                </button>
              </div>
            </section>
          </div>

          {/* Build & Package Results */}
          <div className="grid grid-cols-1 lg:grid-cols-2 gap-6">
            {buildResult && (
              <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-3 text-xs">
                <div className="flex items-center justify-between">
                  <h3 className="text-sm font-semibold text-slate-100">Application Build Artifact</h3>
                  <span className={buildResult.ok ? 'text-emerald-400 font-mono' : 'text-red-400 font-mono'}>
                    {buildResult.ok ? `OK (${buildResult.durationMs?.toFixed(1) ?? 0} ms)` : 'FAILED'}
                  </span>
                </div>
                {buildResult.ok && (
                  <dl className="space-y-1.5 font-mono">
                    <div className="flex justify-between">
                      <dt className="text-slate-400">Target / Mode</dt>
                      <dd className="text-slate-200">{buildResult.targetId} · {buildResult.mode}</dd>
                    </div>
                    <div className="flex justify-between">
                      <dt className="text-slate-400">Bytecode Size</dt>
                      <dd className="text-slate-200">{buildResult.bytecodeBytes} bytes</dd>
                    </div>
                    <div>
                      <dt className="text-slate-400">Bytecode SHA-256</dt>
                      <dd className="text-slate-300 break-all">{buildResult.bytecodeSha256}</dd>
                    </div>
                    {buildResult.launcherBytes ? (
                      <>
                        <div className="flex justify-between">
                          <dt className="text-slate-400">Native Launcher</dt>
                          <dd className="text-emerald-300">{buildResult.launcherBytes} bytes</dd>
                        </div>
                        <div>
                          <dt className="text-slate-400">Launcher SHA-256</dt>
                          <dd className="text-slate-300 break-all">{buildResult.launcherSha256}</dd>
                        </div>
                      </>
                    ) : null}
                  </dl>
                )}
              </section>
            )}

            {pkgResult && pkgResult.ok && (
              <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-3 text-xs">
                <div className="flex items-center justify-between">
                  <h3 className="text-sm font-semibold text-slate-100">Application Package (.muzapp)</h3>
                  <button
                    type="button"
                    onClick={downloadPackage}
                    className="inline-flex items-center gap-1.5 px-2.5 py-1 rounded bg-slate-800 hover:bg-slate-700 text-slate-200 cursor-pointer"
                  >
                    <Download className="w-3.5 h-3.5" />
                    <span>Download {pkgResult.packageFilename}</span>
                  </button>
                </div>
                <dl className="space-y-1.5 font-mono">
                  <div className="flex justify-between">
                    <dt className="text-slate-400">Archive Size</dt>
                    <dd className="text-slate-200">{pkgResult.sizeBytes} bytes ({pkgResult.fileCount} files)</dd>
                  </div>
                  <div>
                    <dt className="text-slate-400">Package SHA-256</dt>
                    <dd className="text-slate-300 break-all">{pkgResult.sha256}</dd>
                  </div>
                </dl>

                <div className="pt-2 border-t border-slate-800 space-y-2">
                  <label className="block">
                    <span className="text-slate-400 block mb-1">Verify Package SHA-256 Integrity</span>
                    <div className="flex gap-2">
                      <input
                        value={expectedSha}
                        onChange={(e) => setExpectedSha(e.target.value)}
                        className="flex-1 px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-200"
                        placeholder="64-hex SHA-256 digest"
                      />
                      <button
                        type="button"
                        disabled={busy !== null}
                        onClick={() => void runPackageInspect()}
                        className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded bg-slate-800 text-slate-100 hover:bg-slate-700 border border-slate-700 font-semibold cursor-pointer"
                      >
                        <Search className="w-3.5 h-3.5" />
                        <span>{busy === 'inspect' ? 'Inspecting...' : 'Inspect'}</span>
                      </button>
                      <button
                        type="button"
                        disabled={busy !== null}
                        onClick={() => void runPackageVerify()}
                        className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded bg-emerald-600 text-white hover:bg-emerald-500 font-semibold cursor-pointer"
                      >
                        <ShieldCheck className="w-3.5 h-3.5" />
                        <span>Verify</span>
                      </button>
                    </div>
                  </label>
                  {inspectResult && (
                    <div className={`p-2.5 rounded border space-y-1 font-mono ${inspectResult.ok ? 'border-slate-700 bg-slate-950/60 text-slate-200' : 'border-red-900/60 bg-red-950/30 text-red-300'}`}>
                      {inspectResult.ok ? (
                        <>
                          <div className="flex justify-between gap-2">
                            <span className="text-slate-400">Runtime Req</span>
                            <span>{inspectResult.manifest?.runtimeRequirement || 'unspecified'}</span>
                          </div>
                          <div className="flex justify-between gap-2">
                            <span className="text-slate-400">Environment</span>
                            <span className="text-amber-300">{inspectResult.manifest?.environment || 'production'}</span>
                          </div>
                          <div className="flex justify-between gap-2">
                            <span className="text-slate-400">Permissions</span>
                            <span>
                              strict={String(Boolean(inspectResult.manifest?.permissions?.sandboxStrict))} · env={String(Boolean(inspectResult.manifest?.permissions?.allowEnv))} · ffi={String(Boolean(inspectResult.manifest?.permissions?.allowFfi))}
                            </span>
                          </div>
                          <div className="text-slate-400 break-all">Files: {inspectResult.files?.join(', ')}</div>
                        </>
                      ) : (
                        <span>Inspection failed: {inspectResult.error}</span>
                      )}
                    </div>
                  )}
                  {verifyResult && (
                    <div className={`p-2.5 rounded border ${verifyResult.ok ? 'border-emerald-900/60 bg-emerald-950/30 text-emerald-300' : 'border-red-900/60 bg-red-950/30 text-red-300'}`}>
                      {verifyResult.ok ? (
                        <div className="flex items-center gap-1.5">
                          <CheckCircle2 className="w-4 h-4 shrink-0" />
                          <span>Verified {verifyResult.formatKind} v{verifyResult.formatVersion}: {verifyResult.files?.join(', ')}</span>
                        </div>
                      ) : (
                        <span>Verification failed: {verifyResult.error}</span>
                      )}
                    </div>
                  )}
                </div>
              </section>
            )}
          </div>

          {/* Target Matrix */}
          <section className="border border-slate-800 rounded-lg overflow-hidden">
            <div className="bg-slate-900/80 px-4 py-3 border-b border-slate-800 flex items-center justify-between">
              <h2 className="text-sm font-semibold text-slate-100">Cross-Platform Target Matrix</h2>
              <span className="text-xs text-slate-400">Honest host availability &amp; testing status</span>
            </div>
            <div className="overflow-x-auto">
              <table className="w-full text-left text-xs">
                <thead className="bg-slate-900 text-slate-400 border-b border-slate-800">
                  <tr>
                    <th className="py-2.5 px-4">Target ID</th>
                    <th className="py-2.5 px-4">Backend</th>
                    <th className="py-2.5 px-4">Host Status</th>
                    <th className="py-2.5 px-4">Notes</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-slate-800">
                  {targets.map((t) => (
                    <tr key={t.id} className="hover:bg-slate-900/40">
                      <td className="py-2.5 px-4 font-mono text-slate-100">{t.id}</td>
                      <td className="py-2.5 px-4 font-mono text-slate-300">{t.backendKind}</td>
                      <td className="py-2.5 px-4 font-mono">
                        {t.testedOnHost ? (
                          <span className="text-emerald-400">available (tested)</span>
                        ) : t.available ? (
                          <span className="text-amber-300">available (untested)</span>
                        ) : (
                          <span className="text-slate-500">unavailable</span>
                        )}
                      </td>
                      <td className="py-2.5 px-4 text-slate-400">{t.notes}</td>
                    </tr>
                  ))}
                </tbody>
              </table>
            </div>
          </section>
        </div>
      )}

      {subTab === 'native' && (
        <div className="space-y-6">
          <div className="grid grid-cols-1 lg:grid-cols-2 gap-6">
            <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-4 text-xs">
              <div className="flex items-center justify-between">
                <h2 className="text-sm font-semibold text-slate-100 flex items-center gap-2">
                  <Box className="w-4 h-4 text-amber-400" />
                  <span>MUZ C ABI &amp; Embedding Libraries</span>
                </h2>
                <button
                  type="button"
                  disabled={busy !== null}
                  onClick={() => void buildNativeLibs()}
                  className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded bg-amber-500 text-slate-950 font-semibold hover:bg-amber-400 cursor-pointer"
                >
                  <Hammer className="w-3.5 h-3.5" />
                  <span>{busy === 'native' ? 'Building...' : 'Build libmuz.so & libmuz_core.a'}</span>
                </button>
              </div>
              {nativeInfo && (
                <dl className="space-y-2 font-mono">
                  <div className="flex justify-between">
                    <dt className="text-slate-400">C API Version</dt>
                    <dd className="text-slate-200">v{nativeInfo.cApiVersion} (FFI ABI v{nativeInfo.ffiVersion})</dd>
                  </div>
                  <div className="flex justify-between">
                    <dt className="text-slate-400">Public Header</dt>
                    <dd className="text-slate-200">{nativeInfo.header}</dd>
                  </div>
                  <div className="flex justify-between">
                    <dt className="text-slate-400">Shared Library</dt>
                    <dd className={nativeInfo.sharedLibraryExists ? 'text-emerald-400' : 'text-amber-300'}>
                      {nativeInfo.sharedLibrary} [{nativeInfo.sharedLibraryExists ? 'present' : 'not built'}]
                    </dd>
                  </div>
                  <div className="flex justify-between">
                    <dt className="text-slate-400">Static Library</dt>
                    <dd className={nativeInfo.staticLibraryExists ? 'text-emerald-400' : 'text-amber-300'}>
                      {nativeInfo.staticLibrary} [{nativeInfo.staticLibraryExists ? 'present' : 'not built'}]
                    </dd>
                  </div>
                  <div className="flex justify-between">
                    <dt className="text-slate-400">Dynamic Loading</dt>
                    <dd className="text-slate-200">{nativeInfo.dynamicLoadingSupported ? 'supported (dlopen/LoadLibrary)' : 'unsupported'}</dd>
                  </div>
                </dl>
              )}
            </section>

            <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-3 text-xs">
              <h2 className="text-sm font-semibold text-slate-100 flex items-center gap-2">
                <ShieldCheck className="w-4 h-4 text-emerald-400" />
                <span>Controlled FFI Security Policy</span>
              </h2>
              <ul className="space-y-2 text-slate-300 leading-relaxed">
                <li>• <span className="font-semibold text-slate-100">Default-Deny Policy:</span> Native FFI is disabled (<code className="font-mono text-slate-200">allowFfi = false</code>) in all execution environments and <code className="font-mono text-slate-200">.muzapp</code> archives unless explicitly enabled by the host embedder.</li>
                <li>• <span className="font-semibold text-slate-100">Strict Sandbox Override:</span> When <code className="font-mono text-slate-200">sandboxStrict</code> is active, both host-registered callbacks and dynamic plugin loading are unconditionally denied.</li>
                <li>• <span className="font-semibold text-slate-100">Allowlist Enforcement:</span> Dynamic plugins (<code className="font-mono text-slate-200">.so</code>/<code className="font-mono text-slate-200">.dylib</code>/<code className="font-mono text-slate-200">.dll</code>) must match canonical paths in <code className="font-mono text-slate-200">allowedFfiLibraries</code> and export versioned <code className="font-mono text-slate-200">muz_ffi_plugin_init(rt, expected_ffi_version)</code>.</li>
                <li>• <span className="font-semibold text-slate-100">Scope Honesty:</span> MUZ policies enforce VM- and application-level boundaries; FFI native plugins run in-process without OS-kernel sandboxing unless externally confined.</li>
              </ul>
            </section>
          </div>

          <section className="border border-slate-800 rounded-lg overflow-hidden">
            <div className="bg-slate-900/80 px-4 py-3 border-b border-slate-800 flex items-center justify-between">
              <h2 className="text-sm font-semibold text-slate-100 flex items-center gap-2">
                <Code2 className="w-4 h-4 text-amber-400" />
                <span>Embedding Starter Code (<code className="font-mono text-slate-200">include/muz/muz_c_api.h</code>)</span>
              </h2>
              <div className="flex gap-2 text-xs">
                <button
                  type="button"
                  onClick={() => void loadEmbedExample('c')}
                  className={`px-2.5 py-1 rounded font-mono cursor-pointer ${embedLang === 'c' ? 'bg-amber-500 text-slate-950 font-semibold' : 'bg-slate-800 text-slate-300'}`}
                >
                  C11
                </button>
                <button
                  type="button"
                  onClick={() => void loadEmbedExample('cpp')}
                  className={`px-2.5 py-1 rounded font-mono cursor-pointer ${embedLang === 'cpp' ? 'bg-amber-500 text-slate-950 font-semibold' : 'bg-slate-800 text-slate-300'}`}
                >
                  C++20
                </button>
              </div>
            </div>
            <pre className="p-4 bg-slate-950 text-xs font-mono text-slate-200 overflow-x-auto leading-5">
              {embedCode || 'Loading embedding template...'}
            </pre>
          </section>
        </div>
      )}

      {subTab === 'wasm' && (
        <div className="space-y-6">
          <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-4 text-xs">
            <div className="flex flex-wrap items-center justify-between gap-3">
              <div>
                <h2 className="text-sm font-semibold text-slate-100 flex items-center gap-2">
                  <Cpu className="w-4 h-4 text-amber-400" />
                  <span>Genuine WebAssembly MVP v1 (.wasm) Compiler &amp; WASI Runner</span>
                </h2>
                <p className="text-slate-400 mt-0.5">
                  Compiles MUZ source directly to real <span className="font-mono text-slate-200">\0asm</span> v1 binaries in pure C++20 (no Emscripten or native shim) and runs them on an isolated Node.js <span className="font-mono text-slate-200">node:wasi</span> runtime with zero filesystem preopens and zero host env access.
                </p>
              </div>
              <label className="flex items-center gap-2 cursor-pointer select-none">
                <input
                  type="checkbox"
                  checked={wasmWasi}
                  onChange={(e) => setWasmWasi(e.target.checked)}
                  className="rounded border-slate-700 bg-slate-950"
                />
                <span className="text-slate-200">WASI (<span className="font-mono">wasi_snapshot_preview1</span>)</span>
              </label>
            </div>

            <div className="flex flex-wrap items-end gap-3 pt-1">
              <button
                type="button"
                disabled={busy !== null}
                onClick={() => void compileWasm()}
                className="inline-flex items-center gap-1.5 px-3.5 py-2 rounded-lg bg-amber-500 text-slate-950 hover:bg-amber-400 font-semibold cursor-pointer"
              >
                <Hammer className="w-3.5 h-3.5" />
                <span>{busy === 'wasm-compile' ? 'Compiling...' : 'Compile to .wasm'}</span>
              </button>
              {wasmCompileRes?.ok && wasmCompileRes.wasmBase64 && (
                <>
                  <button
                    type="button"
                    disabled={busy !== null}
                    onClick={() => void runWasm()}
                    className="inline-flex items-center gap-1.5 px-3.5 py-2 rounded-lg bg-emerald-500 text-slate-950 hover:bg-emerald-400 font-semibold cursor-pointer"
                  >
                    <Play className="w-3.5 h-3.5" />
                    <span>{busy === 'wasm-run' ? 'Running...' : 'Run on node:wasi'}</span>
                  </button>
                  <button
                    type="button"
                    onClick={downloadWasm}
                    className="inline-flex items-center gap-1.5 px-3 py-2 rounded-lg bg-slate-800 hover:bg-slate-700 text-slate-100 border border-slate-700 font-medium cursor-pointer"
                  >
                    <Download className="w-3.5 h-3.5" />
                    <span>Download .wasm</span>
                  </button>
                </>
              )}
              <label className="space-y-1">
                <span className="text-slate-400 block">Export fn (optional)</span>
                <input
                  value={wasmExportName}
                  onChange={(e) => setWasmExportName(e.target.value)}
                  placeholder="_start"
                  className="w-36 px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                />
              </label>
              <label className="space-y-1">
                <span className="text-slate-400 block">Args (space-sep)</span>
                <input
                  value={wasmExportArgs}
                  onChange={(e) => setWasmExportArgs(e.target.value)}
                  placeholder="10 20"
                  className="w-36 px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                />
              </label>
            </div>
          </section>

          {wasmCompileRes?.ok && (
            <div className="grid grid-cols-1 lg:grid-cols-2 gap-6 text-xs">
              <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-2.5">
                <h3 className="text-sm font-semibold text-emerald-400 flex items-center gap-2">
                  <CheckCircle2 className="w-4 h-4" />
                  <span>Binary Inspection ({wasmCompileRes.wasmFilename})</span>
                </h3>
                <dl className="space-y-1.5 font-mono">
                  <div className="flex justify-between gap-2"><dt className="text-slate-400">Size</dt><dd className="text-slate-100">{wasmCompileRes.sizeBytes} bytes</dd></div>
                  <div className="flex justify-between gap-2"><dt className="text-slate-400">SHA-256</dt><dd className="text-slate-300 truncate max-w-[300px]">{wasmCompileRes.sha256}</dd></div>
                  <div className="flex justify-between gap-2"><dt className="text-slate-400">WASI</dt><dd className="text-slate-100">{wasmCompileRes.usesWasi ? 'yes (fd_write, proc_exit)' : 'standalone'}</dd></div>
                  <div className="flex justify-between gap-2"><dt className="text-slate-400">Functions / Globals</dt><dd className="text-slate-100">{wasmCompileRes.functionCount} / {wasmCompileRes.globalCount}</dd></div>
                  <div className="flex justify-between gap-2"><dt className="text-slate-400">Memory</dt><dd className="text-slate-100">{wasmCompileRes.inspection?.memoryMinPages ?? 1}–{wasmCompileRes.inspection?.memoryMaxPages ?? 16} pages</dd></div>
                </dl>
                {wasmCompileRes.exports && wasmCompileRes.exports.length > 0 && (
                  <div className="pt-2 border-t border-slate-800">
                    <div className="text-slate-400 mb-1">Exports:</div>
                    <div className="font-mono text-slate-200 break-words">{wasmCompileRes.exports.join(', ')}</div>
                  </div>
                )}
                {wasmCompileRes.inspection?.sections && (
                  <div className="pt-2 border-t border-slate-800">
                    <div className="text-slate-400 mb-1">Sections ({wasmCompileRes.inspection.sections.length}):</div>
                    <div className="flex flex-wrap gap-1.5 font-mono">
                      {wasmCompileRes.inspection.sections.map((s) => (
                        <span key={`${s.id}-${s.offset}`} className="px-2 py-0.5 rounded bg-slate-950 border border-slate-800 text-slate-300">
                          {s.name}:{s.size}B
                        </span>
                      ))}
                    </div>
                  </div>
                )}
              </section>

              <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-2.5">
                <h3 className="text-sm font-semibold text-slate-100">Execution Output</h3>
                {wasmRunRes ? (
                  <>
                    <div className="flex flex-wrap gap-4 font-mono text-[11px] text-slate-400">
                      <span>Runtime: <span className="text-slate-200">{wasmRunRes.runtimeName}</span></span>
                      <span>Exit: <span className={wasmRunRes.exitCode === 0 ? 'text-emerald-400' : 'text-red-400'}>{wasmRunRes.exitCode}</span></span>
                      <span>Time: <span className="text-slate-200">{wasmRunRes.durationMs?.toFixed(1)} ms</span></span>
                    </div>
                    {wasmRunRes.returnValue && (
                      <div className="font-mono text-amber-300">Return: {wasmRunRes.returnValue}</div>
                    )}
                    <pre className="p-3 rounded bg-slate-950 border border-slate-800 font-mono text-emerald-300 min-h-[96px] whitespace-pre-wrap overflow-x-auto">
                      {wasmRunRes.stdout || '(no stdout)'}
                    </pre>
                    {wasmRunRes.stderr && (
                      <pre className="p-3 rounded bg-red-950/30 border border-red-900/50 font-mono text-red-300 whitespace-pre-wrap overflow-x-auto">
                        {wasmRunRes.stderr}
                      </pre>
                    )}
                  </>
                ) : (
                  <div className="text-slate-500 py-8 text-center">Click &ldquo;Run on node:wasi&rdquo; to execute the compiled .wasm module.</div>
                )}
              </section>
            </div>
          )}
        </div>
      )}

      {subTab === 'distribution' && (
        <div className="space-y-6">
          {/* Self-Hostable Hosted HTTP Registry (muz-registry-http-v1) */}
          <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-4 text-xs">
            <div className="flex flex-wrap items-center justify-between gap-2">
              <div>
                <h2 className="text-sm font-semibold text-slate-100 flex items-center gap-2">
                  <Globe className="w-4 h-4 text-amber-400" />
                  <span>Hosted HTTP Package Registry (<span className="font-mono text-amber-300">muz-registry-http-v1</span>)</span>
                </h2>
                <p className="text-slate-400 mt-0.5">
                  Self-hostable registry mounted at <span className="font-mono text-slate-300">/api/hosted-registry</span> (or run standalone via <span className="font-mono text-slate-300">muz registry serve</span> / Docker Compose). Tokens are hashed server-side and kept in React memory only.
                </p>
              </div>
              {hostedHealth && (
                <div className="font-mono text-[11px] text-slate-400">
                  v{hostedHealth.version} · {hostedHealth.packageCount} pkg · {hostedHealth.userCount} users
                </div>
              )}
            </div>

            {hostedMsg && (
              <div className="p-2.5 rounded border border-emerald-900/60 bg-emerald-950/30 text-emerald-300 font-mono">
                {hostedMsg}
              </div>
            )}

            <div className="grid grid-cols-1 lg:grid-cols-3 gap-4">
              <div className="p-3.5 rounded border border-slate-800 bg-slate-950/50 space-y-2.5">
                <div className="font-semibold text-slate-200">Authentication</div>
                {hostedUser ? (
                  <div className="space-y-2">
                    <div className="font-mono text-emerald-400">
                      Signed in: {hostedUser.username} ({hostedUser.role})
                    </div>
                    <div className="flex flex-wrap gap-2">
                      <button
                        type="button"
                        disabled={busy !== null}
                        onClick={() => void hostedPublishCurrent()}
                        className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded bg-amber-500 text-slate-950 hover:bg-amber-400 font-semibold cursor-pointer"
                      >
                        <Upload className="w-3.5 h-3.5" />
                        <span>Publish {projectName}@{projectVersion}</span>
                      </button>
                      <button
                        type="button"
                        onClick={() => void hostedLogout()}
                        className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded bg-slate-800 hover:bg-slate-700 text-slate-200 border border-slate-700 cursor-pointer"
                      >
                        <LogOut className="w-3.5 h-3.5" />
                        <span>Sign Out</span>
                      </button>
                    </div>
                  </div>
                ) : (
                  <div className="space-y-2">
                    <input
                      value={authUser}
                      onChange={(e) => setAuthUser(e.target.value)}
                      placeholder="username (a-z0-9_-)"
                      className="w-full px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                    />
                    <input
                      type="password"
                      value={authPass}
                      onChange={(e) => setAuthPass(e.target.value)}
                      placeholder="password (min 8 chars)"
                      className="w-full px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                    />
                    <div className="flex gap-2">
                      <button
                        type="button"
                        disabled={busy !== null}
                        onClick={() => void hostedAuthAction('register')}
                        className="flex-1 px-2.5 py-1.5 rounded bg-amber-500 text-slate-950 hover:bg-amber-400 font-semibold cursor-pointer"
                      >
                        Register
                      </button>
                      <button
                        type="button"
                        disabled={busy !== null}
                        onClick={() => void hostedAuthAction('login')}
                        className="flex-1 px-2.5 py-1.5 rounded bg-slate-800 hover:bg-slate-700 text-slate-100 border border-slate-700 font-medium cursor-pointer"
                      >
                        Sign In
                      </button>
                    </div>
                  </div>
                )}
              </div>

              <div className="lg:col-span-2 p-3.5 rounded border border-slate-800 bg-slate-950/50 space-y-2.5">
                <div className="flex flex-wrap gap-2">
                  <input
                    value={hostedQuery}
                    onChange={(e) => setHostedQuery(e.target.value)}
                    placeholder="Search hosted registry packages..."
                    className="flex-1 px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                  />
                  <button
                    type="button"
                    onClick={() => void refreshHostedRegistry(hostedQuery)}
                    className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded bg-slate-800 hover:bg-slate-700 text-slate-100 border border-slate-700 cursor-pointer"
                  >
                    <Search className="w-3.5 h-3.5" />
                    <span>Refresh</span>
                  </button>
                </div>

                {hostedPackages.length === 0 ? (
                  <div className="py-4 text-center text-slate-500">No packages published to the hosted registry yet.</div>
                ) : (
                  <div className="space-y-2 max-h-56 overflow-y-auto">
                    {hostedPackages.map((pkg) => (
                      <div key={pkg.name} className="p-2.5 rounded border border-slate-800 bg-slate-900/60 space-y-1.5">
                        <div className="flex items-center justify-between gap-2">
                          <span className="font-mono font-semibold text-slate-100">{pkg.name}</span>
                          <span className="font-mono text-[11px] text-slate-400">owner: {pkg.owner} · latest: {pkg.latest || '(all yanked)'}</span>
                        </div>
                        <div className="flex flex-wrap gap-2">
                          {Object.values(pkg.versions).map((v) => (
                            <span key={v.version} className="inline-flex items-center gap-1.5 px-2 py-0.5 rounded bg-slate-950 border border-slate-800 font-mono text-[11px]">
                              <span className={v.yanked ? 'line-through text-red-400' : 'text-emerald-400'}>{v.version}</span>
                              <span className="text-slate-500">({v.downloads} dl)</span>
                              <a
                                href={`/api/hosted-registry/v1/packages/${encodeURIComponent(pkg.name)}/${encodeURIComponent(v.version)}/download`}
                                className="text-sky-400 hover:underline"
                              >
                                dl
                              </a>
                              {hostedUser && (
                                <button
                                  type="button"
                                  onClick={() => void hostedToggleYank(pkg.name, v.version, v.yanked)}
                                  className="text-amber-400 hover:underline cursor-pointer"
                                >
                                  {v.yanked ? 'unyank' : 'yank'}
                                </button>
                              )}
                            </span>
                          ))}
                        </div>
                      </div>
                    ))}
                  </div>
                )}

                <div className="pt-2 border-t border-slate-800 flex flex-wrap gap-2">
                  <input
                    value={resolveInput}
                    onChange={(e) => setResolveInput(e.target.value)}
                    placeholder="pkg=^1.0.0, other>=0.2.0"
                    className="flex-1 px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                  />
                  <button
                    type="button"
                    disabled={busy !== null}
                    onClick={() => void hostedResolve()}
                    className="px-3 py-1.5 rounded bg-slate-800 hover:bg-slate-700 text-slate-100 border border-slate-700 cursor-pointer"
                  >
                    Resolve Deps
                  </button>
                </div>
                {resolveOut && (
                  <pre className="p-2.5 rounded bg-slate-950 border border-slate-800 font-mono text-[11px] text-emerald-300 overflow-x-auto max-h-36">
                    {resolveOut}
                  </pre>
                )}
              </div>
            </div>
          </section>

          <div className="grid grid-cols-1 lg:grid-cols-2 gap-6">
            <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-4 text-xs">
              <h2 className="text-sm font-semibold text-slate-100">Local Package Registry (Protocol v1)</h2>
              {registryInfo && (
                <dl className="space-y-1.5 font-mono">
                  <div className="flex justify-between">
                    <dt className="text-slate-400">Mode</dt>
                    <dd className="text-slate-200">{registryInfo.mode}</dd>
                  </div>
                  <div className="flex justify-between">
                    <dt className="text-slate-400">Published Packages</dt>
                    <dd className="text-emerald-400">{registryInfo.packageCount}</dd>
                  </div>
                </dl>
              )}

              <div className="flex flex-wrap gap-2 pt-2">
                <button
                  type="button"
                  disabled={busy !== null}
                  onClick={() => void publishPackage(true)}
                  className="inline-flex items-center gap-1.5 px-3 py-2 rounded-lg bg-slate-800 text-slate-100 hover:bg-slate-700 border border-slate-700 font-semibold cursor-pointer"
                >
                  <ShieldCheck className="w-3.5 h-3.5" />
                  <span>Dry-Run Publish</span>
                </button>
                <button
                  type="button"
                  disabled={busy !== null}
                  onClick={() => void publishPackage(false)}
                  className="inline-flex items-center gap-1.5 px-3 py-2 rounded-lg bg-amber-500 text-slate-950 hover:bg-amber-400 font-semibold cursor-pointer"
                >
                  <Upload className="w-3.5 h-3.5" />
                  <span>Publish to Local Registry</span>
                </button>
              </div>
              {publishOut && (
                <pre className="p-3 rounded bg-slate-950 border border-slate-800 font-mono text-emerald-300 overflow-x-auto">
                  {publishOut}
                </pre>
              )}
            </section>

            <section className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-4 text-xs">
              <h2 className="text-sm font-semibold text-slate-100">Search Local Registry</h2>
              <div className="flex gap-2">
                <input
                  value={searchQuery}
                  onChange={(e) => setSearchQuery(e.target.value)}
                  placeholder="Filter packages by name..."
                  className="flex-1 px-2.5 py-1.5 rounded bg-slate-950 border border-slate-800 font-mono text-slate-100"
                />
                <button
                  type="button"
                  disabled={busy !== null}
                  onClick={() => void searchRegistry()}
                  className="inline-flex items-center gap-1.5 px-3 py-1.5 rounded bg-slate-800 hover:bg-slate-700 text-slate-100 border border-slate-700 cursor-pointer"
                >
                  <Search className="w-3.5 h-3.5" />
                  <span>Search</span>
                </button>
              </div>

              <div className="border border-slate-800 rounded overflow-hidden">
                {registryResults.length === 0 ? (
                  <div className="p-4 text-slate-500 text-center">No packages published in the local workbench registry yet.</div>
                ) : (
                  <table className="w-full text-left">
                    <thead className="bg-slate-900 text-slate-400 border-b border-slate-800">
                      <tr>
                        <th className="py-2 px-3">Name</th>
                        <th className="py-2 px-3">Version</th>
                        <th className="py-2 px-3">SHA-256</th>
                      </tr>
                    </thead>
                    <tbody className="divide-y divide-slate-800 font-mono">
                      {registryResults.map((pkg) => (
                        <tr key={`${pkg.name}-${pkg.version}`}>
                          <td className="py-2 px-3 text-slate-100">{pkg.name}</td>
                          <td className="py-2 px-3 text-emerald-400">{pkg.version}</td>
                          <td className="py-2 px-3 text-slate-400 truncate max-w-[180px]">{pkg.integrity}</td>
                        </tr>
                      ))}
                    </tbody>
                  </table>
                )}
              </div>
            </section>
          </div>
        </div>
      )}
    </main>
  );
}
