import React, { useState } from 'react';
import { Bug, FileText, FolderPlus, Play, Sparkles, Terminal, Wrench } from 'lucide-react';

interface EcosystemPanelProps {
  source: string;
  filename: string;
  onReplaceSource: (newSource: string) => void;
}

interface LintIssueItem {
  rule: string;
  severity: string;
  file: string;
  line: number;
  column: number;
  message: string;
  suggestion?: string;
}

interface ScaffoldFile {
  path: string;
  content: string;
}

type ToolSubTab = 'quality' | 'repl' | 'debug' | 'project';

export default function EcosystemPanel({ source, filename, onReplaceSource }: EcosystemPanelProps) {
  const [subTab, setSubTab] = useState<ToolSubTab>('quality');
  const [lintIssues, setLintIssues] = useState<LintIssueItem[] | null>(null);
  const [docOutput, setDocOutput] = useState<string>('');
  const [docFormat, setDocFormat] = useState<'md' | 'html'>('md');
  const [toolStatus, setToolStatus] = useState<string>('');
  const [isError, setIsError] = useState<boolean>(false);
  const [replInput, setReplInput] = useState<string>('let x = 21\nx * 2\n:type x');
  const [replOutput, setReplOutput] = useState<string>('');
  const [breakLine, setBreakLine] = useState<number>(3);
  const [debugOutput, setDebugOutput] = useState<string>('');
  const [projName, setProjName] = useState<string>('my_muz_app');
  const [projTemplate, setProjTemplate] = useState<string>('multi');
  const [projFiles, setProjFiles] = useState<ScaffoldFile[]>([]);
  const [selectedProjFile, setSelectedProjFile] = useState<string>('');
  const [lspSymbols, setLspSymbols] = useState<string>('');
  const [busy, setBusy] = useState<boolean>(false);

  const runFormat = async () => {
    setBusy(true);
    setToolStatus('');
    setIsError(false);
    try {
      const res = await fetch('/api/fmt', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ source, filename }),
      });
      const data = await res.json();
      if (res.ok && data.exitCode === 0 && typeof data.formatted === 'string') {
        onReplaceSource(data.formatted);
        setToolStatus(data.formatted === source ? 'Already formatted.' : 'Formatted cleanly.');
      } else {
        setIsError(true);
        setToolStatus(data.stderr || data.error || 'Format failed.');
      }
    } catch (err) {
      setIsError(true);
      setToolStatus(err instanceof Error ? err.message : 'Network error during format.');
    } finally {
      setBusy(false);
    }
  };

  const runLint = async () => {
    setBusy(true);
    setToolStatus('');
    setIsError(false);
    try {
      const res = await fetch('/api/lint', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ source, filename }),
      });
      const data = await res.json();
      if (!res.ok) {
        setIsError(true);
        setToolStatus(data.error || 'Lint request failed.');
      } else {
        const list = Array.isArray(data.issues) ? data.issues : [];
        setLintIssues(list);
        setToolStatus(`Lint complete (${list.length} issue(s)).`);
      }
    } catch (err) {
      setIsError(true);
      setToolStatus(err instanceof Error ? err.message : 'Network error during lint.');
    } finally {
      setBusy(false);
    }
  };

  const runDoc = async (fmt: 'md' | 'html') => {
    setBusy(true);
    setDocFormat(fmt);
    setIsError(false);
    try {
      const res = await fetch('/api/doc', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ source, filename, format: fmt }),
      });
      const data = await res.json();
      if (!res.ok || (typeof data.exitCode === 'number' && data.exitCode !== 0)) {
        setIsError(true);
        setToolStatus(data.error || 'Doc generation failed.');
      } else {
        setDocOutput(data.output || '');
        setToolStatus(`Generated ${fmt.toUpperCase()} documentation.`);
      }
    } catch (err) {
      setIsError(true);
      setToolStatus(err instanceof Error ? err.message : 'Network error generating docs.');
    } finally {
      setBusy(false);
    }
  };

  const runLspQuery = async () => {
    setBusy(true);
    setIsError(false);
    try {
      const res = await fetch('/api/lsp/symbols', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ source, filename }),
      });
      const data = await res.json();
      if (!res.ok) {
        setIsError(true);
        setToolStatus(data.error || 'LSP query failed.');
      } else {
        setLspSymbols(data.raw || '');
        setToolStatus('Queried muz lsp (JSON-RPC 2.0 over stdio).');
      }
    } catch (err) {
      setIsError(true);
      setToolStatus(err instanceof Error ? err.message : 'Network error querying LSP.');
    } finally {
      setBusy(false);
    }
  };

  const runRepl = async () => {
    setBusy(true);
    setIsError(false);
    try {
      const commands = replInput.split('\n').filter((l) => l.trim().length > 0);
      const res = await fetch('/api/repl', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ commands }),
      });
      const data = await res.json();
      if (!res.ok) {
        setIsError(true);
        setToolStatus(data.error || 'REPL execution failed.');
      } else {
        setReplOutput((data.stdout || '') + (data.stderr || ''));
      }
    } catch (err) {
      setIsError(true);
      setToolStatus(err instanceof Error ? err.message : 'Network error running REPL.');
    } finally {
      setBusy(false);
    }
  };

  const runDebug = async () => {
    setBusy(true);
    setIsError(false);
    try {
      const res = await fetch('/api/debug', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          source,
          filename,
          breakLine,
          commands: ['stack', 'locals', 'globals', 'gens', 'tasks', 'continue'],
        }),
      });
      const data = await res.json();
      if (!res.ok) {
        setIsError(true);
        setToolStatus(data.error || 'Debug session failed.');
      } else {
        setDebugOutput((data.stdout || '') + (data.stderr || ''));
      }
    } catch (err) {
      setIsError(true);
      setToolStatus(err instanceof Error ? err.message : 'Network error running debugger.');
    } finally {
      setBusy(false);
    }
  };

  const createProject = async () => {
    setBusy(true);
    setIsError(false);
    try {
      const res = await fetch('/api/project/create', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ name: projName, template: projTemplate }),
      });
      const data = await res.json();
      if (res.ok && Array.isArray(data.files)) {
        setProjFiles(data.files);
        setSelectedProjFile(data.files[0]?.path || '');
        setToolStatus(`Scaffolded '${data.name}' (${data.files.length} files).`);
      } else {
        setIsError(true);
        setToolStatus(data.error || 'Project creation failed.');
      }
    } catch (err) {
      setIsError(true);
      setToolStatus(err instanceof Error ? err.message : 'Network error scaffolding project.');
    } finally {
      setBusy(false);
    }
  };

  const activeFileContent = projFiles.find((f) => f.path === selectedProjFile)?.content || '';

  return (
    <div className="mx-auto max-w-6xl space-y-4 p-4 text-zinc-100">
      <div className="flex flex-wrap items-center justify-between gap-2 border-b border-zinc-800 pb-3">
        <div className="flex items-center gap-2">
          <Wrench className="h-4 w-4 text-emerald-400" />
          <h2 className="text-sm font-semibold">MUZ 0.9.4 Developer Ecosystem</h2>
        </div>
        <div className="flex flex-wrap gap-1.5 text-xs">
          {([
            ['quality', 'Fmt / Lint / Docs / LSP'],
            ['repl', 'REPL'],
            ['debug', 'Debugger'],
            ['project', 'Project & Packages'],
          ] as const).map(([id, label]) => (
            <button
              key={id}
              onClick={() => setSubTab(id)}
              className={`rounded px-2.5 py-1 transition ${
                subTab === id
                  ? 'bg-emerald-600 text-white'
                  : 'bg-zinc-900 text-zinc-400 hover:bg-zinc-800 hover:text-zinc-200'
              }`}
            >
              {label}
            </button>
          ))}
        </div>
      </div>

      {toolStatus && (
        <div className={`rounded border px-3 py-1.5 text-xs ${isError ? 'border-red-900/60 bg-red-950/30 text-red-300' : 'border-zinc-800 bg-zinc-900/70 text-emerald-300'}`}>
          {toolStatus}
        </div>
      )}

      {subTab === 'quality' && (
        <div className="space-y-4">
          <div className="flex flex-wrap gap-2">
            <button disabled={busy} onClick={runFormat} className="inline-flex items-center gap-1.5 rounded bg-zinc-800 px-3 py-1.5 text-xs hover:bg-zinc-700 disabled:opacity-50">
              <Sparkles className="h-3.5 w-3.5 text-emerald-400" /> Format ({filename})
            </button>
            <button disabled={busy} onClick={runLint} className="inline-flex items-center gap-1.5 rounded bg-zinc-800 px-3 py-1.5 text-xs hover:bg-zinc-700 disabled:opacity-50">
              <Wrench className="h-3.5 w-3.5 text-amber-400" /> Lint
            </button>
            <button disabled={busy} onClick={() => runDoc('md')} className="inline-flex items-center gap-1.5 rounded bg-zinc-800 px-3 py-1.5 text-xs hover:bg-zinc-700 disabled:opacity-50">
              <FileText className="h-3.5 w-3.5 text-sky-400" /> Generate Docs (MD)
            </button>
            <button disabled={busy} onClick={() => runDoc('html')} className="inline-flex items-center gap-1.5 rounded bg-zinc-800 px-3 py-1.5 text-xs hover:bg-zinc-700 disabled:opacity-50">
              <FileText className="h-3.5 w-3.5 text-indigo-400" /> Generate Docs (HTML)
            </button>
            <button disabled={busy} onClick={runLspQuery} className="inline-flex items-center gap-1.5 rounded bg-zinc-800 px-3 py-1.5 text-xs hover:bg-zinc-700 disabled:opacity-50">
              <Terminal className="h-3.5 w-3.5 text-violet-400" /> Inspect LSP Symbols
            </button>
          </div>

          {lintIssues !== null && (
            <div className="rounded border border-zinc-800 bg-zinc-950 p-3">
              <h3 className="mb-2 text-xs font-semibold uppercase tracking-wide text-zinc-400">Lint Report</h3>
              {lintIssues.length === 0 ? (
                <p className="text-xs text-emerald-400">No lint issues found.</p>
              ) : (
                <ul className="space-y-1 text-xs font-mono">
                  {lintIssues.map((it, idx) => (
                    <li key={idx} className="text-zinc-200">
                      <span className="text-amber-400">[{it.rule}]</span> {it.file}:{it.line}:{it.column} — {it.message}
                    </li>
                  ))}
                </ul>
              )}
            </div>
          )}

          {docOutput && (
            <div className="rounded border border-zinc-800 bg-zinc-950 p-3">
              <h3 className="mb-2 text-xs font-semibold uppercase tracking-wide text-zinc-400">
                Generated Documentation ({docFormat.toUpperCase()})
              </h3>
              <pre className="max-h-72 overflow-auto whitespace-pre-wrap font-mono text-xs text-zinc-200">{docOutput}</pre>
            </div>
          )}

          {lspSymbols && (
            <div className="rounded border border-zinc-800 bg-zinc-950 p-3">
              <h3 className="mb-2 text-xs font-semibold uppercase tracking-wide text-zinc-400">LSP JSON-RPC Output</h3>
              <pre className="max-h-64 overflow-auto whitespace-pre-wrap font-mono text-xs text-zinc-300">{lspSymbols}</pre>
            </div>
          )}
        </div>
      )}

      {subTab === 'repl' && (
        <div className="space-y-3">
          <textarea
            value={replInput}
            onChange={(e) => setReplInput(e.target.value)}
            rows={5}
            className="w-full rounded border border-zinc-800 bg-zinc-950 p-3 font-mono text-xs text-zinc-100 focus:border-emerald-500 focus:outline-none"
          />
          <button disabled={busy} onClick={runRepl} className="inline-flex items-center gap-1.5 rounded bg-emerald-600 px-3 py-1.5 text-xs font-medium text-white hover:bg-emerald-500 disabled:opacity-50">
            <Play className="h-3.5 w-3.5" /> Execute in Real MUZ REPL
          </button>
          <pre className="min-h-32 max-h-80 overflow-auto whitespace-pre-wrap rounded border border-zinc-800 bg-zinc-950 p-3 font-mono text-xs text-zinc-200">
            {replOutput || 'Run commands above to execute via build/muz repl.'}
          </pre>
        </div>
      )}

      {subTab === 'debug' && (
        <div className="space-y-3">
          <div className="flex items-center gap-3 text-xs">
            <label className="text-zinc-400">Breakpoint Line:</label>
            <input
              type="number"
              min={1}
              value={breakLine}
              onChange={(e) => setBreakLine(Math.max(1, Number(e.target.value) || 1))}
              className="w-20 rounded border border-zinc-800 bg-zinc-950 px-2 py-1 font-mono text-xs text-zinc-100"
            />
            <button disabled={busy} onClick={runDebug} className="inline-flex items-center gap-1.5 rounded bg-emerald-600 px-3 py-1.5 text-xs font-medium text-white hover:bg-emerald-500 disabled:opacity-50">
              <Bug className="h-3.5 w-3.5" /> Debug {filename}
            </button>
          </div>
          <pre className="min-h-40 max-h-96 overflow-auto whitespace-pre-wrap rounded border border-zinc-800 bg-zinc-950 p-3 font-mono text-xs text-zinc-200">
            {debugOutput || 'Click Debug to break at the selected line and inspect stack, locals, globals, generators, and tasks.'}
          </pre>
        </div>
      )}

      {subTab === 'project' && (
        <div className="space-y-3">
          <div className="flex flex-wrap items-center gap-2 text-xs">
            <input
              type="text"
              value={projName}
              onChange={(e) => setProjName(e.target.value)}
              placeholder="project_name"
              className="rounded border border-zinc-800 bg-zinc-950 px-2.5 py-1.5 font-mono text-xs text-zinc-100"
            />
            <select
              value={projTemplate}
              onChange={(e) => setProjTemplate(e.target.value)}
              className="rounded border border-zinc-800 bg-zinc-950 px-2.5 py-1.5 text-xs text-zinc-100"
            >
              <option value="app">app</option>
              <option value="lib">lib</option>
              <option value="bin">bin</option>
              <option value="multi">multi</option>
              <option value="test">test</option>
              <option value="docs">docs</option>
            </select>
            <button disabled={busy} onClick={createProject} className="inline-flex items-center gap-1.5 rounded bg-emerald-600 px-3 py-1.5 text-xs font-medium text-white hover:bg-emerald-500 disabled:opacity-50">
              <FolderPlus className="h-3.5 w-3.5" /> Scaffold Project
            </button>
          </div>
          {projFiles.length > 0 && (
            <div className="grid gap-3 md:grid-cols-3">
              <div className="rounded border border-zinc-800 bg-zinc-950 p-2">
                <div className="mb-1 text-[11px] font-semibold uppercase text-zinc-400">Generated Files</div>
                <ul className="space-y-0.5 text-xs font-mono">
                  {projFiles.map((f) => (
                    <li key={f.path}>
                      <button
                        onClick={() => setSelectedProjFile(f.path)}
                        className={`w-full rounded px-2 py-1 text-left ${
                          selectedProjFile === f.path ? 'bg-emerald-900/50 text-emerald-200' : 'text-zinc-300 hover:bg-zinc-900'
                        }`}
                      >
                        {f.path}
                      </button>
                    </li>
                  ))}
                </ul>
              </div>
              <div className="space-y-2 md:col-span-2">
                <div className="flex items-center justify-between text-xs text-zinc-400">
                  <span className="font-mono">{selectedProjFile}</span>
                  {selectedProjFile.endsWith('.muz') && (
                    <button
                      type="button"
                      onClick={() => {
                        onReplaceSource(activeFileContent);
                        setIsError(false);
                        setToolStatus(`Loaded '${selectedProjFile}' into editor.`);
                      }}
                      className="rounded border border-zinc-700 px-2 py-1 text-[11px] text-zinc-200 hover:bg-zinc-800"
                    >
                      Open in Editor
                    </button>
                  )}
                </div>
                <pre className="max-h-72 overflow-auto whitespace-pre-wrap rounded border border-zinc-800 bg-zinc-950 p-3 font-mono text-xs text-zinc-200">
                  {activeFileContent}
                </pre>
              </div>
            </div>
          )}
        </div>
      )}
    </div>
  );
}
