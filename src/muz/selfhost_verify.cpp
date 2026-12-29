#include "muz/selfhost_verify.hpp"

#include "muz/bytecode.hpp"
#include "muz/common.hpp"
#include "muz/engine.hpp"
#include "muz/runtime_env.hpp"
#include "muz/stdlib.hpp"
#include "muz/vm.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace muz {

namespace {

// Standard FIPS 180-4 SHA-256 over raw bytes
std::string sha256HexBytes(const std::uint8_t* data, std::size_t len) {
    static constexpr std::array<std::uint32_t, 64> K = {
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
        0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
        0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
        0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
        0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
        0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
    };
    auto rotr = [](std::uint32_t x, unsigned n) -> std::uint32_t {
        return (x >> n) | (x << (32 - n));
    };

    std::vector<std::uint8_t> buf(data, data + len);
    std::uint64_t bitLen = static_cast<std::uint64_t>(len) * 8ULL;
    buf.push_back(0x80U);
    while ((buf.size() % 64) != 56) buf.push_back(0x00U);
    for (int i = 7; i >= 0; --i) {
        buf.push_back(static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xFFU));
    }

    std::array<std::uint32_t, 8> h = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U
    };

    for (std::size_t chunk = 0; chunk < buf.size(); chunk += 64) {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            std::size_t j = chunk + i * 4;
            w[i] = (static_cast<std::uint32_t>(buf[j]) << 24) |
                   (static_cast<std::uint32_t>(buf[j + 1]) << 16) |
                   (static_cast<std::uint32_t>(buf[j + 2]) << 8) |
                   static_cast<std::uint32_t>(buf[j + 3]);
        }
        for (std::size_t i = 16; i < 64; ++i) {
            std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (std::size_t i = 0; i < 64; ++i) {
            std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            std::uint32_t ch = (e & f) ^ ((~e) & g);
            std::uint32_t temp1 = hh + S1 + ch + K[i] + w[i];
            std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            std::uint32_t temp2 = S0 + maj;
            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (std::uint32_t v : h) oss << std::setw(8) << v;
    return oss.str();
}

bool readFileBytes(const std::string& path, std::vector<std::uint8_t>& outBytes, std::string& outErr) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        outErr = "Could not open file '" + path + "'.";
        return false;
    }
    ifs.seekg(0, std::ios::end);
    auto sz = ifs.tellg();
    ifs.seekg(0, std::ios::beg);
    if (sz < 0) {
        outErr = "Could not determine size of '" + path + "'.";
        return false;
    }
    outBytes.resize(static_cast<std::size_t>(sz));
    if (sz > 0) {
        ifs.read(reinterpret_cast<char*>(outBytes.data()), sz);
    }
    if (ifs.bad()) {
        outErr = "Read failure on '" + path + "'.";
        return false;
    }
    return true;
}

std::string jsonEscape(const std::string& s) {
    std::ostringstream oss;
    oss << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b"; break;
            case '\f': oss << "\\f"; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char* hex = "0123456789abcdef";
                    oss << "\\u00" << hex[(c >> 4) & 0xF] << hex[c & 0xF];
                } else {
                    oss << static_cast<char>(c);
                }
                break;
        }
    }
    oss << '"';
    return oss.str();
}

double elapsedMs(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

std::string collectDiagnosticsText(const DiagnosticEngine& diag) {
    std::ostringstream oss;
    for (const auto& d : diag.diagnostics()) {
        oss << d.format() << "\n";
    }
    return oss.str();
}

} // namespace

SelfhostCompileResult compileWithSelfhostBytecode(const std::string& compilerBytecodePath,
                                                  const std::string& inputMuzPath,
                                                  const std::string& outputBytecodePath,
                                                  const std::vector<std::string>& modulePaths,
                                                  const std::vector<std::string>& extraArgs,
                                                  std::size_t maxMemoryBytes) {
    SelfhostCompileResult res;
    res.inputPath = inputMuzPath;
    res.outputPath = outputBytecodePath;
    auto t0 = std::chrono::steady_clock::now();

    BytecodeProgram compilerProg;
    std::string loadErr;
    if (!loadBytecodeFile(compilerBytecodePath, StdLib::builtins().size(), compilerProg, loadErr)) {
        res.durationMs = elapsedMs(t0);
        res.error = "Invalid selfhost compiler bytecode '" + compilerBytecodePath + "': " + loadErr;
        return res;
    }

    std::error_code ec;
    fs::path outParent = fs::path(outputBytecodePath).parent_path();
    if (!outParent.empty()) fs::create_directories(outParent, ec);

    RuntimePolicy policy;
    policy.executableName = "muzc";
    policy.allowEnv = true;
    policy.allowChdir = false;
    policy.maxFileBytes = 64ULL * 1024ULL * 1024ULL;
    policy.addFsRoot(fs::current_path(ec).generic_string());
    if (!outParent.empty()) policy.addFsRoot(outParent.generic_string());
    policy.addFsRoot(fs::path(inputMuzPath).parent_path().empty()
                         ? "."
                         : fs::path(inputMuzPath).parent_path().generic_string());
    for (const auto& mp : modulePaths) {
        policy.addModuleSearchPath(mp);
        policy.addFsRoot(mp);
    }

    policy.scriptArgs.push_back(inputMuzPath);
    for (const auto& mp : modulePaths) {
        policy.scriptArgs.push_back("-I");
        policy.scriptArgs.push_back(mp);
    }
    if (!outputBytecodePath.empty()) {
        policy.scriptArgs.push_back("-o");
        policy.scriptArgs.push_back(outputBytecodePath);
    }
    for (const auto& ea : extraArgs) {
        policy.scriptArgs.push_back(ea);
    }

    DiagnosticEngine diag;
    std::ostringstream vmOut;
    std::istringstream vmIn("");
    VirtualMachine vm(diag, vmOut, vmIn);
    vm.setPolicy(policy);
    vm.setMaxSteps(0);
    vm.setMaxCallDepth(512);
    vm.setMaxMemoryBytes(maxMemoryBytes);

    bool ok = vm.execute(compilerProg);
    res.compilerStdout = vmOut.str();
    res.compilerStderr = collectDiagnosticsText(diag);
    res.durationMs = elapsedMs(t0);

    int exitCode = vm.exitRequested() ? vm.exitCode() : (ok && !diag.hasErrors() ? 0 : 1);
    if (!ok || diag.hasErrors() || exitCode != 0) {
        res.error = !res.compilerStderr.empty()
                        ? res.compilerStderr
                        : (!res.compilerStdout.empty() ? res.compilerStdout
                                                       : ("Self-hosted compiler exited with code " + std::to_string(exitCode)));
        return res;
    }

    if (!outputBytecodePath.empty()) {
        std::vector<std::uint8_t> outBytes;
        std::string readErr;
        if (!readFileBytes(outputBytecodePath, outBytes, readErr)) {
            res.error = "Self-hosted compiler succeeded but did not emit '" + outputBytecodePath + "': " + readErr;
            return res;
        }
        BytecodeProgram verified;
        std::string verErr;
        if (!deserializeBytecode(outBytes, StdLib::builtins().size(), verified, verErr)) {
            res.error = "Self-hosted compiler emitted invalid .mbc bytecode: " + verErr;
            return res;
        }
        res.bytecodeBytes = outBytes.size();
        res.sha256 = sha256HexBytes(outBytes.data(), outBytes.size());
    }
    res.ok = true;
    return res;
}

SelfhostBootstrapReport runSelfhostBootstrap(const SelfhostBootstrapConfig& config) {
    SelfhostBootstrapReport report;
    report.stage1.stage = 1;
    report.stage2.stage = 2;
    report.stage3.stage = 3;

    std::error_code ec;
    fs::create_directories(config.workDir, ec);
    if (ec) {
        report.error = "Failed to create bootstrap work directory '" + config.workDir + "': " + ec.message();
        return report;
    }

    std::string stage1Path = (fs::path(config.workDir) / "stage1.mbc").generic_string();
    std::string stage2Path = (fs::path(config.workDir) / "stage2.mbc").generic_string();
    std::string stage3Path = (fs::path(config.workDir) / "stage3.mbc").generic_string();
    report.stage1.outputPath = stage1Path;
    report.stage2.outputPath = stage2Path;
    report.stage3.outputPath = stage3Path;

    // Stage 0 -> Stage 1: C++ compiler builds selfhost/muzc/main.muz -> stage1.mbc
    {
        auto t0 = std::chrono::steady_clock::now();
        MuzEngine engine;
        RuntimePolicy policy = engine.policy();
        for (const auto& mp : config.modulePaths) policy.addModuleSearchPath(mp);
        engine.setPolicy(policy);

        DiagnosticEngine diag;
        auto art = engine.compileFile(config.entryFile, diag);
        if (!art.ok || diag.hasErrors()) {
            report.stage1.durationMs = elapsedMs(t0);
            report.stage1.error = collectDiagnosticsText(diag);
            if (report.stage1.error.empty()) report.stage1.error = "C++ Stage 0 compilation failed.";
            report.error = "Stage 0 compilation failed: " + report.stage1.error;
            return report;
        }
        std::vector<std::uint8_t> bytes;
        std::string serErr;
        if (!serializeBytecode(art.bytecode, bytes, serErr)) {
            report.stage1.durationMs = elapsedMs(t0);
            report.stage1.error = serErr;
            report.error = "Stage 1 serialization failed: " + serErr;
            return report;
        }
        std::string saveErr;
        if (!saveBytecodeFile(stage1Path, art.bytecode, saveErr)) {
            report.stage1.durationMs = elapsedMs(t0);
            report.stage1.error = saveErr;
            report.error = saveErr;
            return report;
        }
        report.stage1.ok = true;
        report.stage1.bytecodeBytes = bytes.size();
        report.stage1.sha256 = sha256HexBytes(bytes.data(), bytes.size());
        report.stage1.durationMs = elapsedMs(t0);
    }

    // Stage 1 -> Stage 2: VM executes stage1.mbc (pure MUZ, zero C++ compiler calls) to compile selfhost/muzc/main.muz -> stage2.mbc
    {
        auto c2 = compileWithSelfhostBytecode(stage1Path, config.entryFile, stage2Path,
                                              config.modulePaths, {}, config.maxMemoryBytes);
        report.stage2.durationMs = c2.durationMs;
        report.stage2.bytecodeBytes = c2.bytecodeBytes;
        report.stage2.sha256 = c2.sha256;
        report.stage2.ok = c2.ok;
        report.stage2.error = c2.error;
        if (!c2.ok) {
            report.error = "Stage 1 -> Stage 2 self-compilation failed: " + c2.error;
            return report;
        }
    }

    // Stage 2 -> Stage 3: VM executes stage2.mbc to compile selfhost/muzc/main.muz -> stage3.mbc
    {
        auto c3 = compileWithSelfhostBytecode(stage2Path, config.entryFile, stage3Path,
                                              config.modulePaths, {}, config.maxMemoryBytes);
        report.stage3.durationMs = c3.durationMs;
        report.stage3.bytecodeBytes = c3.bytecodeBytes;
        report.stage3.sha256 = c3.sha256;
        report.stage3.ok = c3.ok;
        report.stage3.error = c3.error;
        if (!c3.ok) {
            report.error = "Stage 2 -> Stage 3 bootstrap failed: " + c3.error;
            return report;
        }
    }

    report.fixpointReached = (report.stage2.sha256 == report.stage3.sha256 && !report.stage2.sha256.empty());
    report.ok = report.stage1.ok && report.stage2.ok && report.stage3.ok && report.fixpointReached;
    if (!report.fixpointReached) {
        report.error = "Fixpoint mismatch: stage2 (" + report.stage2.sha256 + ") != stage3 (" + report.stage3.sha256 + ").";
    }
    return report;
}

SelfhostIndependenceReport verifySelfhostIndependence(const std::string& selfhostDir,
                                                      const std::string& bytecodePath) {
    SelfhostIndependenceReport rep;
    rep.allowedNativeDeps = {
        "MUZ bytecode VM (executes compiled MUZBC001 bytecode)",
        "std/fs (read_text, write_bytes, exists, resolve)",
        "std/env (args, exit)",
        "global builtins (len, push, pop, slice, floor, to_int, to_str, type, has, keys, contains, print, ...)"
    };
    std::error_code ec;
    if (!fs::exists(selfhostDir, ec) || !fs::is_directory(selfhostDir, ec)) {
        rep.findings.push_back("Selfhost directory missing: " + selfhostDir);
        return rep;
    }
    const std::vector<std::string> forbidden = {
        "std/process",
        "process.run",
        "process.exec",
        "process.spawn",
        "os.exec",
        "os.system",
        "build/muz",
        "compileFile",
        "BytecodeCompiler",
        "MuzEngine",
        "popen("
    };
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(selfhostDir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".muz") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    for (const auto& fp : files) {
        std::ifstream ifs(fp);
        if (!ifs) continue;
        ++rep.filesScanned;
        std::string line;
        std::size_t lineNo = 0;
        while (std::getline(ifs, line)) {
            ++lineNo;
            for (const auto& pat : forbidden) {
                if (line.find(pat) != std::string::npos) {
                    rep.findings.push_back(fp.generic_string() + ":" + std::to_string(lineNo) +
                                           ": forbidden delegation pattern '" + pat + "'");
                }
            }
        }
    }

    // Bytecode-level independence audit: walk every instruction in compiled compiler bytecode
    // and record the exact native builtins actually invoked via OP_LOAD_BUILTIN.
    if (!bytecodePath.empty() && fs::exists(bytecodePath, ec)) {
        rep.bytecodePath = bytecodePath;
        const auto& builtins = StdLib::builtins();
        BytecodeProgram prog;
        std::string loadErr;
        if (!loadBytecodeFile(bytecodePath, builtins.size(), prog, loadErr)) {
            rep.findings.push_back("Failed to verify selfhost bytecode '" + bytecodePath + "': " + loadErr);
        } else {
            rep.bytecodeChecked = true;
            rep.bytecodeFunctions = prog.functions.size();
            std::set<std::string> usedBuiltins;
            for (const auto& fn : prog.functions) {
                const auto& chunk = fn.chunk;
                std::size_t offset = 0;
                const std::size_t codeSize = chunk.code.size();
                while (offset < codeSize) {
                    std::uint8_t rawOp = chunk.code[offset++];
                    if (!isValidOpCode(rawOp)) break;
                    OpCode op = static_cast<OpCode>(rawOp);
                    switch (op) {
                        case OpCode::LoadBuiltin: {
                            std::uint32_t idx = 0;
                            if (chunk.readU32Checked(offset, idx) && idx < builtins.size()) {
                                const std::string& bname = builtins[idx].name;
                                usedBuiltins.insert(bname);
                                if (bname.rfind("std/process", 0) == 0 ||
                                    bname.find("exec") != std::string::npos ||
                                    bname.find("spawn") != std::string::npos ||
                                    bname.find("system") != std::string::npos) {
                                    rep.findings.push_back("Bytecode function '" + fn.name +
                                                           "' references forbidden native builtin '" + bname + "'");
                                }
                            }
                            offset += 4;
                            break;
                        }
                        case OpCode::PushConst:
                        case OpCode::LoadField:
                        case OpCode::StoreField:
                        case OpCode::MatchDictHasKey:
                        case OpCode::LoadLocal:
                        case OpCode::StoreLocal:
                        case OpCode::LoadGlobal:
                        case OpCode::StoreGlobal:
                        case OpCode::LoadUpvalue:
                        case OpCode::StoreUpvalue:
                        case OpCode::CloseUpvalues:
                        case OpCode::BuildArray:
                        case OpCode::BuildTuple:
                        case OpCode::BuildDict:
                        case OpCode::Call:
                        case OpCode::UnpackTuple:
                        case OpCode::UnpackArray:
                        case OpCode::MatchTupleLen:
                        case OpCode::MatchArrayLen:
                        case OpCode::TupleGet:
                        case OpCode::BuildStruct:
                        case OpCode::UnpackCheckStruct:
                        case OpCode::MatchStruct:
                        case OpCode::CheckType:
                        case OpCode::IsType:
                        case OpCode::CastType:
                        case OpCode::MakeEnum:
                        case OpCode::MatchEnum:
                        case OpCode::Jump:
                        case OpCode::JumpIfFalse:
                        case OpCode::JumpIfTrue:
                        case OpCode::JumpIfNull:
                        case OpCode::JumpIfNotNull:
                            offset += (op == OpCode::MakeEnum || op == OpCode::MatchEnum) ? 8 : 4;
                            break;
                        case OpCode::JumpIfNotUnset:
                        case OpCode::PushTry:
                            offset += 8;
                            break;
                        case OpCode::IterStep:
                            offset += 16;
                            break;
                        case OpCode::Closure: {
                            std::uint32_t targetFnIdx = 0;
                            std::uint32_t upCount = 0;
                            if (chunk.readU32Checked(offset, targetFnIdx) &&
                                chunk.readU32Checked(offset + 4, upCount)) {
                                offset += 8 + static_cast<std::size_t>(upCount) * 5;
                            } else {
                                offset = codeSize;
                            }
                            break;
                        }
                        default:
                            break;
                    }
                }
            }
            for (const auto& b : usedBuiltins) {
                rep.bytecodeBuiltinsUsed.push_back(b);
            }
        }
    }

    rep.ok = (rep.filesScanned > 0 && rep.findings.empty());
    return rep;
}

SelfhostDiffReport runSelfhostDifferentialSuite(const std::string& stage2BytecodePath,
                                                const std::string& tempDir) {
    SelfhostDiffReport report;
    std::error_code ec;
    fs::create_directories(tempDir, ec);

    struct ExtraFile {
        std::string relPath;
        std::string content;
    };
    struct DiffCase {
        std::string name;
        std::string kind;
        std::string source;
        std::vector<ExtraFile> extraFiles;
        DiffCase(std::string n, std::string k, std::string s, std::vector<ExtraFile> e = {})
            : name(std::move(n)), kind(std::move(k)), source(std::move(s)), extraFiles(std::move(e)) {}
    };

    const std::vector<DiffCase> corpus = {
        {"arith_control", "compile-run", R"(
let total = 0
for i in range(1, 6) {
    if i % 2 == 0 {
        total = total + i * 10
    } else {
        total = total + i
    }
}
say(total)
)"},
        {"variables_constants", "compile-run", R"(
const BASE = 100
let x = 25
x = x + BASE
say(x)
say(type(x))
)"},
        {"strings_unicode", "compile-run", R"(
let s = "hello " + "world"
say(len(s))
say(slice(s, 0, 5))
let u = "café"
say(len(u))
)"},
        {"arrays_ops", "compile-run", R"(
let a = [10, 20, 30]
push(a, 40)
say(len(a))
say(a[0] + a[3])
let last = pop(a)
say(last)
say(len(a))
)"},
        {"dicts_ops", "compile-run", R"(
let d = {"x": 1, "y": 2}
d["z"] = 3
say(has(d, "y"))
say(d["x"] + d["y"] + d["z"])
say(len(keys(d)))
)"},
        {"functions_nested", "compile-run", R"(
fn outer(a) {
    fn inner(b) {
        return a * b + 1
    }
    return inner(3) + inner(4)
}
say(outer(5))
)"},
        {"closures_upvalues", "compile-run", R"(
fn make_counter(start) {
    let n = start
    return fn(step) {
        n = n + step
        return n
    }
}
let c = make_counter(10)
say(c(1))
say(c(4))
say(c(5))
)"},
        {"recursion_fib", "compile-run", R"(
fn fib(n) {
    if n <= 1 { return n }
    return fib(n - 1) + fib(n - 2)
}
say(fib(10))
)"},
        {"loops_break_continue", "compile-run", R"(
let s = 0
let i = 0
while i < 10 {
    i = i + 1
    if i % 2 == 0 { continue }
    if i > 7 { break }
    s = s + i
}
say(s)
)"},
        {"short_circuit_logic", "compile-run", R"(
let hits = 0
fn bump() {
    hits = hits + 1
    return true
}
let a = false && bump()
let b = true || bump()
say(a)
say(b)
say(hits)
)"},
        {"null_coalesce_optchain", "compile-run", R"(
let a = null
let b = a ?? "fallback"
let c = {"name": "muz"}
say(b)
say(c?.name ?? "none")
say(a?.name ?? "missing")
)"},
        {"collections_hof", "compile-run", R"(
let arr = [1, 2, 3, 4, 5]
let doubled = map(arr, fn(x) { return x * 2 })
let evens = filter(doubled, fn(x) { return x > 4 })
let sum = reduce(evens, fn(acc, x) { return acc + x }, 0)
let d = {"a": 1, "b": sum}
say(d["b"])
say(len(evens))
)"},
        {"exceptions_try_catch", "compile-run", R"(
fn risky(x) {
    if x < 0 { throw "neg" }
    return x * 3
}
try {
    say(risky(4))
    say(risky(-1))
} catch e {
    say("caught:" + to_str(e))
}
)"},
        {"exceptions_nested_rethrow", "compile-run", R"(
let log = ""
try {
    try {
        log = log + "inner;"
        throw "boom"
    } catch e {
        log = log + "rethrow:" + to_str(e) + ";"
        throw e
    }
} catch outer {
    log = log + "outer:" + to_str(outer)
}
say(log)
)"},
        {"structs_enums_match", "compile-run", R"(
struct Point { x: int, y: int }
enum Color { Red, Green, Blue }
let p = Point { x: 3, y: 4 }
let c = Color.Green
say(p.x + p.y)
match c {
    Color.Red => { say("r") },
    Color.Green => { say("g") },
    _ => { say("other") }
}
)"},
        {"struct_methods", "compile-run", R"(
struct Counter {
    val: int
    fn inc(self, n: int) -> int {
        self.val = self.val + n
        return self.val
    }
}
let ct = Counter { val: 10 }
say(ct.inc(5))
say(ct.val)
)"},
        {"interfaces_conformance", "compile-run", R"(
interface Greetable {
    fn greet(self) -> string
}
struct Person : Greetable {
    name: string
    fn greet(self) -> string {
        return "hi " + self.name
    }
}
let p = Person { name: "Ada" }
say(p.greet())
)"},
        {"pattern_match_guards", "compile-run", R"(
fn classify(n) {
    match n {
        0 => { return "zero" },
        x if x > 0 => { return "pos" },
        _ => { return "neg" }
    }
}
say(classify(0))
say(classify(7))
say(classify(-3))
)"},
        {"destructuring_bindings", "compile-run", R"(
let [a, b, c] = [10, 20, 30]
let {"x": dx, "y": dy} = {"x": 4, "y": 5}
say(a + b + c)
say(dx * dy)
)"},
        {"default_params", "compile-run", R"(
fn greet(name, prefix = "Hello") {
    return prefix + ", " + name
}
say(greet("MUZ"))
say(greet("MUZ", "Hi"))
)"},
        {"variadic_params", "compile-run", R"(
fn sum_all(first, ...rest) {
    let total = first
    for v in rest {
        total = total + v
    }
    return total
}
say(sum_all(1, 2, 3, 4))
say(sum_all(9))
)"},
        {"generators_iterators", "compile-run", R"(
import "std/iter"
fn count_up(n) {
    let i = 1
    while i <= n {
        yield i
        i = i + 1
    }
}
let vals = iter.collect(count_up(4))
say(len(vals))
say(vals[0] + vals[3])
)"},
        {"async_await_basic", "compile-run", R"(
async fn compute(x) {
    return x * x + 1
}
let t = compute(6)
say(await t)
)"},
        {"std_modules_math_str_json", "compile-run", R"(
import "std/math"
import "std/str"
import "std/json"
say(math.abs(-42))
say(str.upper("muz"))
let parsed = json.parse("{\"k\":123}")
say(parsed["k"])
)"},
        {"std_modules_alias_selective", "compile-run", R"(
import "std/math" as m
import { upper as up, pad_left } from "std/str"
say(m.sqrt(16))
say(up(pad_left("muz", 5, "-")))
)"},
        {"type_annotations_check", "compile-run", R"(
fn add(a: int, b: int) -> int {
    return a + b
}
let opt: int? = null
say(add(19, 23))
say(opt == null)
)"},
        {"range_iteration", "compile-run", R"(
let r = 1..5
let total = 0
for n in r {
    total = total + n
}
say(total)
)"},
        {"compile_error_undef", "compile-reject", R"(
say(definitely_undefined_symbol_xyz)
)"},
        {"compile_error_syntax", "compile-reject", R"(
let x = (1 + 2
say(x)
)"},
        {"runtime_error_divzero", "runtime-error", R"(
let x = 10 / 0
say(x)
)"},
        {"closures_three_level_upvalues", "compile-run", R"(
fn make_outer(a) {
    let x = a
    return fn(b) {
        let y = b
        return fn(c) {
            x = x + c
            y = y + c
            return x * 100 + y
        }
    }
}
let mid = make_outer(1)
let leaf = mid(2)
say(leaf(3))
say(leaf(4))
)"},
        {"nested_control_flow_loops", "compile-run", R"(
let acc = 0
let i = 0
while i < 5 {
    i = i + 1
    for j in range(1, 5) {
        if j == 2 { continue }
        if i + j > 7 { break }
        if (i * j) % 2 == 0 {
            acc = acc + i * j
        } else if j == 3 {
            acc = acc + 10
        } else {
            acc = acc + 1
        }
    }
}
say(acc)
)"},
        {"exception_propagation_frames", "compile-run", R"(
fn f3(n) {
    if n == 0 { throw "zero_err" }
    return 100 / n
}
fn f2(n) {
    try {
        return f3(n)
    } catch e {
        throw "f2:" + to_str(e)
    }
}
fn f1(n) {
    return f2(n) + 1
}
try {
    say(f1(4))
    say(f1(0))
} catch e {
    say(e)
}
)"},
        {"enum_equality_dict_keys", "compile-run", R"(
enum Mode { Fast, Safe, Debug }
let m1 = Mode.Fast
let m2 = Mode.Safe
let scores = {}
scores[m1] = 10
scores[m2] = 20
say(m1 == Mode.Fast)
say(m1 != m2)
say(scores[Mode.Fast] + scores[Mode.Safe])
)"},
        {"optional_narrowing_is_as", "compile-run", R"(
fn describe(v: int?) -> string {
    if v != null {
        let n = v as int
        return "int:" + to_str(n * 2)
    }
    return "empty"
}
let raw: any = 42
say(raw is int)
say(raw is string)
say(describe(7))
say(describe(null))
)"},
        {"std_collections_json_roundtrip", "compile-run", R"(
import "std/json"
import "std/collections" as col
let items = [3, 1, 2, 1, 3]
let uniq = col.unique(items)
let sorted = col.sort(uniq)
let encoded = json.stringify({"vals": sorted, "ok": true})
let decoded = json.parse(encoded)
say(len(decoded["vals"]))
say(decoded["vals"][0])
say(decoded["vals"][2])
say(decoded["ok"])
)"},
        {"default_and_variadic_combined", "compile-run", R"(
fn fmt(prefix, sep = "-", ...parts) {
    return prefix + ":" + join(parts, sep)
}
say(fmt("nums", ",", "1", "2", "3"))
say(fmt("only"))
)"},
        {"generator_take_dicts", "compile-run", R"(
import "std/iter"
fn pairs() {
    let i = 1
    while i <= 5 {
        yield {"k": i, "v": i * i}
        i = i + 1
    }
}
let taken = iter.take(pairs(), 3)
say(len(taken))
say(taken[2]["v"])
)"},
        {"multi_module_imports", "compile-run", R"(
import "./helper" as h
import { add_bias } from "./helper"
h.bump(3)
h.bump(4)
say(h.total())
say(add_bias(10))
)", {{"helper.muz", R"(
let state = 0
export fn bump(n) {
    state = state + n
}
export fn total() {
    return state
}
export fn add_bias(x) {
    return x + state
}
)"}}},
        {"compile_error_circular_deps", "compile-reject", R"(
import "./circ_b" as b
export fn fa() { return b.fb() }
)", {{"circ_b.muz", R"(
import "./compile_error_circular_deps" as a
export fn fb() { return a.fa() }
)"}}},
        {"compile_error_const_reassign", "compile-reject", R"(
const LIMIT = 5
LIMIT = 10
say(LIMIT)
)"},
        {"compile_error_type_mismatch", "compile-reject", R"(
let n: int = "not_an_int"
say(n)
)"}
    };

    for (const auto& tc : corpus) {
        SelfhostDiffCaseResult cr;
        cr.name = tc.name;
        cr.kind = tc.kind;
        std::string caseDir = (fs::path(tempDir) / tc.name).generic_string();
        fs::remove_all(caseDir, ec);
        fs::create_directories(caseDir, ec);
        std::string srcPath = (fs::path(caseDir) / (tc.name + ".muz")).generic_string();
        std::string bcPath = (fs::path(caseDir) / (tc.name + ".mbc")).generic_string();
        {
            std::ofstream ofs(srcPath, std::ios::binary | std::ios::trunc);
            ofs << tc.source;
        }
        for (const auto& ef : tc.extraFiles) {
            fs::path ep = fs::path(caseDir) / ef.relPath;
            fs::create_directories(ep.parent_path(), ec);
            std::ofstream ofs(ep, std::ios::binary | std::ios::trunc);
            ofs << ef.content;
        }

        // 1. C++ reference pipeline (compile + validateBytecode + execute)
        std::vector<std::string> modPaths = {caseDir};
        MuzEngine cppEngine;
        RuntimePolicy cppPol = cppEngine.policy();
        cppPol.addModuleSearchPath(caseDir);
        cppEngine.setPolicy(cppPol);
        DiagnosticEngine cppDiag;
        std::ostringstream cppOut;
        std::istringstream cppIn("");
        auto cppArt = cppEngine.compileFile(srcPath, cppDiag);
        if (!cppArt.ok || cppDiag.hasErrors()) {
            cr.cppExitCode = 2;
        } else {
            std::string cppValErr;
            if (!validateBytecode(cppArt.bytecode, StdLib::builtins().size(), cppValErr)) {
                cr.cppExitCode = 2;
                cr.cppOutput = "C++ bytecode validation failed: " + cppValErr;
            } else {
                VirtualMachine cppVm(cppDiag, cppOut, cppIn);
                cppVm.setPolicy(cppPol);
                bool runOk = cppVm.execute(cppArt.bytecode);
                cr.cppOutput = cppOut.str();
                if (!runOk || cppDiag.hasErrors()) cr.cppExitCode = 3;
                else if (cppVm.exitRequested()) cr.cppExitCode = cppVm.exitCode();
                else cr.cppExitCode = 0;
            }
        }

        // 2. Self-hosted stage2 VM compiler + validateBytecode + VM execution
        auto shComp = compileWithSelfhostBytecode(stage2BytecodePath, srcPath, bcPath, modPaths, {}, 256ULL * 1024ULL * 1024ULL);
        if (!shComp.ok) {
            cr.selfhostExitCode = 2; // compile error
            cr.selfhostOutput = shComp.error;
        } else {
            BytecodeProgram userProg;
            std::string loadErr;
            if (!loadBytecodeFile(bcPath, StdLib::builtins().size(), userProg, loadErr)) {
                cr.selfhostExitCode = 2;
                cr.selfhostOutput = loadErr;
            } else {
                DiagnosticEngine vmDiag;
                std::ostringstream shOut;
                std::istringstream shIn("");
                VirtualMachine vm(vmDiag, shOut, shIn);
                RuntimePolicy pol;
                vm.setPolicy(pol);
                bool runOk = vm.execute(userProg);
                cr.selfhostOutput = shOut.str();
                if (!runOk || vmDiag.hasErrors()) cr.selfhostExitCode = 3;
                else if (vm.exitRequested()) cr.selfhostExitCode = vm.exitCode();
                else cr.selfhostExitCode = 0;
            }
        }

        if (tc.kind == "compile-run") {
            cr.ok = (cr.cppExitCode == 0 && cr.selfhostExitCode == 0 && cr.cppOutput == cr.selfhostOutput);
            if (!cr.ok) {
                cr.diffNote = "Expected exit=0 & matching stdout (cpp=" + std::to_string(cr.cppExitCode) +
                              ", selfhost=" + std::to_string(cr.selfhostExitCode) + ")";
            }
        } else if (tc.kind == "compile-reject") {
            cr.ok = (cr.cppExitCode == 2 && cr.selfhostExitCode == 2);
            if (!cr.ok) {
                cr.diffNote = "Expected compile rejection exit=2 (cpp=" + std::to_string(cr.cppExitCode) +
                              ", selfhost=" + std::to_string(cr.selfhostExitCode) + ")";
            }
        } else if (tc.kind == "runtime-error") {
            cr.ok = (cr.cppExitCode == 3 && cr.selfhostExitCode == 3);
            if (!cr.ok) {
                cr.diffNote = "Expected runtime error exit=3 (cpp=" + std::to_string(cr.cppExitCode) +
                              ", selfhost=" + std::to_string(cr.selfhostExitCode) + ")";
            }
        }

        if (cr.ok) ++report.passed;
        else ++report.failed;
        report.cases.push_back(std::move(cr));
    }

    report.total = report.cases.size();
    report.ok = (report.failed == 0);
    return report;
}

std::string selfhostBootstrapReportToJson(const SelfhostBootstrapReport& r) {
    auto stageJson = [](const SelfhostStageResult& s) -> std::string {
        std::ostringstream o;
        o << "{\"stage\":" << s.stage
          << ",\"ok\":" << (s.ok ? "true" : "false")
          << ",\"bytecodeBytes\":" << s.bytecodeBytes
          << ",\"sha256\":" << jsonEscape(s.sha256)
          << ",\"durationMs\":" << s.durationMs
          << ",\"outputPath\":" << jsonEscape(s.outputPath)
          << ",\"error\":" << jsonEscape(s.error) << "}";
        return o.str();
    };
    std::ostringstream oss;
    oss << "{\"ok\":" << (r.ok ? "true" : "false")
        << ",\"fixpointReached\":" << (r.fixpointReached ? "true" : "false")
        << ",\"stage1\":" << stageJson(r.stage1)
        << ",\"stage2\":" << stageJson(r.stage2)
        << ",\"stage3\":" << stageJson(r.stage3)
        << ",\"error\":" << jsonEscape(r.error) << "}";
    return oss.str();
}

std::string selfhostCompileResultToJson(const SelfhostCompileResult& r) {
    std::ostringstream oss;
    oss << "{\"ok\":" << (r.ok ? "true" : "false")
        << ",\"inputPath\":" << jsonEscape(r.inputPath)
        << ",\"outputPath\":" << jsonEscape(r.outputPath)
        << ",\"sha256\":" << jsonEscape(r.sha256)
        << ",\"bytecodeBytes\":" << r.bytecodeBytes
        << ",\"durationMs\":" << r.durationMs
        << ",\"compilerStdout\":" << jsonEscape(r.compilerStdout)
        << ",\"compilerStderr\":" << jsonEscape(r.compilerStderr)
        << ",\"error\":" << jsonEscape(r.error) << "}";
    return oss.str();
}

std::string selfhostDiffReportToJson(const SelfhostDiffReport& r) {
    std::ostringstream oss;
    oss << "{\"ok\":" << (r.ok ? "true" : "false")
        << ",\"total\":" << r.total
        << ",\"passed\":" << r.passed
        << ",\"failed\":" << r.failed
        << ",\"error\":" << jsonEscape(r.error)
        << ",\"cases\":[";
    for (std::size_t i = 0; i < r.cases.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& c = r.cases[i];
        oss << "{\"name\":" << jsonEscape(c.name)
            << ",\"kind\":" << jsonEscape(c.kind)
            << ",\"ok\":" << (c.ok ? "true" : "false")
            << ",\"cppExitCode\":" << c.cppExitCode
            << ",\"selfhostExitCode\":" << c.selfhostExitCode
            << ",\"cppOutput\":" << jsonEscape(c.cppOutput)
            << ",\"selfhostOutput\":" << jsonEscape(c.selfhostOutput)
            << ",\"diffNote\":" << jsonEscape(c.diffNote) << "}";
    }
    oss << "]}";
    return oss.str();
}

std::string selfhostIndependenceReportToJson(const SelfhostIndependenceReport& r) {
    std::ostringstream oss;
    oss << "{\"ok\":" << (r.ok ? "true" : "false")
        << ",\"filesScanned\":" << r.filesScanned
        << ",\"bytecodeChecked\":" << (r.bytecodeChecked ? "true" : "false")
        << ",\"bytecodePath\":" << jsonEscape(r.bytecodePath)
        << ",\"bytecodeFunctions\":" << r.bytecodeFunctions
        << ",\"bytecodeBuiltinsUsed\":[";
    for (std::size_t i = 0; i < r.bytecodeBuiltinsUsed.size(); ++i) {
        if (i > 0) oss << ",";
        oss << jsonEscape(r.bytecodeBuiltinsUsed[i]);
    }
    oss << "],\"findings\":[";
    for (std::size_t i = 0; i < r.findings.size(); ++i) {
        if (i > 0) oss << ",";
        oss << jsonEscape(r.findings[i]);
    }
    oss << "],\"allowedNativeDeps\":[";
    for (std::size_t i = 0; i < r.allowedNativeDeps.size(); ++i) {
        if (i > 0) oss << ",";
        oss << jsonEscape(r.allowedNativeDeps[i]);
    }
    oss << "]}";
    return oss.str();
}

} // namespace muz
