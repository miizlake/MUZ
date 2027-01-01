#include "muz/common.hpp"
#include "muz/compat.hpp"
#include "muz/debugger.hpp"
#include "muz/deploy.hpp"
#include "muz/devtools.hpp"
#include "muz/engine.hpp"
#include "muz/env_manager.hpp"
#include "muz/ffi.hpp"
#include "muz/lsp.hpp"
#include "muz/pkg.hpp"
#include "muz/platform.hpp"
#include "muz/repl.hpp"
#include "muz/runtime_env.hpp"
#include "muz/selfhost_verify.hpp"
#include "muz/stdlib.hpp"
#include "muz/vm.hpp"
#include "muz/wasm_backend.hpp"
#if (defined(__unix__) || defined(__APPLE__)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__)
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <new>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace {

void printUsage(std::ostream& out) {
    out << "MUZ Programming Language v" << muz::MUZ_VERSION << "\n\n"
        << "Usage:\n"
        << "  muz <file.muz> [-- args...]          Compile and run a MUZ program\n"
        << "  muz run [options] <file> [-- args]   Compile and run a MUZ program\n"
        << "  muz check [options] <file>           Check syntax, modules, and semantics\n"
        << "  muz --version                        Print version information\n"
        << "  muz --help                           Print this help message\n\n"
        << "Inspection & diagnostic options:\n"
        << "  --tokens                             Print lexer tokens\n"
        << "  --ast                                Print abstract syntax tree\n"
        << "  --bytecode                           Print compiled bytecode disassembly\n"
        << "  --trace-modules                      Trace module resolution and caching\n"
        << "  --no-snippets                        Omit source snippets in error diagnostics\n\n"
        << "Module & sandbox options:\n"
        << "  --module-path <dir>, -I <dir>        Add a module search path (repeatable)\n"
        << "  --fs-root <dir>                      Authorize filesystem root for std/fs (repeatable)\n"
        << "  --allow-chdir                        Allow std/env chdir inside authorized fs roots\n"
        << "  --deny-env                           Disable std/env variable access\n\n"
        << "Resource limits:\n"
        << "  --max-steps <N>                      Limit VM instruction steps (0 = unlimited)\n"
        << "  --max-call-depth <N>                 Limit nested function call depth (default: 256)\n"
        << "  --max-memory <N>                     Limit VM heap/stack bytes (0 = unlimited, default: 67108864)\n"
        << "  --max-file-bytes <N>                 Limit std/fs read/write file size (default: 16777216)\n"
        << "  --max-json-depth <N>                 Limit std/json nesting depth (default: 64)\n"
        << "  --max-json-bytes <N>                 Limit std/json input/output bytes (default: 4194304)\n"
        << "  --max-tasks <N>                      Limit concurrent cooperative tasks (default: 1024)\n"
        << "  --max-generator-depth <N>            Limit nested generator resume depth (default: 64)\n\n"
        << "Developer ecosystem commands:\n"
        << "  muz new <name> [--template <t>]      Scaffold project (app, lib, bin, multi, test, docs)\n"
        << "  muz init [--name <n>]                Initialize muz.toml in current directory\n"
        << "  muz add <pkg> [ver] [--path <p>] [--dev] [--registry <d>]\n"
        << "  muz remove <pkg>                     Remove dependency from muz.toml\n"
        << "  muz install [--offline] [--registry <d>] [--cache-dir <d>]\n"
        << "  muz update [--registry <d>]          Resolve and update muz.lock\n"
        << "  muz publish --registry <d>           Pack and publish to a configured local registry\n"
        << "  muz search <query> --registry <d>    Search packages in configured registry\n"
        << "  muz list [--dir <d>]                 List declared/locked dependencies\n"
        << "  muz info <pkg> [--registry <d>]      Show package metadata and versions\n"
        << "  muz test [path] [--filter <p>] [--format text|json]\n"
        << "  muz debug <file.muz> [--break line]  Start native VM debugger CLI\n"
        << "  muz repl                             Start interactive MUZ shell\n"
        << "  muz doc [path] [--format md|html] [--out <file>]\n"
        << "  muz fmt [path] [--check] [--stdout]  Format MUZ source files\n"
        << "  muz lint [path] [--format text|json] [--deny-warnings] [--disable <rule>]\n"
        << "  muz lsp                              Run JSON-RPC 2.0 Language Server over stdio\n\n"
        << "Self-hosting & execution environment commands (MUZ " << muz::MUZ_VERSION << "):\n"
        << "  muz selfhost [info|build|bootstrap|verify|test] [--format text|json]\n"
        << "  muz selfhost compile <in.muz> -o <out.mbc> [--stage <stage1|stage2>]\n"
        << "  muz env [list|inspect|create|select|delete|run] [options]\n"
        << "  muz run-bc <file.mbc>                Execute a compiled MUZBC001 bytecode file\n\n"
        << "Deployment, packaging & native interoperability (MUZ " << muz::MUZ_VERSION << "):\n"
        << "  muz platform [--format text|json]    Show host OS, arch, and toolchains\n"
        << "  muz targets [--format text|json]     List supported targets and availability\n"
        << "  muz build [--release|--debug] [--target <t>] [--bytecode|--launcher|--executable|--wasm]\n"
        << "            [--env <name>] [--dir <proj>] [--out <dir>] [--with-pkg] [--format text|json]\n"
        << "  muz wasm compile <in.muz> [-o <out.wasm>] [--wasi|--standalone] [--format text|json]\n"
        << "  muz wasm [validate|inspect] <file.wasm> [--format text|json]\n"
        << "  muz wasm run <file.wasm> [--export <fn>] [--arg <v>] [--timeout-ms N] [--format text|json]\n"
        << "  muz package [--release|--debug] [--portable] [--target <t>] [--env <name>]\n"
        << "              [--dir <proj>] [--out <file>] [--resource <rel>] [--format text|json]\n"
        << "  muz package inspect <file> [--format text|json]\n"
        << "  muz package verify <file> [--sha256 <hex>] [--format text|json]\n"
        << "  muz package extract <file> --out <dir> [--sha256 <hex>]\n"
        << "  muz publish [--dry-run] [--registry <d>] [--dir <proj>] [--format text|json]\n"
        << "  muz registry [info|search [query]] [--registry <d>] [--format text|json]\n"
        << "  muz registry serve [--port 4873] [--host 127.0.0.1] [--data-dir <dir>]\n"
        << "  muz registry [register|login|info|search|publish|download|yank|unyank|resolve] --url <http://...>\n"
        << "  muz native [info|build|inspect [path]] [--format text|json]\n"
        << "  muz embed example [--lang c|cpp]     Print starter C/C++ embedding example\n";
}

bool parseUnsignedSize(const char* text, std::size_t& outValue) noexcept {
    if (!text || *text == '\0') {
        return false;
    }
    std::size_t value = 0;
    constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
    for (const char* p = text; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        std::size_t digit = static_cast<std::size_t>(*p - '0');
        if (value > (kMax - digit) / 10) {
            return false;
        }
        value = value * 10 + digit;
    }
    outValue = value;
    return true;
}

bool readFile(const std::string& path, std::string& outSource, std::string& outError) {
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec)) {
        outError = "Path '" + path + "' is a directory, not a source file.";
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        outError = "Could not open file '" + path + "'.";
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (ifs.bad()) {
        outError = "Failed while reading file '" + path + "'.";
        return false;
    }
    outSource = oss.str();
    return true;
}

void printDiagnostics(const muz::DiagnosticEngine& diagnostics,
                      const std::string& entryFilename,
                      const std::string& entrySource,
                      bool showSnippets) {
    std::string entryBase = std::filesystem::path(entryFilename).filename().generic_string();
    for (const auto& diag : diagnostics.diagnostics()) {
        bool matchesEntry = showSnippets && !entrySource.empty() &&
                            (diag.location.filename == entryFilename ||
                             diag.location.filename == entryBase);
        if (matchesEntry) {
            std::cerr << diag.formatWithSnippet(entrySource) << '\n';
        } else {
            std::cerr << diag.format() << '\n';
        }
    }
}

std::string jsonEscape(const std::string& s) {
    static const char* kHex = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0x0F]);
                    out.push_back(kHex[c & 0x0F]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc <= 1) {
            printUsage(std::cout);
            return 0;
        }

        // Phase 7 developer ecosystem subcommand dispatch
        {
            std::string cmd = argv[1];
            auto loadToken = []() -> std::string {
                const char* t = std::getenv("MUZ_REGISTRY_TOKEN");
                return (t && *t) ? std::string(t) : "";
            };
            auto collectMuzFiles = [](const std::string& p) -> std::vector<std::string> {
                std::vector<std::string> out;
                std::error_code ec;
                std::filesystem::path fp(p);
                if (std::filesystem::is_regular_file(fp, ec)) {
                    out.push_back(fp.generic_string());
                } else if (std::filesystem::is_directory(fp, ec)) {
                    for (const auto& e : std::filesystem::recursive_directory_iterator(fp, ec)) {
                        if (!e.is_regular_file(ec)) continue;
                        if (e.path().extension() == ".muz") out.push_back(e.path().generic_string());
                    }
                    std::sort(out.begin(), out.end());
                }
                return out;
            };

            if (cmd == "repl") {
                muz::ReplSession repl;
                return repl.runInteractive(std::cin, std::cout);
            }
            if (cmd == "lsp") {
                muz::LspServer server;
                return server.runStdio(std::cin, std::cout);
            }
            if (cmd == "new") {
                std::string projName;
                std::string targetDir;
                std::string tmpl = "app";
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if ((a == "--template" || a == "-t") && i + 1 < argc) tmpl = argv[++i];
                    else if (a == "--dir" && i + 1 < argc) targetDir = argv[++i];
                    else if (projName.empty()) projName = a;
                    else { std::cerr << "Error: Unexpected argument '" << a << "'.\n"; return 1; }
                }
                if (projName.empty()) { std::cerr << "Error: 'muz new' requires a project name.\n"; return 1; }
                if (targetDir.empty()) targetDir = projName;
                std::string err;
                if (!muz::scaffoldProject(targetDir, projName, tmpl, false, err)) {
                    std::cerr << "Error: " << err << "\n";
                    return 1;
                }
                std::cout << "Created MUZ project '" << projName << "' (" << tmpl << ") in " << targetDir << "\n";
                return 0;
            }
            if (cmd == "init") {
                std::string dir = ".";
                std::string name;
                std::string tmpl = "app";
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--name" && i + 1 < argc) name = argv[++i];
                    else if ((a == "--template" || a == "-t") && i + 1 < argc) tmpl = argv[++i];
                    else if (a == "--dir" && i + 1 < argc) dir = argv[++i];
                    else { std::cerr << "Error: Unexpected argument '" << a << "'.\n"; return 1; }
                }
                if (name.empty()) {
                    std::error_code ec;
                    name = std::filesystem::canonical(dir, ec).filename().string();
                    if (name.empty()) name = "muz_app";
                }
                std::string err;
                if (!muz::scaffoldProject(dir, name, tmpl, false, err)) {
                    std::cerr << "Error: " << err << "\n";
                    return 1;
                }
                std::cout << "Initialized MUZ project '" << name << "' in " << dir << "\n";
                return 0;
            }
            if (cmd == "add" || cmd == "remove" || cmd == "install" || cmd == "update" ||
                cmd == "publish" || cmd == "search" || cmd == "list" || cmd == "info") {
                muz::PackageOptions opts;
                opts.authToken = loadToken();
                std::vector<std::string> pos;
                bool isDev = false;
                bool dryRun = false;
                std::string format = "text";
                std::string pathDep;
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--dir" && i + 1 < argc) opts.projectDir = argv[++i];
                    else if (a == "--registry" && i + 1 < argc) opts.registryDir = argv[++i];
                    else if (a == "--cache-dir" && i + 1 < argc) opts.cacheDir = argv[++i];
                    else if (a == "--offline") opts.offline = true;
                    else if (a == "--no-dev") opts.includeDev = false;
                    else if (a == "--dev") isDev = true;
                    else if (a == "--dry-run") dryRun = true;
                    else if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if (a == "--path" && i + 1 < argc) pathDep = argv[++i];
                    else pos.push_back(a);
                }
                std::string err;
                if (cmd == "add") {
                    if (pos.empty()) { std::cerr << "Error: 'muz add' requires a package name.\n"; return 1; }
                    bool isPath = !pathDep.empty();
                    std::string spec = isPath ? pathDep : (pos.size() >= 2 ? pos[1] : "*");
                    if (!muz::addDependency(pos[0], spec, isPath, isDev, opts, err)) {
                        std::cerr << "Error: " << err << "\n"; return 1;
                    }
                    std::cout << "Added dependency '" << pos[0] << "'.\n";
                    return 0;
                }
                if (cmd == "remove") {
                    if (pos.empty()) { std::cerr << "Error: 'muz remove' requires a package name.\n"; return 1; }
                    if (!muz::removeDependency(pos[0], opts, err)) {
                        std::cerr << "Error: " << err << "\n"; return 1;
                    }
                    std::cout << "Removed dependency '" << pos[0] << "'.\n";
                    return 0;
                }
                if (cmd == "install") {
                    muz::Lockfile lock;
                    std::string summary;
                    if (!muz::installPackages(opts, lock, summary, err)) {
                        std::cerr << "Error: " << err << "\n"; return 1;
                    }
                    std::cout << summary << "\n";
                    return 0;
                }
                if (cmd == "update") {
                    muz::Lockfile lock;
                    if (!muz::updateDependencies(opts, lock, err)) {
                        std::cerr << "Error: " << err << "\n"; return 1;
                    }
                    std::cout << "Updated muz.lock (" << lock.packages.size() << " package(s)).\n";
                    return 0;
                }
                if (cmd == "publish") {
                    muz::PackageManifest m;
                    std::string mPath = (std::filesystem::path(opts.projectDir) / "muz.toml").generic_string();
                    if (dryRun) {
                        if (!muz::loadManifestFile(mPath, m, err)) {
                            std::cerr << "Error: " << err << "\n"; return 1;
                        }
                        std::string archiveBytes, integrity;
                        if (!muz::packPackageDirectory(opts.projectDir, archiveBytes, integrity, err, opts)) {
                            std::cerr << "Error: " << err << "\n"; return 1;
                        }
                        if (format == "json") {
                            std::cout << "{\"ok\":true,\"dryRun\":true,\"name\":\"" << jsonEscape(m.name)
                                      << "\",\"version\":\"" << jsonEscape(m.version)
                                      << "\",\"protocolVersion\":" << muz::MUZ_REGISTRY_PROTOCOL_VERSION
                                      << ",\"sizeBytes\":" << archiveBytes.size()
                                      << ",\"integrity\":\"" << jsonEscape(integrity) << "\"}\n";
                        } else {
                            std::cout << "[dry-run] Validated package '" << m.name << "' v" << m.version
                                      << " (" << archiveBytes.size() << " bytes, " << integrity << "). Nothing published.\n";
                        }
                        return 0;
                    }
                    bool hasManifest = muz::loadManifestFile(mPath, m, err);
                    if (!hasManifest) err.clear();
                    std::string integrity;
                    if (!muz::registryPublish(opts.projectDir, opts, integrity, err)) {
                        std::cerr << "Error: " << err << "\n"; return 1;
                    }
                    if (format == "json") {
                        std::cout << "{\"ok\":true,\"dryRun\":false";
                        if (hasManifest) {
                            std::cout << ",\"name\":\"" << jsonEscape(m.name)
                                      << "\",\"version\":\"" << jsonEscape(m.version) << "\"";
                        }
                        std::cout << ",\"protocolVersion\":" << muz::MUZ_REGISTRY_PROTOCOL_VERSION
                                  << ",\"integrity\":\"" << jsonEscape(integrity) << "\"}\n";
                    } else {
                        std::cout << "Published package";
                        if (hasManifest) std::cout << " '" << m.name << "' v" << m.version;
                        std::cout << " (" << integrity << ").\n";
                    }
                    return 0;
                }
                if (cmd == "search") {
                    std::string query = pos.empty() ? "" : pos[0];
                    std::vector<muz::RegistryPackageMeta> results;
                    if (!muz::registrySearch(query, opts, results, err)) {
                        std::cerr << "Error: " << err << "\n"; return 1;
                    }
                    for (const auto& r : results) {
                        std::cout << r.name << " " << r.version;
                        if (!r.description.empty()) std::cout << " - " << r.description;
                        std::cout << "\n";
                    }
                    return 0;
                }
                if (cmd == "list") {
                    muz::PackageManifest m;
                    if (!muz::loadManifestFile((std::filesystem::path(opts.projectDir) / "muz.toml").generic_string(), m, err)) {
                        std::cerr << "Error: " << err << "\n"; return 1;
                    }
                    std::cout << m.name << " " << m.version << "\n";
                    for (const auto& [k, d] : m.dependencies) {
                        std::cout << "  " << k << " " << (d.path.empty() ? d.versionConstraint : ("path:" + d.path)) << "\n";
                    }
                    for (const auto& [k, d] : m.devDependencies) {
                        std::cout << "  " << k << " " << (d.path.empty() ? d.versionConstraint : ("path:" + d.path)) << " (dev)\n";
                    }
                    return 0;
                }
                if (cmd == "info") {
                    if (pos.empty()) { std::cerr << "Error: 'muz info' requires a package name.\n"; return 1; }
                    std::vector<muz::RegistryPackageMeta> vers;
                    if (!muz::registryListVersions(pos[0], opts, vers, err)) {
                        std::cerr << "Error: " << err << "\n"; return 1;
                    }
                    if (vers.empty()) { std::cerr << "Package '" << pos[0] << "' not found.\n"; return 1; }
                    const auto& top = vers.front();
                    std::cout << top.name << " " << top.version << "\n";
                    if (!top.description.empty()) std::cout << "Description: " << top.description << "\n";
                    if (!top.license.empty()) std::cout << "License: " << top.license << "\n";
                    std::cout << "Integrity: " << top.integrity << "\n";
                    std::cout << "Versions:";
                    for (const auto& v : vers) std::cout << " " << v.version;
                    std::cout << "\n";
                    return 0;
                }
            }
            if (cmd == "test") {
                std::string target = ".";
                std::string filter;
                std::string format = "text";
                std::vector<std::string> modPaths;
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--filter" && i + 1 < argc) filter = argv[++i];
                    else if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if ((a == "--module-path" || a == "-I") && i + 1 < argc) modPaths.push_back(argv[++i]);
                    else target = a;
                }
                auto files = muz::discoverMuzTestFiles(target);
                if (files.empty()) {
                    std::cout << "No .muz test files found under '" << target << "'.\n";
                    return 0;
                }
                auto rep = muz::runMuzTests(files, filter, modPaths);
                if (format == "json") std::cout << muz::formatTestReportJson(rep);
                else std::cout << muz::formatTestReportText(rep);
                return rep.failed == 0 ? 0 : 1;
            }
            if (cmd == "debug") {
                std::string target;
                std::vector<std::size_t> initialBreaks;
                bool stopOnExc = false;
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--break" && i + 1 < argc) {
                        std::size_t ln = 0;
                        if (parseUnsignedSize(argv[++i], ln) && ln > 0) initialBreaks.push_back(ln);
                    } else if (a == "--stop-on-exception") {
                        stopOnExc = true;
                    } else if (target.empty()) {
                        target = a;
                    }
                }
                if (target.empty()) { std::cerr << "Error: 'muz debug' requires a .muz file.\n"; return 1; }
                std::string src, err;
                if (!readFile(target, src, err)) { std::cerr << "Error: " << err << "\n"; return 1; }
                muz::MuzEngine engine;
                muz::DiagnosticEngine diag;
                auto art = engine.compileFile(target, diag);
                if (!art.ok || diag.hasErrors()) {
                    printDiagnostics(diag, target, src, true);
                    return 2;
                }
                muz::Debugger dbg;
                dbg.setSourceText(target, src);
                dbg.setStopOnException(stopOnExc);
                for (std::size_t ln : initialBreaks) dbg.addBreakpoint(target, ln);
                if (initialBreaks.empty()) dbg.startStepping();
                dbg.attachInteractiveCli(std::cin, std::cout);
                muz::VirtualMachine vm(diag, std::cout, std::cin);
                vm.setPolicy(engine.policy());
                vm.setDebugger(&dbg);
                bool ok = vm.execute(art.bytecode);
                if (!ok || diag.hasErrors()) {
                    printDiagnostics(diag, target, src, true);
                    return 3;
                }
                return vm.exitRequested() ? vm.exitCode() : 0;
            }
            if (cmd == "doc") {
                std::string target = ".";
                std::string format = "md";
                std::string outPath;
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if ((a == "--out" || a == "-o") && i + 1 < argc) outPath = argv[++i];
                    else target = a;
                }
                auto files = collectMuzFiles(target);
                std::vector<muz::ModuleDoc> docs;
                for (const auto& f : files) {
                    std::string src, err;
                    if (readFile(f, src, err)) docs.push_back(muz::generateModuleDoc(src, f));
                }
                std::string rendered = (format == "html")
                    ? muz::renderDocHtml(docs)
                    : muz::renderDocMarkdown(docs);
                if (!outPath.empty()) {
                    std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
                    if (!ofs) { std::cerr << "Error: Could not write '" << outPath << "'.\n"; return 1; }
                    ofs << rendered;
                } else {
                    std::cout << rendered;
                }
                return 0;
            }
            if (cmd == "fmt") {
                std::string target = ".";
                bool checkOnly = false;
                bool toStdout = false;
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--check") checkOnly = true;
                    else if (a == "--stdout") toStdout = true;
                    else target = a;
                }
                auto files = collectMuzFiles(target);
                bool anyChanged = false;
                for (const auto& f : files) {
                    std::string src, err;
                    if (!readFile(f, src, err)) { std::cerr << "Error: " << err << "\n"; return 1; }
                    auto fr = muz::formatSource(src, f);
                    if (!fr.ok) { std::cerr << fr.error << "\n"; return 2; }
                    if (toStdout) {
                        std::cout << fr.formatted;
                    } else if (fr.changed) {
                        anyChanged = true;
                        if (checkOnly) {
                            std::cout << "Would reformat: " << f << "\n";
                        } else {
                            std::ofstream ofs(f, std::ios::binary | std::ios::trunc);
                            ofs << fr.formatted;
                            std::cout << "Formatted: " << f << "\n";
                        }
                    }
                }
                return (checkOnly && anyChanged) ? 1 : 0;
            }
            if (cmd == "lint") {
                std::string target = ".";
                std::string format = "text";
                muz::LintConfig cfg;
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if (a == "--deny-warnings") cfg.denyWarnings = true;
                    else if (a == "--disable" && i + 1 < argc) cfg.disabledRules.push_back(argv[++i]);
                    else target = a;
                }
                auto files = collectMuzFiles(target);
                std::vector<muz::LintIssue> allIssues;
                for (const auto& f : files) {
                    std::string src, err;
                    if (!readFile(f, src, err)) { std::cerr << "Error: " << err << "\n"; return 1; }
                    auto iss = muz::lintSource(src, f, cfg);
                    allIssues.insert(allIssues.end(), iss.begin(), iss.end());
                }
                if (format == "json") std::cout << muz::formatLintJson(allIssues);
                else std::cout << muz::formatLintText(allIssues);
                bool fail = false;
                for (const auto& i : allIssues) {
                    if (i.severity == muz::LintSeverity::Error ||
                        (cfg.denyWarnings && i.severity == muz::LintSeverity::Warning)) {
                        fail = true;
                        break;
                    }
                }
                return fail ? 1 : 0;
            }
            if (cmd == "run-bc") {
                if (argc < 3) { std::cerr << "Error: 'muz run-bc' requires a .mbc bytecode file.\n"; return 1; }
                std::string bcPath = argv[2];
                muz::BytecodeProgram prog;
                std::string loadErr;
                if (!muz::loadBytecodeFile(bcPath, muz::StdLib::builtins().size(), prog, loadErr)) {
                    std::cerr << "Error: " << loadErr << "\n";
                    return 2;
                }
                muz::DiagnosticEngine diag;
                muz::VirtualMachine vm(diag, std::cout, std::cin);
                muz::RuntimePolicy pol;
                pol.executableName = argv[0] ? std::string(argv[0]) : "muz";
                for (int i = 3; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--") continue;
                    pol.scriptArgs.push_back(a);
                }
                vm.setPolicy(pol);
                bool ok = vm.execute(prog);
                if (!ok || diag.hasErrors()) {
                    printDiagnostics(diag, bcPath, "", false);
                    return 3;
                }
                return vm.exitRequested() ? vm.exitCode() : 0;
            }
            if (cmd == "platform") {
                std::string format = "text";
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else { std::cerr << "Error: Unknown 'muz platform' option '" << a << "'.\n"; return 1; }
                }
                auto host = muz::detectHostPlatform();
                auto tools = muz::detectAvailableToolchains();
                auto vers = muz::getSystemVersionInfo();
                if (format == "json") {
                    std::cout << "{\"platform\":" << muz::hostPlatformInfoToJson(host)
                              << ",\"versions\":" << muz::versionInfoToJson(vers)
                              << ",\"toolchains\":" << muz::toolchainsToJson(tools) << "}\n";
                } else {
                    std::cout << "MUZ Platform Information (v" << muz::MUZ_VERSION << ")\n"
                              << "  Target ID:    " << host.targetId << "\n"
                              << "  OS:           " << host.osName << " (" << host.osDetail << ")\n"
                              << "  Arch:         " << host.archName << " (" << host.pointerBits << "-bit, "
                              << (host.isLittleEndian ? "little-endian" : "big-endian") << ")\n"
                              << "  Termux:       " << (host.isTermux ? "yes" : "no") << "\n"
                              << "  Compiler:     " << host.compilerName << " " << host.compilerVersion << "\n"
                              << "  Install dir:  " << host.defaultInstallPrefix << "\n"
                              << "  Bytecode ABI: MUZBC001 v" << vers.bytecodeFormatVersion << "\n"
                              << "  Package ABI:  MUZAPP01 v" << vers.packageFormatVersion << "\n"
                              << "  C API / FFI:  v" << vers.cApiVersion << " / v" << vers.ffiInterfaceVersion << "\n"
                              << "  Toolchains:\n";
                    for (const auto& t : tools) {
                        std::cout << "    " << (t.available ? "[OK]   " : "[MISS] ") << t.name;
                        if (t.available) std::cout << " (" << t.path << ")";
                        std::cout << "\n";
                    }
                }
                return 0;
            }
            if (cmd == "targets") {
                std::string format = "text";
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else { std::cerr << "Error: Unknown 'muz targets' option '" << a << "'.\n"; return 1; }
                }
                auto targets = muz::listSupportedTargets();
                if (format == "json") {
                    std::cout << "{\"targets\":" << muz::targetsToJson(targets) << "}\n";
                } else {
                    std::cout << "MUZ Build Targets (v" << muz::MUZ_VERSION << ")\n";
                    for (const auto& t : targets) {
                        std::cout << "  " << (t.available ? "[AVAIL] " : "[UNAV]  ")
                                  << t.id << " (" << t.buildMode << ", " << t.backendKind << ")"
                                  << (t.testedOnHost ? " [host]" : "") << "\n"
                                  << "          " << t.notes << "\n";
                    }
                }
                return 0;
            }
            if (cmd == "build") {
                muz::AppBuildConfig cfg;
                std::string format = "text";
                for (int i = 2; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--env" && i + 1 < argc) cfg.envName = argv[++i];
                    else if ((a == "--out" || a == "-o") && i + 1 < argc) cfg.outDir = argv[++i];
                    else if (a == "--dir" && i + 1 < argc) cfg.projectDir = argv[++i];
                    else if (a == "--target" && i + 1 < argc) cfg.targetId = argv[++i];
                    else if (a == "--entry" && i + 1 < argc) cfg.entryOverride = argv[++i];
                    else if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if (a == "--release") cfg.release = true;
                    else if (a == "--debug") cfg.release = false;
                    else if (a == "--bytecode") cfg.mode = "bytecode";
                    else if (a == "--launcher" || a == "--executable") cfg.mode = "launcher";
                    else if (a == "--wasm") cfg.mode = "wasm";
                    else if (a == "--with-pkg") cfg.includePackage = true;
                    else if (a == "--no-pkg") cfg.includePackage = false;
                    else {
                        std::cerr << "Error: Unknown 'muz build' option '" << a << "'.\n";
                        return 1;
                    }
                }
                auto rep = muz::buildApplication(cfg);
                if (format == "json") {
                    std::cout << muz::appBuildResultToJson(rep) << "\n";
                } else if (rep.ok) {
                    std::cout << "Built '" << rep.projectName << "' v" << rep.version
                              << " (target=" << rep.targetId << ", mode=" << rep.mode
                              << ", profile=" << rep.buildProfile << ", env=" << rep.environment << ")\n";
                    if (!rep.wasmPath.empty()) {
                        std::cout << "  WASM:     " << rep.wasmPath << " (" << rep.wasmBytes
                                  << " bytes, sha256=" << rep.wasmSha256
                                  << ", wasi=" << (rep.usesWasi ? "yes" : "no") << ")\n";
                    } else {
                        std::cout << "  Bytecode: " << rep.bytecodePath << " (" << rep.bytecodeBytes
                                  << " bytes, sha256=" << rep.bytecodeSha256 << ")\n";
                    }
                    if (!rep.launcherPath.empty()) {
                        std::cout << "  Launcher: " << rep.launcherPath << " (" << rep.launcherBytes
                                  << " bytes, sha256=" << rep.launcherSha256 << ")\n";
                    }
                    if (!rep.packagePath.empty()) {
                        std::cout << "  Package:  " << rep.packagePath << "\n";
                    }
                    std::cout << "  Manifest: " << rep.manifestPath << "\n";
                } else {
                    std::cerr << "Error: " << rep.error << "\n";
                }
                return rep.ok ? 0 : 1;
            }
            if (cmd == "wasm") {
                std::string sub = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "info";
                std::string format = "text";
                std::string inputFile;
                std::string outputFile;
                std::string exportName;
                std::vector<std::string> runArgs;
                bool wasi = true;
                std::uint32_t maxMemPages = 64;
                std::uint32_t timeoutMs = 5000;
                for (int i = 3; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if ((a == "-o" || a == "--out") && i + 1 < argc) outputFile = argv[++i];
                    else if (a == "--export" && i + 1 < argc) exportName = argv[++i];
                    else if (a == "--arg" && i + 1 < argc) runArgs.push_back(argv[++i]);
                    else if (a == "--wasi") wasi = true;
                    else if (a == "--standalone") wasi = false;
                    else if (a == "--max-memory-pages" && i + 1 < argc) {
                        std::size_t v = 0;
                        if (!parseUnsignedSize(argv[++i], v) || v == 0) {
                            std::cerr << "Error: Invalid --max-memory-pages value.\n"; return 1;
                        }
                        maxMemPages = static_cast<std::uint32_t>(v);
                    } else if (a == "--timeout-ms" && i + 1 < argc) {
                        std::size_t v = 0;
                        if (!parseUnsignedSize(argv[++i], v) || v == 0) {
                            std::cerr << "Error: Invalid --timeout-ms value.\n"; return 1;
                        }
                        timeoutMs = static_cast<std::uint32_t>(v);
                    } else if (inputFile.empty() && !a.empty() && a[0] != '-') {
                        inputFile = a;
                    } else {
                        std::cerr << "Error: Unknown 'muz wasm' option '" << a << "'.\n";
                        return 1;
                    }
                }
                if (sub == "info") {
                    std::string rtName;
                    bool hasRt = muz::isWasmRuntimeAvailable(rtName);
                    if (format == "json") {
                        std::cout << "{\"ok\":true,\"compiler\":\"native-wasm-mvp-v1\",\"wasiSupport\":true,\"runtimeAvailable\":"
                                  << (hasRt ? "true" : "false") << ",\"runtimeName\":\"" << jsonEscape(rtName) << "\"}\n";
                    } else {
                        std::cout << "MUZ WebAssembly Backend (native-wasm-mvp-v1)\n"
                                  << "  Target:  wasm32 / wasm32-wasi (genuine .wasm MVP v1)\n"
                                  << "  Runtime: " << (hasRt ? rtName : "unavailable") << "\n";
                    }
                    return 0;
                }
                if (sub == "compile") {
                    if (inputFile.empty()) {
                        std::cerr << "Error: 'muz wasm compile' requires an input .muz file.\n";
                        return 1;
                    }
                    if (outputFile.empty()) {
                        std::filesystem::path p(inputFile);
                        p.replace_extension(".wasm");
                        outputFile = p.generic_string();
                    }
                    muz::WasmCompileOptions opts;
                    opts.wasi = wasi;
                    opts.maxMemoryPages = std::max(1u, maxMemPages);
                    auto res = muz::compileMuzFileToWasm(inputFile, opts);
                    if (res.ok) {
                        std::ofstream ofs(outputFile, std::ios::binary);
                        if (!ofs) {
                            std::cerr << "Error: Failed to write output file '" << outputFile << "'.\n";
                            return 1;
                        }
                        ofs.write(reinterpret_cast<const char*>(res.wasmBytes.data()),
                                  static_cast<std::streamsize>(res.wasmBytes.size()));
                        if (!ofs.good()) {
                            std::cerr << "Error: Failed while writing '" << outputFile << "'.\n";
                            return 1;
                        }
                    }
                    if (format == "json") {
                        std::cout << muz::wasmCompileResultToJson(res) << "\n";
                    } else if (res.ok) {
                        std::cout << "Compiled " << inputFile << " -> " << outputFile
                                  << " (" << res.wasmBytes.size() << " bytes, sha256=" << res.sha256
                                  << ", wasi=" << (res.usesWasi ? "yes" : "no") << ")\n";
                    } else {
                        std::cerr << "Error: " << res.error << "\n";
                    }
                    return res.ok ? 0 : 1;
                }
                if (sub == "validate" || sub == "inspect") {
                    if (inputFile.empty()) {
                        std::cerr << "Error: 'muz wasm " << sub << "' requires a .wasm file.\n";
                        return 1;
                    }
                    auto info = muz::inspectWasmFile(inputFile);
                    if (format == "json") {
                        std::cout << muz::wasmModuleInfoToJson(info) << "\n";
                    } else if (info.valid) {
                        std::cout << "Valid WebAssembly v" << info.version << ": " << inputFile
                                  << " (" << info.sizeBytes << " bytes, sha256=" << info.sha256 << ")\n"
                                  << "  Sections: " << info.sections.size()
                                  << "  Types: " << info.typeCount
                                  << "  Functions: " << info.functionCount
                                  << "  Globals: " << info.globalCount
                                  << "  Data segments: " << info.dataSegmentCount << "\n";
                        if (info.hasMemory) {
                            std::cout << "  Memory:   min=" << info.memoryMinPages << " pages";
                            if (info.memoryHasMax) std::cout << ", max=" << info.memoryMaxPages << " pages";
                            std::cout << "\n";
                        }
                        if (!info.imports.empty()) {
                            std::cout << "  Imports:  ";
                            for (std::size_t i = 0; i < info.imports.size(); ++i) {
                                if (i) std::cout << ", ";
                                std::cout << info.imports[i].module << "." << info.imports[i].field;
                            }
                            std::cout << "\n";
                        }
                        if (!info.exports.empty()) {
                            std::cout << "  Exports:  ";
                            for (std::size_t i = 0; i < info.exports.size(); ++i) {
                                if (i) std::cout << ", ";
                                std::cout << info.exports[i].name;
                            }
                            std::cout << "\n";
                        }
                    } else {
                        std::cerr << "Error: " << info.error << "\n";
                    }
                    return info.valid ? 0 : 1;
                }
                if (sub == "run") {
                    if (inputFile.empty()) {
                        std::cerr << "Error: 'muz wasm run' requires a .wasm file.\n";
                        return 1;
                    }
                    muz::WasmRunOptions ropts;
                    ropts.exportName = exportName;
                    ropts.args = runArgs;
                    ropts.maxMemoryPages = maxMemPages;
                    ropts.timeoutMs = timeoutMs;
                    auto rres = muz::runWasmFile(inputFile, ropts);
                    if (format == "json") {
                        std::cout << muz::wasmRunResultToJson(rres) << "\n";
                    } else if (rres.ok) {
                        std::cout << rres.stdoutText;
                        if (!rres.stderrText.empty()) std::cerr << rres.stderrText;
                        if (rres.exitCode != 0) return rres.exitCode;
                    } else {
                        std::cerr << "Error: " << rres.error << "\n";
                        return 1;
                    }
                    return rres.ok ? rres.exitCode : 1;
                }
                std::cerr << "Error: Unknown 'muz wasm' subcommand '" << sub << "'. Expected info, compile, validate, inspect, or run.\n";
                return 1;
            }
            if (cmd == "package") {
                std::string sub = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "create";
                std::string format = "text";
                if (sub == "inspect") {
                    std::string file;
                    for (int i = 3; i < argc; ++i) {
                        std::string a = argv[i];
                        if (a == "--format" && i + 1 < argc) format = argv[++i];
                        else if (file.empty() && !a.empty() && a[0] != '-') file = a;
                        else { std::cerr << "Error: Unknown 'muz package inspect' option '" << a << "'.\n"; return 1; }
                    }
                    if (file.empty()) { std::cerr << "Error: 'muz package inspect' requires a package path.\n"; return 1; }
                    auto insp = muz::inspectAppPackage(file);
                    if (format == "json") {
                        std::cout << muz::appPackageInspectionToJson(insp) << "\n";
                    } else if (insp.ok) {
                        std::cout << "Package: " << insp.manifest.name << " v" << insp.manifest.version
                                  << " (" << insp.formatKind << " v" << insp.formatVersion << ")\n"
                                  << "  Target:   " << insp.manifest.targetPlatform << "\n"
                                  << "  Size:     " << insp.sizeBytes << " bytes (" << insp.fileCount << " files)\n"
                                  << "  SHA-256:  " << insp.sha256 << "\n"
                                  << "  Portable: " << (insp.manifest.portable ? "yes" : "no") << "\n"
                                  << "  Env:      " << insp.manifest.environment << "\n"
                                  << "  Files:\n";
                        for (const auto& f : insp.files) std::cout << "    - " << f << "\n";
                    } else {
                        std::cerr << "Error: " << insp.error << "\n";
                    }
                    return insp.ok ? 0 : 1;
                }
                if (sub == "verify") {
                    std::string file, expectedSha;
                    for (int i = 3; i < argc; ++i) {
                        std::string a = argv[i];
                        if (a == "--format" && i + 1 < argc) format = argv[++i];
                        else if (a == "--sha256" && i + 1 < argc) expectedSha = argv[++i];
                        else if (file.empty() && !a.empty() && a[0] != '-') file = a;
                        else { std::cerr << "Error: Unknown 'muz package verify' option '" << a << "'.\n"; return 1; }
                    }
                    if (file.empty()) { std::cerr << "Error: 'muz package verify' requires a package path.\n"; return 1; }
                    muz::AppPackageInspection insp;
                    std::string err;
                    bool ok = muz::verifyAppPackage(file, expectedSha, insp, err);
                    if (format == "json") {
                        std::cout << muz::appPackageInspectionToJson(insp) << "\n";
                    } else if (ok) {
                        std::cout << "VERIFIED: " << insp.manifest.name << " v" << insp.manifest.version
                                  << " (sha256=" << insp.sha256 << ", " << insp.fileCount << " files)\n";
                    } else {
                        std::cerr << "VERIFY FAILED: " << err << "\n";
                    }
                    return ok ? 0 : 1;
                }
                if (sub == "extract") {
                    std::string file, outDir, expectedSha;
                    for (int i = 3; i < argc; ++i) {
                        std::string a = argv[i];
                        if ((a == "--out" || a == "-o") && i + 1 < argc) outDir = argv[++i];
                        else if (a == "--sha256" && i + 1 < argc) expectedSha = argv[++i];
                        else if (file.empty() && !a.empty() && a[0] != '-') file = a;
                        else { std::cerr << "Error: Unknown 'muz package extract' option '" << a << "'.\n"; return 1; }
                    }
                    if (file.empty() || outDir.empty()) {
                        std::cerr << "Error: 'muz package extract' requires <file> and --out <dir>.\n";
                        return 1;
                    }
                    std::string err;
                    if (!muz::extractAppPackage(file, outDir, expectedSha, err)) {
                        std::cerr << "Error: " << err << "\n";
                        return 1;
                    }
                    std::cout << "Extracted '" << file << "' -> '" << outDir << "'.\n";
                    return 0;
                }
                if (sub != "create") {
                    std::cerr << "Error: Unknown 'muz package' subcommand '" << sub << "'. Expected create, inspect, verify, or extract.\n";
                    return 1;
                }
                muz::AppPackageConfig pcfg;
                int startIdx = (argc >= 3 && argv[2][0] != '-') ? 3 : 2;
                for (int i = startIdx; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--dir" && i + 1 < argc) pcfg.projectDir = argv[++i];
                    else if (a == "--env" && i + 1 < argc) pcfg.envName = argv[++i];
                    else if (a == "--target" && i + 1 < argc) pcfg.targetId = argv[++i];
                    else if ((a == "--out" || a == "-o") && i + 1 < argc) pcfg.outPath = argv[++i];
                    else if (a == "--resource" && i + 1 < argc) pcfg.resources.push_back(argv[++i]);
                    else if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if (a == "--release") pcfg.release = true;
                    else if (a == "--debug") pcfg.release = false;
                    else if (a == "--portable") pcfg.portable = true;
                    else {
                        std::cerr << "Error: Unknown 'muz package' option '" << a << "'.\n";
                        return 1;
                    }
                }
                auto pr = muz::createAppPackage(pcfg);
                if (format == "json") {
                    std::cout << muz::appPackageResultToJson(pr) << "\n";
                } else if (pr.ok) {
                    std::cout << "Packaged '" << pr.manifest.name << "' v" << pr.manifest.version
                              << " -> " << pr.packagePath << " (" << pr.sizeBytes << " bytes, "
                              << pr.fileCount << " files, sha256=" << pr.sha256 << ")\n";
                } else {
                    std::cerr << "Error: " << pr.error << "\n";
                }
                return pr.ok ? 0 : 1;
            }
            if (cmd == "registry") {
                std::string sub = (argc >= 3) ? argv[2] : "info";
                muz::PackageOptions opts;
                std::string format = "text";
                std::string url;
                std::string token;
                std::string username;
                std::string password;
                std::string pkgName;
                std::string pkgVer;
                std::string filePath;
                std::string outPath;
                std::string reason;
                std::string dataDir = "./registry-data";
                std::string host = "127.0.0.1";
                std::string port = "4873";
                std::vector<std::string> posArgs;
                for (int i = 3; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--registry" && i + 1 < argc) opts.registryDir = argv[++i];
                    else if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if (a == "--url" && i + 1 < argc) url = argv[++i];
                    else if (a == "--token" && i + 1 < argc) token = argv[++i];
                    else if (a == "--user" && i + 1 < argc) username = argv[++i];
                    else if (a == "--password" && i + 1 < argc) password = argv[++i];
                    else if (a == "--file" && i + 1 < argc) filePath = argv[++i];
                    else if ((a == "--out" || a == "-o") && i + 1 < argc) outPath = argv[++i];
                    else if (a == "--reason" && i + 1 < argc) reason = argv[++i];
                    else if (a == "--data-dir" && i + 1 < argc) dataDir = argv[++i];
                    else if (a == "--host" && i + 1 < argc) host = argv[++i];
                    else if (a == "--port" && i + 1 < argc) port = argv[++i];
                    else if (!a.empty() && a[0] != '-') posArgs.push_back(a);
                    else { std::cerr << "Error: Unknown 'muz registry' option '" << a << "'.\n"; return 1; }
                }
                if (token.empty()) {
                    if (const char* envTok = std::getenv("MUZ_REGISTRY_TOKEN")) token = envTok;
                }
                if (url.empty() && sub != "info" && sub != "search") {
                    if (const char* envUrl = std::getenv("MUZ_REGISTRY_URL")) url = envUrl;
                }
                if (sub == "serve") {
#if (defined(__unix__) || defined(__APPLE__)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__)
                    std::string nodeBin = muz::findExecutableInPath("node");
                    if (nodeBin.empty()) {
                        std::cerr << "Error: 'node' executable not found in PATH.\n";
                        return 1;
                    }
                    std::string script = "registry-server/server.ts";
                    if (!std::filesystem::is_regular_file(script)) {
                        std::string exeDir = muz::currentExecutableDir();
                        std::string alt = exeDir + "/../registry-server/server.ts";
                        if (std::filesystem::is_regular_file(alt)) script = alt;
                    }
                    ::setenv("PORT", port.c_str(), 1);
                    ::setenv("HOST", host.c_str(), 1);
                    ::setenv("MUZ_REGISTRY_DATA_DIR", dataDir.c_str(), 1);
                    std::vector<std::string> args = {nodeBin, "--experimental-strip-types", script};
                    std::vector<char*> argvC;
                    for (auto& s : args) argvC.push_back(s.data());
                    argvC.push_back(nullptr);
                    ::execv(nodeBin.c_str(), argvC.data());
                    std::cerr << "Error: Failed to exec registry server.\n";
                    return 127;
#else
                    std::cerr << "Error: Run 'node --experimental-strip-types registry-server/server.ts' directly on this platform.\n";
                    return 1;
#endif
                }
                if (!url.empty()) {
#if (defined(__unix__) || defined(__APPLE__)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__)
                    while (!url.empty() && url.back() == '/') url.pop_back();
                    std::string curlBin = muz::findExecutableInPath("curl");
                    if (curlBin.empty()) {
                        std::cerr << "Error: 'curl' is required for hosted HTTP registry client commands.\n";
                        return 1;
                    }
                    auto runCurlWithConfig = [&](const std::vector<std::string>& curlArgs,
                                                 const std::string& stdinConfig,
                                                 std::string& outBody) -> int {
                        int inPipe[2] = {-1, -1};
                        int outPipe[2] = {-1, -1};
                        if (::pipe(inPipe) != 0 || ::pipe(outPipe) != 0) return -1;
                        pid_t pid = ::fork();
                        if (pid < 0) return -1;
                        if (pid == 0) {
                            ::dup2(inPipe[0], STDIN_FILENO);
                            ::dup2(outPipe[1], STDOUT_FILENO);
                            ::close(inPipe[0]); ::close(inPipe[1]);
                            ::close(outPipe[0]); ::close(outPipe[1]);
                            std::vector<char*> argvC;
                            argvC.push_back(const_cast<char*>(curlBin.c_str()));
                            for (const auto& a : curlArgs) argvC.push_back(const_cast<char*>(a.c_str()));
                            argvC.push_back(nullptr);
                            ::execv(curlBin.c_str(), argvC.data());
                            ::_exit(127);
                        }
                        ::close(inPipe[0]);
                        ::close(outPipe[1]);
                        if (!stdinConfig.empty()) {
                            std::size_t off = 0;
                            while (off < stdinConfig.size()) {
                                ssize_t wn = ::write(inPipe[1], stdinConfig.data() + off, stdinConfig.size() - off);
                                if (wn <= 0) break;
                                off += static_cast<std::size_t>(wn);
                            }
                        }
                        ::close(inPipe[1]);
                        char buf[4096];
                        ssize_t n;
                        outBody.clear();
                        while ((n = ::read(outPipe[0], buf, sizeof(buf))) > 0) {
                            outBody.append(buf, static_cast<std::size_t>(n));
                        }
                        ::close(outPipe[0]);
                        int status = 0;
                        ::waitpid(pid, &status, 0);
                        return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
                    };

                    std::string authCfg;
                    if (!token.empty()) {
                        // Passed over stdin pipe via curl --config - so token never appears in argv!
                        authCfg = "header = \"Authorization: Bearer " + token + "\"\n";
                    }
                    std::string resp;
                    int rc = 0;
                    if (sub == "info" && posArgs.empty()) {
                        rc = runCurlWithConfig({"-sS", "--fail-with-body", "--config", "-", url + "/v1/health"}, authCfg, resp);
                    } else if (sub == "info") {
                        rc = runCurlWithConfig({"-sS", "--fail-with-body", "--config", "-", url + "/v1/packages/" + posArgs[0]}, authCfg, resp);
                    } else if (sub == "search") {
                        std::string q = posArgs.empty() ? "" : posArgs[0];
                        rc = runCurlWithConfig({"-sS", "--fail-with-body", "--config", "-", url + "/v1/packages?q=" + q}, authCfg, resp);
                    } else if (sub == "register" || sub == "login") {
                        if (username.empty() || password.empty()) {
                            std::cerr << "Error: '" << sub << "' requires --user <u> and --password <p>.\n";
                            return 1;
                        }
                        std::string body = "{\"username\":\"" + jsonEscape(username) + "\",\"password\":\"" + jsonEscape(password) + "\"}";
                        rc = runCurlWithConfig({"-sS", "--fail-with-body", "-X", "POST",
                                                "-H", "Content-Type: application/json",
                                                "-d", body, "--config", "-",
                                                url + "/v1/auth/" + sub}, authCfg, resp);
                    } else if (sub == "publish") {
                        if (posArgs.size() < 2 || filePath.empty()) {
                            std::cerr << "Error: Usage: muz registry publish <name> <version> --file <archive.muzpkg|muzapp> --url <url> --token <tok>\n";
                            return 1;
                        }
                        pkgName = posArgs[0];
                        pkgVer = posArgs[1];
                        std::string fileBytes, ioErr;
                        if (!readFile(filePath, fileBytes, ioErr)) {
                            std::cerr << "Error: " << ioErr << "\n";
                            return 1;
                        }
                        std::string sha = muz::sha256Hex(fileBytes);
                        rc = runCurlWithConfig({"-sS", "--fail-with-body", "-X", "PUT",
                                                "-H", "Content-Type: application/octet-stream",
                                                "-H", "X-Muz-Sha256: " + sha,
                                                "--data-binary", "@" + filePath,
                                                "--config", "-",
                                                url + "/v1/packages/" + pkgName + "/" + pkgVer}, authCfg, resp);
                    } else if (sub == "download") {
                        if (posArgs.size() < 2) {
                            std::cerr << "Error: Usage: muz registry download <name> <version> --url <url> [--out <file>]\n";
                            return 1;
                        }
                        pkgName = posArgs[0];
                        pkgVer = posArgs[1];
                        std::string targetFile = outPath.empty() ? (pkgName + "-" + pkgVer + ".muzpkg") : outPath;
                        std::string hdrs;
                        rc = runCurlWithConfig({"-sS", "--fail-with-body", "-D", "-",
                                                "-o", targetFile, "--config", "-",
                                                url + "/v1/packages/" + pkgName + "/" + pkgVer + "/download"}, authCfg, hdrs);
                        if (rc == 0) {
                            // Verify X-Muz-Sha256 header against downloaded file bytes!
                            std::string expectedSha;
                            std::istringstream hss(hdrs);
                            std::string line;
                            while (std::getline(hss, line)) {
                                if (!line.empty() && line.back() == '\r') line.pop_back();
                                std::string lower = line;
                                std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                                if (lower.rfind("x-muz-sha256:", 0) == 0) {
                                    expectedSha = line.substr(13);
                                    while (!expectedSha.empty() && expectedSha.front() == ' ') expectedSha.erase(expectedSha.begin());
                                }
                            }
                            std::string dlBytes, ioErr;
                            if (!readFile(targetFile, dlBytes, ioErr)) {
                                std::cerr << "Error: Failed to read downloaded file: " << ioErr << "\n";
                                return 1;
                            }
                            std::string actualSha = muz::sha256Hex(dlBytes);
                            if (!expectedSha.empty() && actualSha != expectedSha) {
                                std::filesystem::remove(targetFile);
                                std::cerr << "Error: SHA-256 verification failed! expected=" << expectedSha << " actual=" << actualSha << "\n";
                                return 1;
                            }
                            std::cout << "{\"ok\":true,\"file\":\"" << jsonEscape(targetFile)
                                      << "\",\"sizeBytes\":" << dlBytes.size()
                                      << ",\"sha256\":\"" << actualSha << "\"}\n";
                            return 0;
                        }
                        resp = hdrs;
                    } else if (sub == "yank" || sub == "unyank") {
                        if (posArgs.size() < 2) {
                            std::cerr << "Error: Usage: muz registry " << sub << " <name> <version> --url <url> --token <tok>\n";
                            return 1;
                        }
                        std::string body = "{\"reason\":\"" + jsonEscape(reason.empty() ? "yanked" : reason) + "\"}";
                        rc = runCurlWithConfig({"-sS", "--fail-with-body", "-X", "POST",
                                                "-H", "Content-Type: application/json",
                                                "-d", body, "--config", "-",
                                                url + "/v1/packages/" + posArgs[0] + "/" + posArgs[1] + "/" + sub}, authCfg, resp);
                    } else if (sub == "resolve") {
                        if (posArgs.empty()) {
                            std::cerr << "Error: Usage: muz registry resolve <name=constraint> ... --url <url>\n";
                            return 1;
                        }
                        std::ostringstream oss;
                        oss << "{\"dependencies\":{";
                        for (std::size_t i = 0; i < posArgs.size(); ++i) {
                            if (i) oss << ",";
                            auto eq = posArgs[i].find('=');
                            std::string k = (eq == std::string::npos) ? posArgs[i] : posArgs[i].substr(0, eq);
                            std::string v = (eq == std::string::npos) ? "*" : posArgs[i].substr(eq + 1);
                            oss << "\"" << jsonEscape(k) << "\":\"" << jsonEscape(v) << "\"";
                        }
                        oss << "}}";
                        rc = runCurlWithConfig({"-sS", "--fail-with-body", "-X", "POST",
                                                "-H", "Content-Type: application/json",
                                                "-d", oss.str(), "--config", "-",
                                                url + "/v1/resolve"}, authCfg, resp);
                    } else {
                        std::cerr << "Error: Unknown hosted registry subcommand '" << sub << "'.\n";
                        return 1;
                    }
                    if (!resp.empty()) {
                        (rc == 0 ? std::cout : std::cerr) << resp << (resp.back() == '\n' ? "" : "\n");
                    }
                    return rc == 0 ? 0 : 1;
#else
                    std::cerr << "Error: Hosted HTTP registry CLI client requires POSIX fork/exec.\n";
                    return 1;
#endif
                }
                std::string query = posArgs.empty() ? "" : posArgs[0];
                std::string err;
                if (sub == "info") {
                    std::error_code ec;
                    bool exists = !opts.registryDir.empty() && std::filesystem::is_directory(opts.registryDir, ec);
                    std::vector<muz::RegistryPackageMeta> pkgs;
                    if (exists && !muz::registrySearch("", opts, pkgs, err)) {
                        if (format == "json") {
                            std::cout << "{\"ok\":false,\"protocolVersion\":" << muz::MUZ_REGISTRY_PROTOCOL_VERSION
                                      << ",\"mode\":\"local-directory\""
                                      << ",\"registryDir\":\"" << jsonEscape(opts.registryDir)
                                      << "\",\"exists\":true,\"error\":\"" << jsonEscape(err) << "\"}\n";
                        } else {
                            std::cerr << "Error: " << err << "\n";
                        }
                        return 1;
                    }
                    if (format == "json") {
                        std::cout << "{\"ok\":true,\"protocolVersion\":" << muz::MUZ_REGISTRY_PROTOCOL_VERSION
                                  << ",\"mode\":\"local-directory\""
                                  << ",\"registryDir\":\"" << jsonEscape(opts.registryDir) << "\""
                                  << ",\"exists\":" << (exists ? "true" : "false")
                                  << ",\"packageCount\":" << pkgs.size() << "}\n";
                    } else {
                        std::cout << "MUZ Local Registry (protocol v" << muz::MUZ_REGISTRY_PROTOCOL_VERSION << ")\n"
                                  << "  Mode:     local-directory (pass --url <http://...> for hosted HTTP registry)\n"
                                  << "  Path:     " << (opts.registryDir.empty() ? "<unspecified>" : opts.registryDir) << "\n"
                                  << "  Packages: " << pkgs.size() << "\n";
                    }
                    return 0;
                }
                if (sub == "search") {
                    std::vector<muz::RegistryPackageMeta> results;
                    if (!muz::registrySearch(query, opts, results, err)) {
                        std::cerr << "Error: " << err << "\n";
                        return 1;
                    }
                    if (format == "json") {
                        std::ostringstream oss;
                        oss << "{\"ok\":true,\"protocolVersion\":" << muz::MUZ_REGISTRY_PROTOCOL_VERSION << ",\"results\":[";
                        for (std::size_t i = 0; i < results.size(); ++i) {
                            if (i > 0) oss << ",";
                            oss << "{\"name\":\"" << jsonEscape(results[i].name)
                                << "\",\"version\":\"" << jsonEscape(results[i].version)
                                << "\",\"description\":\"" << jsonEscape(results[i].description)
                                << "\",\"integrity\":\"" << jsonEscape(results[i].integrity) << "\"}";
                        }
                        oss << "]}";
                        std::cout << oss.str() << "\n";
                    } else {
                        for (const auto& r : results) {
                            std::cout << r.name << " " << r.version;
                            if (!r.description.empty()) std::cout << " - " << r.description;
                            std::cout << "\n";
                        }
                    }
                    return 0;
                }
                std::cerr << "Error: Unknown 'muz registry' subcommand '" << sub << "'. Expected info, search, serve, or pass --url <http://...>.\n";
                return 1;
            }
            if (cmd == "native") {
                std::string sub = (argc >= 3 && argv[2][0] != '-') ? argv[2] : "info";
                std::string format = "text";
                std::string libPath;
                for (int i = 3; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if (libPath.empty() && !a.empty() && a[0] != '-') libPath = a;
                    else { std::cerr << "Error: Unknown 'muz native' option '" << a << "'.\n"; return 1; }
                }
                auto host = muz::detectHostPlatform();
                std::string defaultShared = "build/" + host.sharedLibPrefix + "muz" + host.sharedLibSuffix;
                std::string defaultStatic = "build/" + host.staticLibPrefix + "muz_core" + host.staticLibSuffix;
                if (sub == "info") {
                    std::error_code ec;
                    bool hasShared = std::filesystem::exists(defaultShared, ec);
                    bool hasStatic = std::filesystem::exists(defaultStatic, ec);
                    auto vers = muz::getSystemVersionInfo();
                    if (format == "json") {
                        std::cout << "{\"ok\":true,\"cApiVersion\":\"" << jsonEscape(vers.cApiVersion)
                                  << "\",\"ffiVersion\":" << vers.ffiInterfaceVersion
                                  << ",\"sharedLibrary\":\"" << jsonEscape(defaultShared)
                                  << "\",\"sharedLibraryExists\":" << (hasShared ? "true" : "false")
                                  << ",\"staticLibrary\":\"" << jsonEscape(defaultStatic)
                                  << "\",\"staticLibraryExists\":" << (hasStatic ? "true" : "false")
                                  << ",\"header\":\"include/muz/muz_c_api.h\""
                                  << ",\"dynamicLoadingSupported\":" << (muz::DynamicLibrary::isSupportedOnHost() ? "true" : "false")
                                  << "}\n";
                    } else {
                        std::cout << "MUZ Native Interoperability (C API v" << vers.cApiVersion
                                  << ", FFI ABI v" << vers.ffiInterfaceVersion << ")\n"
                                  << "  Header:         include/muz/muz_c_api.h\n"
                                  << "  Shared library: " << defaultShared << " [" << (hasShared ? "present" : "missing") << "]\n"
                                  << "  Static library: " << defaultStatic << " [" << (hasStatic ? "present" : "missing") << "]\n"
                                  << "  dlopen/LoadLib: " << (muz::DynamicLibrary::isSupportedOnHost() ? "supported" : "unsupported") << "\n";
                    }
                    return 0;
                }
                if (sub == "inspect") {
                    std::string target = libPath.empty() ? defaultShared : libPath;
                    auto insp = muz::inspectNativeLibrary(target);
                    if (format == "json") {
                        std::cout << muz::nativeLibraryInspectionToJson(insp) << "\n";
                    } else if (insp.ok) {
                        std::cout << "Native library: " << insp.canonicalPath << "\n"
                                  << "  Size:            " << insp.sizeBytes << " bytes\n"
                                  << "  SHA-256:         " << insp.sha256 << "\n"
                                  << "  MUZ C API:       " << (insp.hasMuzCApi ? "yes" : "no") << "\n"
                                  << "  FFI plugin init: " << (insp.hasFfiPluginInit ? "yes" : "no") << "\n";
                    } else {
                        std::cerr << "Error: " << insp.error << "\n";
                    }
                    return insp.ok ? 0 : 1;
                }
                                if (sub == "build") {
#if defined(__wasi__)
                    const std::string error =
                        "Error: 'muz native build' is unavailable on WASI.";

                    if (format == "json") {
                        std::cout << "{\"ok\":false,\"error\":\""
                                  << jsonEscape(error) << "\"}\n";
                    } else {
                        std::cerr << error << "\n";
                    }
                    return 1;
#else
                    const char* buildCmd =
                        (format == "json")
                            ? "make -s -j4 native >/dev/null 2>&1"
                            : "make -j4 native";

                    int rc = std::system(buildCmd);

                    if (rc != 0) {
                        if (format == "json") {
                            std::cout << "{\"ok\":false,\"error\":\"Failed to build native libraries via 'make -j4 native'.\"}\n";
                        } else {
                            std::cerr << "Error: Failed to build native libraries via 'make -j4 native'.\n";
                        }
                        return 1;
                    }

                    if (format == "json") {
                        std::cout << "{\"ok\":true,\"sharedLibrary\":\""
                                  << jsonEscape(defaultShared)
                                  << "\",\"staticLibrary\":\""
                                  << jsonEscape(defaultStatic) << "\"}\n";
                    }
                    return 0;
#endif
                                }
                std::cerr << "Error: Unknown 'muz native' subcommand '" << sub << "'. Expected info, build, or inspect.\n";
                return 1;
            }
            if (cmd == "embed") {
                std::string sub = (argc >= 3) ? argv[2] : "example";
                std::string lang = "c";
                for (int i = 3; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--lang" && i + 1 < argc) lang = argv[++i];
                    else { std::cerr << "Error: Unknown 'muz embed' option '" << a << "'.\n"; return 1; }
                }
                if (sub != "example") {
                    std::cerr << "Error: Unknown 'muz embed' subcommand '" << sub << "'. Expected example.\n";
                    return 1;
                }
                if (lang != "c" && lang != "cpp") {
                    std::cerr << "Error: Unsupported embedding language '" << lang << "'. Expected 'c' or 'cpp'.\n";
                    return 1;
                }
                std::cout << muz::generateEmbeddingExample(lang);
                return 0;
            }
            if (cmd == "env") {
                std::string sub = (argc >= 3) ? argv[2] : "list";
                std::string projDir = ".";
                std::string format = "text";
                std::string envName;
                std::string profileStr = "development";
                std::string entryFile;
                std::vector<std::string> fsRoots;
                std::vector<std::string> modPaths;
                std::vector<std::string> allowKeys;
                std::size_t maxSteps = 0, maxMem = 0, maxDepth = 0, maxFile = 0;
                bool hasMaxSteps = false, hasMaxMem = false, hasMaxDepth = false, hasMaxFile = false;
                bool allowEnv = true, setAllowEnv = false;
                bool allowChdir = false, setAllowChdir = false;
                bool sandboxStrict = false, setSandboxStrict = false;
                for (int i = 3; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--dir" && i + 1 < argc) projDir = argv[++i];
                    else if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if (a == "--name" && i + 1 < argc) envName = argv[++i];
                    else if (a == "--profile" && i + 1 < argc) profileStr = argv[++i];
                    else if (a == "--entry" && i + 1 < argc) entryFile = argv[++i];
                    else if (a == "--fs-root" && i + 1 < argc) fsRoots.push_back(argv[++i]);
                    else if ((a == "--module-path" || a == "-I") && i + 1 < argc) modPaths.push_back(argv[++i]);
                    else if (a == "--allow-env-key" && i + 1 < argc) allowKeys.push_back(argv[++i]);
                    else if (a == "--max-steps" && i + 1 < argc) { hasMaxSteps = parseUnsignedSize(argv[++i], maxSteps); }
                    else if (a == "--max-memory" && i + 1 < argc) { hasMaxMem = parseUnsignedSize(argv[++i], maxMem); }
                    else if (a == "--max-call-depth" && i + 1 < argc) { hasMaxDepth = parseUnsignedSize(argv[++i], maxDepth); }
                    else if (a == "--max-file-bytes" && i + 1 < argc) { hasMaxFile = parseUnsignedSize(argv[++i], maxFile); }
                    else if (a == "--deny-env") { allowEnv = false; setAllowEnv = true; }
                    else if (a == "--allow-chdir") { allowChdir = true; setAllowChdir = true; }
                    else if (a == "--strict") { sandboxStrict = true; setSandboxStrict = true; }
                    else if (envName.empty() && a.rfind("-", 0) != 0) envName = a;
                }
                muz::EnvironmentStore store;
                std::string err;
                if (!muz::loadEnvironmentStore(projDir, store, err)) {
                    std::cerr << "Error: " << err << "\n";
                    return 1;
                }
                if (sub == "list") {
                    if (format == "json") {
                        std::cout << muz::environmentStoreToJson(store, projDir) << "\n";
                    } else {
                        std::cout << "Active environment: " << store.activeEnvironment << "\n";
                        for (const auto& e : store.environments) {
                            std::cout << (e.name == store.activeEnvironment ? "* " : "  ")
                                      << e.name << " (" << muz::executionProfileName(e.profile) << ")"
                                      << (e.isPreset ? " [preset]" : " [custom]")
                                      << " - maxMemory=" << e.maxMemoryBytes
                                      << ", maxSteps=" << e.maxSteps
                                      << ", maxCallDepth=" << e.maxCallDepth << "\n";
                        }
                    }
                    return 0;
                }
                if (sub == "inspect") {
                    std::string targetName = envName.empty() ? store.activeEnvironment : envName;
                    const auto* env = muz::findEnvironment(store, targetName);
                    if (!env) { std::cerr << "Error: Unknown environment '" << targetName << "'.\n"; return 1; }
                    auto perms = muz::inspectEffectivePermissions(*env, projDir);
                    auto diags = muz::validateEnvironment(*env, projDir);
                    if (format == "json") {
                        std::cout << "{\"permissions\":" << muz::effectivePermissionsToJson(perms)
                                  << ",\"diagnostics\":" << muz::environmentDiagnosticsToJson(diags) << "}\n";
                    } else {
                        std::cout << "Environment: " << perms.envName << " (" << perms.profile << ")\n"
                                  << "  Working dir:   " << perms.resolvedWorkingDir << "\n"
                                  << "  Env mode:      " << perms.envAccessMode << "\n"
                                  << "  Allow chdir:   " << (perms.allowChdir ? "true" : "false") << "\n"
                                  << "  Sandbox strict:" << (perms.sandboxStrict ? "true" : "false") << "\n"
                                  << "  Limits:        memory=" << perms.maxMemoryBytes
                                  << ", steps=" << perms.maxSteps
                                  << ", callDepth=" << perms.maxCallDepth
                                  << ", fileBytes=" << perms.maxFileBytes << "\n"
                                  << "  Diagnostics:   " << diags.size() << "\n";
                        for (const auto& d : diags) {
                            std::cout << "    [" << d.severity << "] " << d.field << ": " << d.message << "\n";
                        }
                    }
                    return 0;
                }
                if (sub == "create") {
                    if (envName.empty()) { std::cerr << "Error: 'muz env create' requires an environment name.\n"; return 1; }
                    muz::ExecutionProfileKind pk = muz::ExecutionProfileKind::Development;
                    if (!muz::parseExecutionProfileKind(profileStr, pk)) {
                        std::cerr << "Error: Unknown profile '" << profileStr << "'.\n";
                        return 1;
                    }
                    auto custom = muz::makePresetEnvironment(pk);
                    custom.name = envName;
                    custom.isPreset = false;
                    if (!entryFile.empty()) custom.entryFile = entryFile;
                    if (!fsRoots.empty()) custom.fsRoots = fsRoots;
                    if (!modPaths.empty()) custom.modulePaths = modPaths;
                    if (!allowKeys.empty()) custom.allowedEnvKeys = allowKeys;
                    if (hasMaxSteps) custom.maxSteps = maxSteps;
                    if (hasMaxMem) custom.maxMemoryBytes = maxMem;
                    if (hasMaxDepth) custom.maxCallDepth = maxDepth;
                    if (hasMaxFile) custom.maxFileBytes = maxFile;
                    if (setAllowEnv) custom.allowEnv = allowEnv;
                    if (setAllowChdir) custom.allowChdir = allowChdir;
                    if (setSandboxStrict) custom.sandboxStrict = sandboxStrict;
                    if (!muz::upsertEnvironment(store, custom, err) ||
                        !muz::saveEnvironmentStore(projDir, store, err)) {
                        std::cerr << "Error: " << err << "\n";
                        return 1;
                    }
                    std::cout << "Created environment '" << envName << "' (" << muz::executionProfileName(pk) << ").\n";
                    return 0;
                }
                if (sub == "select") {
                    if (envName.empty()) { std::cerr << "Error: 'muz env select' requires an environment name.\n"; return 1; }
                    if (!muz::selectActiveEnvironment(store, envName, err) ||
                        !muz::saveEnvironmentStore(projDir, store, err)) {
                        std::cerr << "Error: " << err << "\n";
                        return 1;
                    }
                    std::cout << "Active environment set to '" << envName << "'.\n";
                    return 0;
                }
                if (sub == "delete") {
                    if (envName.empty()) { std::cerr << "Error: 'muz env delete' requires an environment name.\n"; return 1; }
                    if (!muz::deleteEnvironment(store, envName, err) ||
                        !muz::saveEnvironmentStore(projDir, store, err)) {
                        std::cerr << "Error: " << err << "\n";
                        return 1;
                    }
                    std::cout << "Deleted environment '" << envName << "'.\n";
                    return 0;
                }
                if (sub == "run") {
                    std::string targetName = envName.empty() ? store.activeEnvironment : envName;
                    const auto* env = muz::findEnvironment(store, targetName);
                    if (!env) { std::cerr << "Error: Unknown environment '" << targetName << "'.\n"; return 1; }
                    muz::RuntimePolicy policy;
                    if (!muz::toRuntimePolicy(*env, projDir, policy, err)) {
                        std::cerr << "Error: " << err << "\n";
                        return 1;
                    }
                    std::string runFile = !entryFile.empty() ? entryFile : env->entryFile;
                    std::filesystem::path rp(runFile);
                    if (rp.is_relative()) rp = std::filesystem::path(projDir) / rp;
                    std::string src;
                    if (!readFile(rp.generic_string(), src, err)) {
                        std::cerr << "Error: " << err << "\n";
                        return 1;
                    }
                    muz::MuzEngine engine;
                    engine.setPolicy(policy);
                    muz::DiagnosticEngine diag;
                    int rc = engine.runFile(rp.generic_string(), diag, std::cout, std::cin,
                                            env->maxSteps, nullptr, env->maxCallDepth, env->maxMemoryBytes);
                    if (diag.hasErrors()) printDiagnostics(diag, rp.generic_string(), src, true);
                    return rc;
                }
                std::cerr << "Error: Unknown env subcommand '" << sub << "'. Expected list, inspect, create, select, delete, or run.\n";
                return 1;
            }
            if (cmd == "selfhost") {
                std::string sub = (argc >= 3) ? argv[2] : "info";
                std::string format = "text";
                std::string workDir = "build/selfhost";
                std::string inputPath;
                std::string outputPath;
                std::string stageName = "stage2";
                std::vector<std::string> modPaths = {"selfhost/muzc"};
                for (int i = 3; i < argc; ++i) {
                    std::string a = argv[i];
                    if (a == "--format" && i + 1 < argc) format = argv[++i];
                    else if (a == "--work-dir" && i + 1 < argc) workDir = argv[++i];
                    else if ((a == "--out" || a == "-o") && i + 1 < argc) outputPath = argv[++i];
                    else if (a == "--stage" && i + 1 < argc) stageName = argv[++i];
                    else if ((a == "--module-path" || a == "-I") && i + 1 < argc) modPaths.push_back(argv[++i]);
                    else if (inputPath.empty() && a.rfind("-", 0) != 0) inputPath = a;
                }
                muz::SelfhostBootstrapConfig cfg;
                cfg.workDir = workDir;
                cfg.entryFile = "selfhost/muzc/main.muz";
                cfg.modulePaths = {"selfhost/muzc"};

                if (sub == "info") {
                    std::vector<std::string> files;
                    std::size_t totalBytes = 0;
                    std::error_code ec;
                    if (std::filesystem::is_directory("selfhost/muzc", ec)) {
                        for (const auto& e : std::filesystem::directory_iterator("selfhost/muzc", ec)) {
                            if (e.is_regular_file(ec) && e.path().extension() == ".muz") {
                                files.push_back(e.path().generic_string());
                                totalBytes += static_cast<std::size_t>(e.file_size(ec));
                            }
                        }
                        std::sort(files.begin(), files.end());
                    }
                    bool s1 = std::filesystem::exists(std::filesystem::path(workDir) / "stage1.mbc", ec);
                    bool s2 = std::filesystem::exists(std::filesystem::path(workDir) / "stage2.mbc", ec);
                    bool s3 = std::filesystem::exists(std::filesystem::path(workDir) / "stage3.mbc", ec);
                    auto indepBcPath = (std::filesystem::path(workDir) / "stage2.mbc").generic_string();
                    if (!s2 && s1) indepBcPath = (std::filesystem::path(workDir) / "stage1.mbc").generic_string();
                    auto indep = muz::verifySelfhostIndependence("selfhost/muzc", (s2 || s1) ? indepBcPath : "");
                    if (format == "json") {
                        std::ostringstream oss;
                        oss << "{\"version\":\"" << muz::MUZ_VERSION << "\""
                            << ",\"entry\":\"" << cfg.entryFile << "\""
                            << ",\"moduleCount\":" << files.size()
                            << ",\"totalSourceBytes\":" << totalBytes
                            << ",\"stage1Exists\":" << (s1 ? "true" : "false")
                            << ",\"stage2Exists\":" << (s2 ? "true" : "false")
                            << ",\"stage3Exists\":" << (s3 ? "true" : "false")
                            << ",\"independence\":" << muz::selfhostIndependenceReportToJson(indep)
                            << ",\"modules\":[";
                        for (std::size_t i = 0; i < files.size(); ++i) {
                            if (i > 0) oss << ",";
                            oss << "\"" << files[i] << "\"";
                        }
                        oss << "]}";
                        std::cout << oss.str() << "\n";
                    } else {
                        std::cout << "MUZ Self-Hosted Compiler (muzc) v" << muz::MUZ_VERSION << "\n"
                                  << "  Entry:        " << cfg.entryFile << "\n"
                                  << "  Source files: " << files.size() << " (" << totalBytes << " bytes)\n"
                                  << "  Artifacts:    stage1=" << (s1 ? "present" : "missing")
                                  << ", stage2=" << (s2 ? "present" : "missing")
                                  << ", stage3=" << (s3 ? "present" : "missing") << "\n"
                                  << "  Independence: " << (indep.ok ? "VERIFIED (no C++ compiler delegation)" : "ISSUES FOUND");
                        if (indep.bytecodeChecked) {
                            std::cout << " [bytecode audited: " << indep.bytecodeFunctions << " fns, "
                                      << indep.bytecodeBuiltinsUsed.size() << " builtins]";
                        }
                        std::cout << "\n";
                        for (const auto& f : files) std::cout << "    - " << f << "\n";
                    }
                    return 0;
                }
                if (sub == "independence") {
                    std::error_code ec;
                    std::string s2Path = (std::filesystem::path(workDir) / "stage2.mbc").generic_string();
                    std::string s1Path = (std::filesystem::path(workDir) / "stage1.mbc").generic_string();
                    std::string indepBcPath;
                    if (std::filesystem::exists(s2Path, ec)) indepBcPath = s2Path;
                    else if (std::filesystem::exists(s1Path, ec)) indepBcPath = s1Path;
                    auto indep = muz::verifySelfhostIndependence("selfhost/muzc", indepBcPath);
                    if (format == "json") {
                        std::cout << muz::selfhostIndependenceReportToJson(indep) << "\n";
                    } else {
                        std::cout << "Independence check: " << (indep.ok ? "PASS" : "FAIL")
                                  << " (" << indep.filesScanned << " files scanned, "
                                  << indep.findings.size() << " findings)\n";
                        if (indep.bytecodeChecked) {
                            std::cout << "  Bytecode audit: " << indep.bytecodePath
                                      << " (" << indep.bytecodeFunctions << " functions, "
                                      << indep.bytecodeBuiltinsUsed.size() << " unique builtins)\n";
                            std::cout << "  Builtins used:";
                            for (std::size_t i = 0; i < indep.bytecodeBuiltinsUsed.size(); ++i) {
                                std::cout << (i == 0 ? " " : ", ") << indep.bytecodeBuiltinsUsed[i];
                            }
                            std::cout << "\n";
                        } else {
                            std::cout << "  Bytecode audit: skipped (no stage1/stage2 .mbc found in " << workDir << ")\n";
                        }
                        for (const auto& f : indep.findings) std::cout << "  - " << f << "\n";
                    }
                    return indep.ok ? 0 : 1;
                }
                if (sub == "build") {
                    std::error_code ec;
                    std::filesystem::create_directories(workDir, ec);
                    std::string stage1Path = (std::filesystem::path(workDir) / "stage1.mbc").generic_string();
                    muz::MuzEngine engine;
                    muz::RuntimePolicy pol = engine.policy();
                    pol.addModuleSearchPath("selfhost/muzc");
                    engine.setPolicy(pol);
                    muz::DiagnosticEngine diag;
                    auto art = engine.compileFile(cfg.entryFile, diag);
                    if (!art.ok || diag.hasErrors()) {
                        printDiagnostics(diag, cfg.entryFile, "", false);
                        return 2;
                    }
                    std::string serErr;
                    if (!muz::saveBytecodeFile(stage1Path, art.bytecode, serErr)) {
                        std::cerr << "Error: " << serErr << "\n";
                        return 1;
                    }
                    std::cout << "Built Stage 1 self-hosted compiler: " << stage1Path << "\n";
                    return 0;
                }
                if (sub == "bootstrap" || sub == "verify") {
                    auto rep = muz::runSelfhostBootstrap(cfg);
                    if (format == "json") {
                        std::cout << muz::selfhostBootstrapReportToJson(rep) << "\n";
                    } else {
                        std::cout << "MUZ Self-Hosting Bootstrap Report (v" << muz::MUZ_VERSION << ")\n";
                        auto printStage = [](const muz::SelfhostStageResult& s) {
                            std::cout << "  Stage " << s.stage << ": " << (s.ok ? "PASS" : "FAIL")
                                      << " | " << s.bytecodeBytes << " bytes"
                                      << " | " << s.durationMs << " ms"
                                      << " | sha256=" << (s.sha256.empty() ? "-" : s.sha256) << "\n";
                            if (!s.error.empty()) std::cout << "    error: " << s.error << "\n";
                        };
                        printStage(rep.stage1);
                        printStage(rep.stage2);
                        printStage(rep.stage3);
                        std::cout << "  Fixpoint (Stage 2 == Stage 3): " << (rep.fixpointReached ? "REACHED" : "MISMATCH") << "\n";
                        if (!rep.error.empty()) std::cout << "  Detail: " << rep.error << "\n";
                    }
                    return rep.ok ? 0 : 1;
                }
                if (sub == "test") {
                    std::string stagePath = (std::filesystem::path(workDir) / (stageName + ".mbc")).generic_string();
                    std::error_code ec;
                    if (!std::filesystem::exists(stagePath, ec)) {
                        auto boot = muz::runSelfhostBootstrap(cfg);
                        if (!boot.ok) {
                            if (format == "json") {
                                std::cout << muz::selfhostBootstrapReportToJson(boot) << "\n";
                            } else {
                                std::cerr << "Error: Bootstrap failed before differential tests: " << boot.error << "\n";
                            }
                            return 1;
                        }
                    }
                    auto diff = muz::runSelfhostDifferentialSuite(stagePath, workDir + "/diff");
                    if (format == "json") {
                        std::cout << muz::selfhostDiffReportToJson(diff) << "\n";
                    } else {
                        std::cout << "MUZ Differential Test Suite (" << diff.passed << "/" << diff.total << " passed)\n";
                        for (const auto& c : diff.cases) {
                            std::cout << "  [" << (c.ok ? "PASS" : "FAIL") << "] " << c.name << " (" << c.kind << ")";
                            if (!c.diffNote.empty()) std::cout << " - " << c.diffNote;
                            std::cout << "\n";
                        }
                    }
                    return diff.ok ? 0 : 1;
                }
                if (sub == "compile") {
                    if (inputPath.empty()) { std::cerr << "Error: 'muz selfhost compile' requires an input .muz file.\n"; return 1; }
                    if (outputPath.empty()) outputPath = inputPath + ".mbc";
                    std::string bcComp = (std::filesystem::path(workDir) / (stageName + ".mbc")).generic_string();
                    auto cr = muz::compileWithSelfhostBytecode(bcComp, inputPath, outputPath, modPaths);
                    if (format == "json") {
                        std::cout << muz::selfhostCompileResultToJson(cr) << "\n";
                    } else if (cr.ok) {
                        std::cout << "Compiled " << cr.inputPath << " -> " << cr.outputPath
                                  << " (" << cr.bytecodeBytes << " bytes, sha256=" << cr.sha256 << ")\n";
                    } else {
                        std::cerr << "Error: " << cr.error << "\n";
                    }
                    return cr.ok ? 0 : 2;
                }
                std::cerr << "Error: Unknown selfhost subcommand '" << sub << "'. Expected info, build, bootstrap, verify, test, or compile.\n";
                return 1;
            }
        }

        std::string command = "run";
        bool explicitCommand = false;
        bool dumpTokens = false;
        bool dumpAst = false;
        bool dumpBytecode = false;
        bool showSnippets = true;
        std::size_t maxSteps = 0;
        std::size_t maxCallDepth = 256;
        std::size_t maxMemoryBytes = 64ULL * 1024ULL * 1024ULL;
        std::string filename;
        muz::RuntimePolicy policy;
        policy.executableName = argv[0] ? std::string(argv[0]) : "muz";

        bool afterDoubleDash = false;
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            if (afterDoubleDash) {
                policy.scriptArgs.push_back(std::move(arg));
                continue;
            }
            if (arg == "--") {
                afterDoubleDash = true;
                continue;
            }
            if (arg == "--version" || arg == "-v") {
                std::cout << "MUZ " << muz::MUZ_VERSION << "\n";
                return 0;
            }
            if (arg == "--help" || arg == "-h") {
                printUsage(std::cout);
                return 0;
            }
            if (arg == "--tokens") {
                dumpTokens = true;
                continue;
            }
            if (arg == "--ast") {
                dumpAst = true;
                continue;
            }
            if (arg == "--bytecode") {
                dumpBytecode = true;
                continue;
            }
            if (arg == "--trace-modules") {
                policy.traceModules = true;
                continue;
            }
            if (arg == "--no-snippets") {
                showSnippets = false;
                continue;
            }
            if (arg == "--allow-chdir") {
                policy.allowChdir = true;
                continue;
            }
            if (arg == "--deny-env") {
                policy.allowEnv = false;
                continue;
            }
            if (arg == "--module-path" || arg == "-I") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: " << arg << " requires a directory path.\n";
                    return 1;
                }
                policy.addModuleSearchPath(argv[++i]);
                continue;
            }
            if (arg == "--fs-root") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: --fs-root requires a directory path.\n";
                    return 1;
                }
                policy.addFsRoot(argv[++i]);
                continue;
            }
            if (arg == "--max-steps") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: --max-steps requires a numeric argument.\n";
                    return 1;
                }
                if (!parseUnsignedSize(argv[++i], maxSteps)) {
                    std::cerr << "Error: Invalid --max-steps value (expected non-negative integer within range).\n";
                    return 1;
                }
                continue;
            }
            if (arg == "--max-call-depth") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: --max-call-depth requires a numeric argument.\n";
                    return 1;
                }
                if (!parseUnsignedSize(argv[++i], maxCallDepth)) {
                    std::cerr << "Error: Invalid --max-call-depth value (expected non-negative integer within range).\n";
                    return 1;
                }
                continue;
            }
            if (arg == "--max-memory") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: --max-memory requires a numeric argument.\n";
                    return 1;
                }
                if (!parseUnsignedSize(argv[++i], maxMemoryBytes)) {
                    std::cerr << "Error: Invalid --max-memory value (expected non-negative integer within range).\n";
                    return 1;
                }
                continue;
            }
            if (arg == "--max-file-bytes") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: --max-file-bytes requires a numeric argument.\n";
                    return 1;
                }
                if (!parseUnsignedSize(argv[++i], policy.maxFileBytes)) {
                    std::cerr << "Error: Invalid --max-file-bytes value (expected non-negative integer within range).\n";
                    return 1;
                }
                continue;
            }
            if (arg == "--max-json-depth") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: --max-json-depth requires a numeric argument.\n";
                    return 1;
                }
                if (!parseUnsignedSize(argv[++i], policy.maxJsonDepth)) {
                    std::cerr << "Error: Invalid --max-json-depth value (expected non-negative integer within range).\n";
                    return 1;
                }
                continue;
            }
            if (arg == "--max-json-bytes") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: --max-json-bytes requires a numeric argument.\n";
                    return 1;
                }
                if (!parseUnsignedSize(argv[++i], policy.maxJsonBytes)) {
                    std::cerr << "Error: Invalid --max-json-bytes value (expected non-negative integer within range).\n";
                    return 1;
                }
                continue;
            }
            if (arg == "--max-tasks") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: --max-tasks requires a numeric argument.\n";
                    return 1;
                }
                if (!parseUnsignedSize(argv[++i], policy.maxTasks)) {
                    std::cerr << "Error: Invalid --max-tasks value (expected non-negative integer within range).\n";
                    return 1;
                }
                continue;
            }
            if (arg == "--max-generator-depth") {
                if (i + 1 >= argc) {
                    std::cerr << "Error: --max-generator-depth requires a numeric argument.\n";
                    return 1;
                }
                if (!parseUnsignedSize(argv[++i], policy.maxGeneratorDepth)) {
                    std::cerr << "Error: Invalid --max-generator-depth value (expected non-negative integer within range).\n";
                    return 1;
                }
                continue;
            }
            if (!explicitCommand && filename.empty() && (arg == "run" || arg == "check")) {
                command = arg;
                explicitCommand = true;
                continue;
            }
            if (!arg.empty() && arg[0] == '-') {
                std::cerr << "Unknown option: " << arg << "\n";
                return 1;
            }
            if (!filename.empty()) {
                std::cerr << "Unexpected extra argument: " << arg << "\n";
                return 1;
            }
            filename = arg;
        }

        if (filename.empty()) {
            std::cerr << "Error: Expected a .muz source file.\n";
            printUsage(std::cerr);
            return 1;
        }

        std::string source;
        std::string ioError;
        if (!readFile(filename, source, ioError)) {
            std::cerr << "Error: " << ioError << "\n";
            return 1;
        }

        muz::MuzEngine engine;
        engine.setPolicy(policy);
        muz::DiagnosticEngine diagnostics;

        if (command == "check") {
            auto artifacts = dumpBytecode
                ? engine.compileFile(filename, diagnostics)
                : engine.checkFile(filename, diagnostics);

            if (dumpTokens) {
                for (const auto& tok : artifacts.tokens) {
                    std::cout << tok.toString() << "\n";
                }
            }
            if (dumpAst) {
                std::cout << artifacts.ast.dump();
            }
            if (dumpBytecode && artifacts.ok) {
                std::cout << artifacts.bytecode.disassemble();
            }
            if (diagnostics.hasErrors()) {
                printDiagnostics(diagnostics, filename, source, showSnippets);
                return 2;
            }
            std::cout << "OK: " << filename << "\n";
            return 0;
        }

        muz::CompilationArtifacts artifacts;
        int exitCode = engine.runFile(filename, diagnostics, std::cout, std::cin,
                                      maxSteps, &artifacts, maxCallDepth, maxMemoryBytes);

        if (dumpTokens) {
            std::cout << "--- TOKENS ---\n";
            for (const auto& tok : artifacts.tokens) {
                std::cout << tok.toString() << "\n";
            }
        }
        if (dumpAst) {
            std::cout << "--- AST ---\n" << artifacts.ast.dump();
        }
        if (dumpBytecode && exitCode != 2) {
            std::cout << "--- BYTECODE ---\n" << artifacts.bytecode.disassemble();
        }

        if (diagnostics.hasErrors()) {
            printDiagnostics(diagnostics, filename, source, showSnippets);
        }
        return exitCode;
    } catch (const std::bad_alloc&) {
        std::cerr << "Error: Out of memory (allocation failed).\n";
        return 3;
    }
}
