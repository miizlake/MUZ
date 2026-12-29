import React, { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { Check, ChevronRight, Code2, FileCode, Play, Square, Terminal } from 'lucide-react';
import EcosystemPanel from './EcosystemPanel';
import { EnvPanel, SelfHostPanel } from './SelfHostEnvPanel';
import DeployPanel from './DeployPanel';

interface MuzExample {
  filename: string;
  source: string;
}

interface ExecuteResponse {
  stdout: string;
  stderr: string;
  exitCode: number;
  durationMs: number;
  cancelled?: boolean;
}

type ActiveTab = 'workbench' | 'ecosystem' | 'selfhost' | 'envs' | 'deploy' | 'spec' | 'tests';
type InspectMode = 'none' | 'bytecode' | 'ast' | 'tokens';
type InspectKind = Exclude<InspectMode, 'none'>;

interface CachedInspect {
  key: string;
  result: ExecuteResponse;
}

const DEFAULT_PROGRAM = `// MUZ 0.9.4 Reference Example

say("Hello from MUZ!")

let name = "Muiz"
let age = 18
say("Name: " + name)
say("Age: " + age)

fn add(a, b) {
    return a + b
}

let result = add(10, 20)
say(result)

if result > 20 {
    say("Result is greater than 20")
} else {
    say("Result is not greater than 20")
}
`;

export default function App() {
  const [activeTab, setActiveTab] = useState<ActiveTab>('workbench');
  const [examples, setExamples] = useState<MuzExample[]>([]);
  const [selectedExample, setSelectedExample] = useState<string>('hello.muz');
  const [filename, setFilename] = useState<string>('hello.muz');
  const [source, setSource] = useState<string>(DEFAULT_PROGRAM);
  const [stdinText, setStdinText] = useState<string>('');
  const [showStdin, setShowStdin] = useState<boolean>(false);
  const [inspectMode, setInspectMode] = useState<InspectMode>('none');

  const [isRunning, setIsRunning] = useState<boolean>(false);
  const [execResult, setExecResult] = useState<ExecuteResponse | null>(null);
  const [execError, setExecError] = useState<string | null>(null);
  const [lastMode, setLastMode] = useState<'run' | 'check'>('run');
  const [isInspecting, setIsInspecting] = useState<boolean>(false);
  const [inspectCache, setInspectCache] = useState<Partial<Record<InspectKind, CachedInspect>>>({});
  const [inspectError, setInspectError] = useState<string | null>(null);

  const [testResult, setTestResult] = useState<ExecuteResponse | null>(null);
  const [isTesting, setIsTesting] = useState<boolean>(false);
  const [testError, setTestError] = useState<string | null>(null);
  const [muzVersion, setMuzVersion] = useState<string>('0.9.4');
  const [activeEnv, setActiveEnv] = useState<string>('development');
  const [activeRunId, setActiveRunId] = useState<string | null>(null);

  const textareaRef = useRef<HTMLTextAreaElement | null>(null);
  const lineNumRef = useRef<HTMLDivElement | null>(null);

  useEffect(() => {
    fetch('/api/health')
      .then((res) => res.json())
      .then((data) => {
        if (typeof data.version === 'string') {
          const match = data.version.match(/\d+\.\d+\.\d+/);
          if (match) setMuzVersion(match[0]);
        }
      })
      .catch(() => {
        // Keeps default 0.9.4
      });
    fetch('/api/envs')
      .then((res) => res.json())
      .then((data) => {
        if (typeof data.activeEnvironment === 'string' && data.activeEnvironment) {
          setActiveEnv(data.activeEnvironment);
        }
      })
      .catch(() => {
        // Keeps default development
      });
    fetch('/api/examples')
      .then((res) => res.json())
      .then((data) => {
        if (Array.isArray(data.examples) && data.examples.length > 0) {
          setExamples(data.examples);
          const hello = data.examples.find((e: MuzExample) => e.filename === 'hello.muz') ?? data.examples[0];
          setSelectedExample(hello.filename);
          setFilename(hello.filename);
          setSource(hello.source);
        }
      })
      .catch(() => {
        // Fallback keeps default source ready
      });
  }, []);

  const sourceKey = `${filename}\0${source}`;

  const executeProgram = useCallback(
    async (mode: 'run' | 'check') => {
      const runId = `run_${Date.now()}_${Math.random().toString(36).slice(2, 8)}`;
      setActiveRunId(runId);
      setInspectMode('none');
      setIsRunning(true);
      setExecError(null);
      setLastMode(mode);
      try {
        const res = await fetch('/api/execute', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({
            source,
            filename,
            mode,
            inspect: 'none',
            stdin: stdinText,
            envName: activeEnv,
            runId,
          }),
        });
        const data = await res.json();
        if (!res.ok) {
          setExecError(data.error ?? 'Failed to execute program.');
        } else {
          setExecResult(data);
        }
      } catch (err) {
        setExecError(err instanceof Error ? err.message : 'Network error executing program.');
      } finally {
        setIsRunning(false);
        setActiveRunId(null);
      }
    },
    [source, filename, stdinText, activeEnv]
  );

  const cancelExecution = useCallback(async () => {
    if (!activeRunId) return;
    try {
      await fetch('/api/cancel', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ runId: activeRunId }),
      });
    } catch {
      // Process close will resolve the request
    }
  }, [activeRunId]);

  const inspectProgram = useCallback(
    async (kind: InspectKind) => {
      const cached = inspectCache[kind];
      if (cached && cached.key === sourceKey) {
        setInspectError(null);
        return;
      }

      setIsInspecting(true);
      setInspectError(null);
      try {
        const res = await fetch('/api/execute', {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify({
            source,
            filename,
            mode: 'check',
            inspect: kind,
            stdin: '',
          }),
        });
        const data = await res.json();
        if (!res.ok) {
          setInspectError(data.error ?? 'Failed to inspect program.');
        } else {
          setInspectCache((prev) => ({
            ...prev,
            [kind]: { key: sourceKey, result: data },
          }));
        }
      } catch (err) {
        setInspectError(err instanceof Error ? err.message : 'Network error inspecting program.');
      } finally {
        setIsInspecting(false);
      }
    },
    [filename, inspectCache, source, sourceKey]
  );

  const runCppTests = useCallback(async () => {
    setIsTesting(true);
    setTestError(null);
    try {
      const res = await fetch('/api/tests', { method: 'POST' });
      const data = await res.json();
      if (!res.ok) {
        setTestError(data.error ?? 'Failed to run C++20 test suite.');
      } else {
        setTestResult(data);
      }
    } catch (err) {
      setTestError(err instanceof Error ? err.message : 'Network error running tests.');
    } finally {
      setIsTesting(false);
    }
  }, []);

  const handleSelectExample = (ex: MuzExample) => {
    setSelectedExample(ex.filename);
    setFilename(ex.filename);
    setSource(ex.source);
    setInspectMode('none');
    setExecResult(null);
    setExecError(null);
    setInspectCache({});
    setInspectError(null);
    setActiveTab('workbench');
  };

  const handleInspectChange = (mode: InspectMode) => {
    setInspectMode(mode);
    if (mode !== 'none') {
      void inspectProgram(mode);
    }
  };

  const handleEditorKeyDown = (e: React.KeyboardEvent<HTMLTextAreaElement>) => {
    if ((e.metaKey || e.ctrlKey) && e.key === 'Enter') {
      e.preventDefault();
      void executeProgram('run');
      return;
    }
    if (e.key === 'Tab') {
      e.preventDefault();
      const target = e.currentTarget;
      const start = target.selectionStart;
      const end = target.selectionEnd;
      const next = source.slice(0, start) + '    ' + source.slice(end);
      setSource(next);
      requestAnimationFrame(() => {
        if (textareaRef.current) {
          textareaRef.current.selectionStart = start + 4;
          textareaRef.current.selectionEnd = start + 4;
        }
      });
    }
  };

  const handleEditorScroll = () => {
    if (textareaRef.current && lineNumRef.current) {
      lineNumRef.current.scrollTop = textareaRef.current.scrollTop;
    }
  };

  const lineNumbers = useMemo(() => {
    const count = Math.max(1, source.split('\n').length);
    return Array.from({ length: count }, (_, idx) => idx + 1);
  }, [source]);

  const parsedTests = useMemo(() => {
    if (!testResult?.stdout) return [];
    return testResult.stdout
      .split('\n')
      .filter((line) => line.startsWith('[PASS]') || line.startsWith('[FAIL]'))
      .map((line) => {
        const passed = line.startsWith('[PASS]');
        const rest = line.slice(7).trim();
        const [name, detail] = rest.split(' -> ');
        return { name, passed, detail: detail ?? '' };
      });
  }, [testResult]);

  return (
    <div className="min-h-screen bg-slate-950 text-slate-100 flex flex-col">
      {/* Top Bar: 3 zones separated by gap-8 */}
      <header className="h-14 border-b border-slate-800 bg-slate-950 px-6 flex items-center justify-between gap-8 shrink-0">
        <a
          href="#workbench"
          onClick={(e) => {
            e.preventDefault();
            setActiveTab('workbench');
          }}
          className="text-lg font-bold tracking-tight text-slate-100 whitespace-nowrap shrink-0"
        >
          MUZ {muzVersion}
        </a>

        <nav className="flex items-center gap-5 text-sm font-medium overflow-x-auto">
          <button
            type="button"
            onClick={() => setActiveTab('workbench')}
            className={`py-1 transition-colors whitespace-nowrap shrink-0 ${
              activeTab === 'workbench'
                ? 'text-slate-100 border-b-2 border-amber-500'
                : 'text-slate-400 hover:text-slate-200'
            }`}
          >
            Workbench
          </button>
          <button
            type="button"
            onClick={() => setActiveTab('ecosystem')}
            className={`py-1 transition-colors whitespace-nowrap shrink-0 ${
              activeTab === 'ecosystem'
                ? 'text-slate-100 border-b-2 border-amber-500'
                : 'text-slate-400 hover:text-slate-200'
            }`}
          >
            Tools
          </button>
          <button
            type="button"
            onClick={() => setActiveTab('selfhost')}
            className={`py-1 transition-colors whitespace-nowrap shrink-0 ${
              activeTab === 'selfhost'
                ? 'text-slate-100 border-b-2 border-amber-500'
                : 'text-slate-400 hover:text-slate-200'
            }`}
          >
            Self-Hosting
          </button>
          <button
            type="button"
            onClick={() => setActiveTab('envs')}
            className={`py-1 transition-colors whitespace-nowrap shrink-0 ${
              activeTab === 'envs'
                ? 'text-slate-100 border-b-2 border-amber-500'
                : 'text-slate-400 hover:text-slate-200'
            }`}
          >
            Environments
          </button>
          <button
            type="button"
            onClick={() => setActiveTab('deploy')}
            className={`py-1 transition-colors whitespace-nowrap shrink-0 ${
              activeTab === 'deploy'
                ? 'text-slate-100 border-b-2 border-amber-500'
                : 'text-slate-400 hover:text-slate-200'
            }`}
          >
            Deploy &amp; Native
          </button>
          <button
            type="button"
            onClick={() => setActiveTab('spec')}
            className={`py-1 transition-colors whitespace-nowrap shrink-0 ${
              activeTab === 'spec'
                ? 'text-slate-100 border-b-2 border-amber-500'
                : 'text-slate-400 hover:text-slate-200'
            }`}
          >
            Language Spec
          </button>
          <button
            type="button"
            onClick={() => {
              setActiveTab('tests');
              if (!testResult && !isTesting) {
                void runCppTests();
              }
            }}
            className={`py-1 transition-colors whitespace-nowrap shrink-0 ${
              activeTab === 'tests'
                ? 'text-slate-100 border-b-2 border-amber-500'
                : 'text-slate-400 hover:text-slate-200'
            }`}
          >
            Test Suite
          </button>
        </nav>

        <div className="shrink-0 flex items-center gap-2">
          {isRunning && activeRunId && (
            <button
              type="button"
              onClick={() => void cancelExecution()}
              className="inline-flex items-center gap-1.5 px-3 py-2 text-xs font-semibold rounded-lg border border-red-700 bg-red-950/60 text-red-200 hover:bg-red-900/60 transition-colors whitespace-nowrap shrink-0 cursor-pointer"
            >
              <Square className="w-3 h-3" />
              <span>Stop</span>
            </button>
          )}
          <button
            type="button"
            onClick={() => {
              setActiveTab('workbench');
              void executeProgram('run');
            }}
            disabled={isRunning}
            className="inline-flex items-center gap-2 px-4 py-2 text-xs font-semibold rounded-lg bg-amber-500 text-slate-950 hover:bg-amber-400 disabled:opacity-60 transition-colors whitespace-nowrap shrink-0 cursor-pointer"
          >
            <Play className="w-3.5 h-3.5" />
            <span>{isRunning && lastMode === 'run' ? 'Running...' : 'Run Program'}</span>
          </button>
        </div>
      </header>

      {activeTab === 'workbench' && (
        <div className="flex-1 flex flex-col lg:flex-row min-h-0">
          {/* Sidebar */}
          <aside className="w-full lg:w-64 border-b lg:border-b-0 lg:border-r border-slate-800 bg-slate-900/50 p-4 flex flex-col gap-6 shrink-0">
            <div>
              <h2 className="text-xs font-semibold text-slate-400 mb-2">Example Programs</h2>
              <div className="flex flex-col gap-1">
                {examples.map((ex) => {
                  const active = selectedExample === ex.filename && filename === ex.filename;
                  return (
                    <button
                      key={ex.filename}
                      type="button"
                      onClick={() => handleSelectExample(ex)}
                      className={`w-full flex items-center gap-2.5 px-3 py-2 text-left text-sm rounded-md transition-colors cursor-pointer ${
                        active
                          ? 'bg-slate-800 text-slate-100 font-medium'
                          : 'text-slate-400 hover:bg-slate-800/60 hover:text-slate-200'
                      }`}
                    >
                      <FileCode className="w-4 h-4 shrink-0 text-slate-400" />
                      <span className="truncate font-mono text-xs">{ex.filename}</span>
                    </button>
                  );
                })}
              </div>
            </div>

            <div className="border-t border-slate-800 pt-4">
              <h2 className="text-xs font-semibold text-slate-400 mb-2">Pipeline</h2>
              <ol className="text-xs text-slate-400 space-y-1.5 leading-relaxed">
                <li>1. Lexer &amp; Token Stream</li>
                <li>2. Recursive-Descent Parser</li>
                <li>3. Semantic Symbol Analyzer</li>
                <li>4. Bytecode Compiler</li>
                <li>5. Stack Virtual Machine</li>
              </ol>
            </div>

            <div className="border-t border-slate-800 pt-4 text-xs text-slate-400 space-y-1.5">
              <h2 className="font-semibold text-slate-300">CLI Quick Commands</h2>
              <p className="font-mono text-slate-400">muz program.muz</p>
              <p className="font-mono text-slate-400">muz check program.muz</p>
              <p className="font-mono text-slate-400">muz --bytecode file.muz</p>
            </div>
          </aside>

          {/* Main Workspace */}
          <main className="flex-1 flex flex-col min-w-0 min-h-0">
            {/* Workspace Toolbar */}
            <div className="border-b border-slate-800 bg-slate-900/30 px-4 py-2.5 flex flex-wrap items-center justify-between gap-4">
              <div className="flex items-center gap-3">
                <label htmlFor="muz-filename" className="text-xs text-slate-400 whitespace-nowrap">
                  Source file
                </label>
                <input
                  id="muz-filename"
                  type="text"
                  value={filename}
                  onChange={(e) => setFilename(e.target.value)}
                  className="bg-slate-900 border border-slate-800 rounded-md px-2.5 py-1 text-xs font-mono text-slate-100 focus:outline-none focus:border-amber-500 w-44"
                />
                <button
                  type="button"
                  onClick={() => void executeProgram('check')}
                  disabled={isRunning}
                  className="inline-flex items-center gap-1.5 px-3 py-1.5 text-xs font-medium rounded-md border border-slate-700 text-slate-200 hover:bg-slate-800 transition-colors whitespace-nowrap shrink-0 cursor-pointer"
                >
                  <Check className="w-3.5 h-3.5" />
                  <span>Check Syntax &amp; Types</span>
                </button>
                <button
                  type="button"
                  onClick={() => setShowStdin((prev) => !prev)}
                  className={`px-3 py-1.5 text-xs font-medium rounded-md border transition-colors whitespace-nowrap shrink-0 cursor-pointer ${
                    showStdin
                      ? 'border-amber-500/60 bg-amber-500/10 text-amber-300'
                      : 'border-slate-800 text-slate-400 hover:text-slate-200'
                  }`}
                >
                  Stdin Input
                </button>
                <button
                  type="button"
                  onClick={() => setActiveTab('envs')}
                  className="px-2.5 py-1.5 text-xs font-mono rounded-md border border-slate-800 bg-slate-900 text-slate-300 hover:border-amber-500/60 transition-colors whitespace-nowrap shrink-0 cursor-pointer"
                  title="Active execution environment"
                >
                  env:{activeEnv}
                </button>
              </div>

              <div className="flex items-center gap-1 p-1 bg-slate-900 border border-slate-800 rounded-lg">
                {(
                  [
                    { id: 'none', label: 'Program Output' },
                    { id: 'bytecode', label: 'Bytecode' },
                    { id: 'ast', label: 'AST' },
                    { id: 'tokens', label: 'Tokens' },
                  ] as const
                ).map((item) => (
                  <button
                    key={item.id}
                    type="button"
                    onClick={() => handleInspectChange(item.id)}
                    className={`px-3 py-1 text-xs font-medium rounded-md transition-colors whitespace-nowrap shrink-0 cursor-pointer ${
                      inspectMode === item.id
                        ? 'bg-slate-800 text-slate-100'
                        : 'text-slate-400 hover:text-slate-200'
                    }`}
                  >
                    {item.label}
                  </button>
                ))}
              </div>
            </div>

            {showStdin && (
              <div className="border-b border-slate-800 bg-slate-900/40 px-4 py-2.5 flex items-center gap-3">
                <label htmlFor="muz-stdin" className="text-xs font-medium text-slate-400 whitespace-nowrap">
                  Standard Input (for ask())
                </label>
                <input
                  id="muz-stdin"
                  type="text"
                  value={stdinText}
                  onChange={(e) => setStdinText(e.target.value)}
                  placeholder="Optional input passed to stdin..."
                  className="flex-1 bg-slate-950 border border-slate-800 rounded-md px-3 py-1.5 text-xs font-mono text-slate-100 focus:outline-none focus:border-amber-500"
                />
              </div>
            )}

            {/* Split Editor + Output */}
            <div className="flex-1 grid grid-cols-1 xl:grid-cols-2 min-h-0">
              {/* Editor Pane */}
              <div className="flex flex-col border-b xl:border-b-0 xl:border-r border-slate-800 min-h-[360px]">
                <div className="px-4 py-2 border-b border-slate-800 flex items-center justify-between text-xs text-slate-400">
                  <span className="flex items-center gap-2 font-medium text-slate-300">
                    <Code2 className="w-3.5 h-3.5" />
                    Editor
                  </span>
                  <span>Ctrl/Cmd + Enter to run</span>
                </div>
                <div className="flex-1 flex min-h-0 bg-slate-950 relative">
                  <div
                    ref={lineNumRef}
                    aria-hidden="true"
                    className="w-12 py-4 pr-3 text-right font-mono text-xs leading-6 text-slate-600 select-none overflow-hidden border-r border-slate-900 bg-slate-950 shrink-0"
                  >
                    {lineNumbers.map((num) => (
                      <div key={num}>{num}</div>
                    ))}
                  </div>
                  <textarea
                    ref={textareaRef}
                    aria-label="MUZ Source Code Editor"
                    value={source}
                    onChange={(e) => setSource(e.target.value)}
                    onKeyDown={handleEditorKeyDown}
                    onScroll={handleEditorScroll}
                    spellCheck={false}
                    className="flex-1 w-full h-full p-4 bg-slate-950 text-slate-100 font-mono text-xs leading-6 resize-none focus:outline-none"
                  />
                </div>
              </div>

              {/* Output & Diagnostics Pane */}
              {(() => {
                const cachedInspect =
                  inspectMode !== 'none' ? inspectCache[inspectMode] : undefined;
                const activeInspectResult =
                  cachedInspect && cachedInspect.key === sourceKey ? cachedInspect.result : null;
                const displayedResult = inspectMode === 'none' ? execResult : activeInspectResult;
                const displayedError = inspectMode === 'none' ? execError : inspectError;
                const outputHeading =
                  inspectMode === 'bytecode'
                    ? 'Bytecode Disassembly'
                    : inspectMode === 'ast'
                    ? 'Abstract Syntax Tree'
                    : inspectMode === 'tokens'
                    ? 'Token Stream'
                    : 'Standard Output';

                return (
                  <div className="flex flex-col min-h-[360px] bg-slate-950">
                    <div className="px-4 py-2 border-b border-slate-800 flex items-center justify-between text-xs text-slate-400">
                      <span className="flex items-center gap-2 font-medium text-slate-300">
                        <Terminal className="w-3.5 h-3.5" />
                        Compiler &amp; VM Output
                      </span>
                      {inspectMode !== 'none' && isInspecting ? (
                        <span>Inspecting...</span>
                      ) : displayedResult ? (
                        <div className="flex items-center gap-2 tabular-nums">
                          <span
                            className={
                              displayedResult.exitCode === 0 ? 'text-emerald-400' : 'text-red-400'
                            }
                          >
                            {displayedResult.exitCode === 0
                              ? inspectMode !== 'none' || lastMode === 'check'
                                ? 'Check Passed'
                                : 'Succeeded'
                              : `Failed (Exit ${displayedResult.exitCode})`}
                          </span>
                          <span aria-hidden="true">·</span>
                          <span>{displayedResult.durationMs} ms</span>
                        </div>
                      ) : (
                        <span>Ready</span>
                      )}
                    </div>

                    <div className="flex-1 p-4 overflow-auto font-mono text-xs leading-6 space-y-4">
                      {displayedError && (
                        <div className="p-3 rounded-md border border-red-900/60 bg-red-950/30 text-red-300 whitespace-pre-wrap">
                          {displayedError}
                        </div>
                      )}

                      {!displayedResult && !displayedError && (
                        <div className="text-slate-500">
                          {inspectMode === 'none' ? (
                            <>
                              Click <span className="text-slate-300 font-medium">Run Program</span> to compile and execute with the C++20 MUZ compiler and virtual machine.
                            </>
                          ) : isInspecting ? (
                            'Compiling and generating inspection output...'
                          ) : (
                            'Select an inspection tab to view compiler output.'
                          )}
                        </div>
                      )}

                      {displayedResult && displayedResult.stderr.trim().length > 0 && (
                        <div>
                          <div className="text-red-400 font-semibold mb-1">Diagnostics</div>
                          <pre className="p-3 rounded-md border border-red-900/50 bg-red-950/20 text-red-300 whitespace-pre-wrap overflow-x-auto">
                            {displayedResult.stderr}
                          </pre>
                        </div>
                      )}

                      {displayedResult && displayedResult.stdout.trim().length > 0 && (
                        <div>
                          <div className="text-slate-400 font-semibold mb-1">{outputHeading}</div>
                          <pre className="p-3 rounded-md border border-slate-800 bg-slate-900/60 text-slate-100 whitespace-pre-wrap overflow-x-auto">
                            {displayedResult.stdout}
                          </pre>
                        </div>
                      )}

                      {displayedResult &&
                        displayedResult.stdout.trim().length === 0 &&
                        displayedResult.stderr.trim().length === 0 && (
                          <div className="text-slate-400">Program exited with no output (exit code 0).</div>
                        )}
                    </div>
                  </div>
                );
              })()}
            </div>
          </main>
        </div>
      )}

      {activeTab === 'ecosystem' && (
        <main className="flex-1 max-w-6xl w-full mx-auto px-6 py-8">
          <EcosystemPanel
            source={source}
            filename={filename}
            onReplaceSource={(next) => setSource(next)}
          />
        </main>
      )}

      {activeTab === 'selfhost' && <SelfHostPanel />}

      {activeTab === 'envs' && (
        <EnvPanel
          activeEnv={activeEnv}
          onSelectEnv={setActiveEnv}
          source={source}
          filename={filename}
        />
      )}

      {activeTab === 'deploy' && (
        <DeployPanel
          source={source}
          filename={filename}
          activeEnv={activeEnv}
        />
      )}

      {activeTab === 'spec' && (
        <main className="flex-1 max-w-5xl w-full mx-auto px-6 py-8 space-y-8">
          <div className="border-b border-slate-800 pb-6">
            <h1 className="text-2xl font-bold text-slate-100">MUZ {muzVersion} Language Reference</h1>
            <p className="text-sm text-slate-400 mt-2 max-w-2xl leading-relaxed">
              Independent C++20 compiled bytecode language featuring gradual typing, structs, enums, interfaces, pattern matching, generators, cooperative async/await, developer tooling, execution environments, and a self-hosted pure-MUZ compiler.
            </p>
          </div>

          <section className="grid grid-cols-1 md:grid-cols-2 gap-6">
            <div className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-3">
              <h2 className="text-base font-semibold text-slate-100">Variables, Constants &amp; Types</h2>
              <pre className="text-xs font-mono text-slate-300 bg-slate-950 p-3 rounded-md border border-slate-800 overflow-x-auto">{`let name = "Muiz"       // mutable string
let age = 18            // 64-bit integer
let ratio = 0.75        // 64-bit float
let active = true       // boolean
let empty = null        // null
const VERSION = "${muzVersion}" // immutable constant`}</pre>
            </div>

            <div className="p-5 rounded-lg border border-slate-800 bg-slate-900/40 space-y-3">
              <h2 className="text-base font-semibold text-slate-100">Functions, Conditionals &amp; Loops</h2>
              <pre className="text-xs font-mono text-slate-300 bg-slate-950 p-3 rounded-md border border-slate-800 overflow-x-auto">{`fn fib(n) {
    if n <= 1 { return n }
    return fib(n - 1) + fib(n - 2)
}

for item in range(1, 5) {
    if item == 3 { continue }
    say(item)
}`}</pre>
            </div>
          </section>

          <section className="space-y-3">
            <h2 className="text-base font-semibold text-slate-100">Standard Library Functions</h2>
            <div className="border border-slate-800 rounded-lg overflow-hidden">
              <table className="w-full text-left text-xs">
                <thead className="bg-slate-900 text-slate-300 border-b border-slate-800">
                  <tr>
                    <th className="py-2.5 px-4 font-semibold">Category</th>
                    <th className="py-2.5 px-4 font-semibold">Functions</th>
                  </tr>
                </thead>
                <tbody className="divide-y divide-slate-800 text-slate-300">
                  <tr>
                    <td className="py-2.5 px-4 font-medium text-slate-200">I/O</td>
                    <td className="py-2.5 px-4 font-mono">say(...), print(...), ask(prompt?)</td>
                  </tr>
                  <tr>
                    <td className="py-2.5 px-4 font-medium text-slate-200">Types &amp; Conversion</td>
                    <td className="py-2.5 px-4 font-mono">type(v), to_int(v), to_float(v), to_str(v), to_bool(v)</td>
                  </tr>
                  <tr>
                    <td className="py-2.5 px-4 font-medium text-slate-200">Arrays &amp; Strings</td>
                    <td className="py-2.5 px-4 font-mono">len(x), push(a, v), pop(a), slice(x, s, e?), contains(x, v), join(a, sep?), split(s, sep?), reverse(x), range(s, e?, step?), upper(s), lower(s), trim(s), replace(s, a, b)</td>
                  </tr>
                  <tr>
                    <td className="py-2.5 px-4 font-medium text-slate-200">Math &amp; System</td>
                    <td className="py-2.5 px-4 font-mono">abs(x), min(...), max(...), floor(x), ceil(x), round(x), sqrt(x), pow(a, b), clock(), assert(cond, msg?)</td>
                  </tr>
                </tbody>
              </table>
            </div>
          </section>
        </main>
      )}

      {activeTab === 'tests' && (
        <main className="flex-1 max-w-5xl w-full mx-auto px-6 py-8 space-y-6">
          <div className="flex flex-wrap items-center justify-between gap-4 border-b border-slate-800 pb-5">
            <div>
              <h1 className="text-2xl font-bold text-slate-100">C++20 Compiler &amp; VM Test Suite</h1>
              <p className="text-sm text-slate-400 mt-1">
                Executes the compiled <span className="font-mono text-slate-300">build/muz_tests</span> binary covering lexer, parser recovery, semantics, VM, stdlib, and diagnostics.
              </p>
            </div>
            <button
              type="button"
              onClick={() => void runCppTests()}
              disabled={isTesting}
              className="inline-flex items-center gap-2 px-4 py-2 text-xs font-semibold rounded-lg bg-amber-500 text-slate-950 hover:bg-amber-400 disabled:opacity-60 transition-colors cursor-pointer"
            >
              <ChevronRight className="w-4 h-4" />
              <span>{isTesting ? 'Running C++ Tests...' : 'Re-run Test Suite'}</span>
            </button>
          </div>

          {testError && (
            <div className="p-4 rounded-lg border border-red-900/60 bg-red-950/30 text-sm text-red-300">
              {testError}
            </div>
          )}

          {testResult && (
            <div className="space-y-4">
              <div className="flex items-center gap-3 text-xs text-slate-400 tabular-nums">
                <span className={testResult.exitCode === 0 ? 'text-emerald-400 font-semibold' : 'text-red-400 font-semibold'}>
                  {testResult.exitCode === 0 ? 'All C++ tests passed' : 'Test suite reported failures'}
                </span>
                <span aria-hidden="true">·</span>
                <span>{parsedTests.length} test cases</span>
                <span aria-hidden="true">·</span>
                <span>{testResult.durationMs} ms</span>
              </div>

              <div className="border border-slate-800 rounded-lg overflow-hidden">
                <table className="w-full text-left text-xs">
                  <thead className="bg-slate-900 text-slate-300 border-b border-slate-800">
                    <tr>
                      <th className="py-2.5 px-4 font-semibold w-24">Result</th>
                      <th className="py-2.5 px-4 font-semibold">Test Case</th>
                      <th className="py-2.5 px-4 font-semibold">Details</th>
                    </tr>
                  </thead>
                  <tbody className="divide-y divide-slate-800">
                    {parsedTests.map((t) => (
                      <tr key={t.name} className="hover:bg-slate-900/40">
                        <td className={`py-2.5 px-4 font-mono font-semibold ${t.passed ? 'text-emerald-400' : 'text-red-400'}`}>
                          {t.passed ? 'PASS' : 'FAIL'}
                        </td>
                        <td className="py-2.5 px-4 font-mono text-slate-200">{t.name}</td>
                        <td className="py-2.5 px-4 font-mono text-slate-400">{t.detail || 'OK'}</td>
                      </tr>
                    ))}
                  </tbody>
                </table>
              </div>
            </div>
          )}
        </main>
      )}
    </div>
  );
}
