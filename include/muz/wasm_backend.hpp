#pragma once

#include "muz/ast.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace muz {

struct WasmCompileOptions {
    bool wasi = true;                  // true: import wasi_snapshot_preview1 (fd_write, proc_exit) and export _start
    std::uint32_t initialMemoryPages = 1; // 1 page = 64 KiB
    std::uint32_t maxMemoryPages = 16;    // 16 pages = 1 MiB default cap
    bool exportAllFunctions = true;
    std::string entryExport = "_start";
};

struct WasmCompileResult {
    bool ok = false;
    std::vector<std::uint8_t> wasmBytes;
    std::string sha256;
    std::size_t functionCount = 0;
    std::size_t globalCount = 0;
    std::size_t dataBytes = 0;
    bool usesWasi = false;
    std::vector<std::string> exports;
    std::vector<std::string> imports;
    std::vector<std::string> warnings;
    std::string error;
};

struct WasmSectionInfo {
    std::uint8_t id = 0;
    std::string name;
    std::size_t offset = 0;
    std::size_t size = 0;
};

struct WasmImportInfo {
    std::string module;
    std::string field;
    std::string kind; // "func", "table", "memory", "global"
};

struct WasmExportInfo {
    std::string name;
    std::string kind; // "func", "table", "memory", "global"
    std::uint32_t index = 0;
};

struct WasmModuleInfo {
    bool valid = false;
    std::size_t sizeBytes = 0;
    std::string sha256;
    std::uint32_t version = 0;
    bool hasMemory = false;
    std::uint32_t memoryMinPages = 0;
    bool memoryHasMax = false;
    std::uint32_t memoryMaxPages = 0;
    std::size_t typeCount = 0;
    std::size_t functionCount = 0;
    std::size_t globalCount = 0;
    std::size_t dataSegmentCount = 0;
    std::vector<WasmSectionInfo> sections;
    std::vector<WasmImportInfo> imports;
    std::vector<WasmExportInfo> exports;
    std::string error;
};

struct WasmRunOptions {
    std::string exportName;            // empty = run _start (WASI) or main if present
    std::vector<std::string> args;     // numeric args for exported function or argv for WASI
    std::uint32_t timeoutMs = 5000;
    std::uint32_t maxMemoryPages = 256; // 16 MiB cap enforced before/during instantiation
};

struct WasmRunResult {
    bool ok = false;
    int exitCode = -1;
    std::string stdoutText;
    std::string stderrText;
    std::string returnValue;
    double durationMs = 0.0;
    std::string runtimeName; // e.g. "node-v22-wasi"
    std::string error;
};

// Compile MUZ source directly to a genuine WebAssembly MVP v1 (.wasm) binary in pure C++20.
// Supports a statically-lowerable numeric/control-flow/string-output subset; explicitly
// rejects dynamic VM-only constructs (never falls back to a native shim).
WasmCompileResult compileMuzSourceToWasm(const std::string& source,
                                         const std::string& filename,
                                         const WasmCompileOptions& options = {});

WasmCompileResult compileMuzFileToWasm(const std::string& inputPath,
                                       const WasmCompileOptions& options = {});

// Pure C++20 WebAssembly binary validator & inspector.
WasmModuleInfo inspectWasmModule(const std::vector<std::uint8_t>& wasmBytes);
WasmModuleInfo inspectWasmFile(const std::string& wasmPath);
bool validateWasmModule(const std::vector<std::uint8_t>& wasmBytes, std::string& outError);

// Real WebAssembly execution using host Node.js WebAssembly + node:wasi engine
// with zero preopened directories, zero host env vars, memory cap, and timeout kill.
bool isWasmRuntimeAvailable(std::string& outRuntimeName);
WasmRunResult runWasmFile(const std::string& wasmPath, const WasmRunOptions& options = {});
WasmRunResult runWasmBytes(const std::vector<std::uint8_t>& wasmBytes, const WasmRunOptions& options = {});

// JSON serializers
std::string wasmCompileResultToJson(const WasmCompileResult& res);
std::string wasmModuleInfoToJson(const WasmModuleInfo& info);
std::string wasmRunResultToJson(const WasmRunResult& res);

} // namespace muz
