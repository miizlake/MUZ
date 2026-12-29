#include "muz/wasm_backend.hpp"

#include "muz/ast.hpp"
#include "muz/common.hpp"
#include "muz/lexer.hpp"
#include "muz/parser.hpp"
#include "muz/platform.hpp"
#include "muz/semver.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <unordered_map>
#include <utility>
#include <vector>

#if (defined(__unix__) || defined(__APPLE__)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#elif defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace muz {
namespace {

constexpr std::uint8_t WASM_TYPE_I32 = 0x7f;
constexpr std::uint8_t WASM_TYPE_I64 = 0x7e;
constexpr std::uint8_t WASM_TYPE_F32 = 0x7d;
constexpr std::uint8_t WASM_TYPE_F64 = 0x7c;
constexpr std::uint8_t WASM_TYPE_VOID = 0x40;

constexpr std::uint8_t WASM_SECTION_CUSTOM = 0;
constexpr std::uint8_t WASM_SECTION_TYPE = 1;
constexpr std::uint8_t WASM_SECTION_IMPORT = 2;
constexpr std::uint8_t WASM_SECTION_FUNCTION = 3;
constexpr std::uint8_t WASM_SECTION_TABLE = 4;
constexpr std::uint8_t WASM_SECTION_MEMORY = 5;
constexpr std::uint8_t WASM_SECTION_GLOBAL = 6;
constexpr std::uint8_t WASM_SECTION_EXPORT = 7;
constexpr std::uint8_t WASM_SECTION_START = 8;
constexpr std::uint8_t WASM_SECTION_ELEMENT = 9;
constexpr std::uint8_t WASM_SECTION_CODE = 10;
constexpr std::uint8_t WASM_SECTION_DATA = 11;

constexpr std::uint32_t SCRATCH_IOV_PTR = 0;     // [0..3] iov.buf, [4..7] iov.len
constexpr std::uint32_t SCRATCH_NWRITTEN = 8;    // [8..11] nwritten
constexpr std::uint32_t SCRATCH_NUM_BUF = 16;    // [16..79] 64 bytes formatting scratch
constexpr std::uint32_t SCRATCH_NUM_END = 80;    // exclusive end
constexpr std::uint32_t STATIC_DATA_START = 80;  // interned UTF-8 string pool start

enum class WValType {
    Void,
    I32,    // bool / internal i32
    I64,    // int / null
    F64,    // float
    String  // packed i64: (offset << 32) | len
};

std::uint8_t encodeValType(WValType t) {
    switch (t) {
        case WValType::I32: return WASM_TYPE_I32;
        case WValType::I64:
        case WValType::String: return WASM_TYPE_I64;
        case WValType::F64: return WASM_TYPE_F64;
        case WValType::Void: return WASM_TYPE_VOID;
    }
    return WASM_TYPE_I64;
}

void writeU32Leb(std::vector<std::uint8_t>& out, std::uint32_t v) {
    do {
        std::uint8_t byte = static_cast<std::uint8_t>(v & 0x7fu);
        v >>= 7;
        if (v != 0) byte |= 0x80u;
        out.push_back(byte);
    } while (v != 0);
}

void writeI32Leb(std::vector<std::uint8_t>& out, std::int32_t v) {
    bool more = true;
    while (more) {
        std::uint8_t byte = static_cast<std::uint8_t>(v & 0x7f);
        v >>= 7;
        if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0)) {
            more = false;
        } else {
            byte |= 0x80;
        }
        out.push_back(byte);
    }
}

void writeI64Leb(std::vector<std::uint8_t>& out, std::int64_t v) {
    bool more = true;
    while (more) {
        std::uint8_t byte = static_cast<std::uint8_t>(v & 0x7f);
        v >>= 7;
        if ((v == 0 && (byte & 0x40) == 0) || (v == -1 && (byte & 0x40) != 0)) {
            more = false;
        } else {
            byte |= 0x80;
        }
        out.push_back(byte);
    }
}

void writeF64(std::vector<std::uint8_t>& out, double v) {
    std::uint8_t buf[8];
    std::memcpy(buf, &v, 8);
    out.insert(out.end(), buf, buf + 8);
}

void writeString(std::vector<std::uint8_t>& out, const std::string& s) {
    writeU32Leb(out, static_cast<std::uint32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}

void appendSection(std::vector<std::uint8_t>& module,
                   std::uint8_t id,
                   const std::vector<std::uint8_t>& payload) {
    if (payload.empty()) return;
    module.push_back(id);
    writeU32Leb(module, static_cast<std::uint32_t>(payload.size()));
    module.insert(module.end(), payload.begin(), payload.end());
}

bool readU32Leb(const std::vector<std::uint8_t>& bytes, std::size_t& pos, std::uint32_t& out) {
    std::uint64_t result = 0;
    unsigned shift = 0;
    while (pos < bytes.size()) {
        std::uint8_t b = bytes[pos++];
        if (shift == 28 && (b & 0xf0u) != 0) return false;
        result |= static_cast<std::uint64_t>(b & 0x7fu) << shift;
        if ((b & 0x80u) == 0) {
            out = static_cast<std::uint32_t>(result);
            return true;
        }
        shift += 7;
        if (shift > 35) return false;
    }
    return false;
}

bool readWasmName(const std::vector<std::uint8_t>& bytes,
                  std::size_t& pos,
                  std::size_t sectionEnd,
                  std::string& out) {
    std::uint32_t len = 0;
    if (!readU32Leb(bytes, pos, len)) return false;
    if (pos + len > sectionEnd || pos + len > bytes.size()) return false;
    out.assign(reinterpret_cast<const char*>(bytes.data() + pos), len);
    pos += len;
    return true;
}

std::string sectionName(std::uint8_t id) {
    switch (id) {
        case WASM_SECTION_CUSTOM: return "custom";
        case WASM_SECTION_TYPE: return "type";
        case WASM_SECTION_IMPORT: return "import";
        case WASM_SECTION_FUNCTION: return "function";
        case WASM_SECTION_TABLE: return "table";
        case WASM_SECTION_MEMORY: return "memory";
        case WASM_SECTION_GLOBAL: return "global";
        case WASM_SECTION_EXPORT: return "export";
        case WASM_SECTION_START: return "start";
        case WASM_SECTION_ELEMENT: return "element";
        case WASM_SECTION_CODE: return "code";
        case WASM_SECTION_DATA: return "data";
        default: return "unknown";
    }
}

std::string externKindName(std::uint8_t k) {
    switch (k) {
        case 0: return "func";
        case 1: return "table";
        case 2: return "memory";
        case 3: return "global";
        default: return "unknown";
    }
}

std::string escapeJson(const std::string& s) {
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
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string formatLoc(const SourceLocation& loc) {
    std::ostringstream oss;
    oss << loc.filename << ":" << loc.line << ":" << loc.column;
    return oss.str();
}

std::string readFileBytes(const std::string& path, std::string& outError) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        outError = "Failed to open file: " + path;
        return {};
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

// ============================================================================
// Pure C++20 MUZ -> WebAssembly MVP Binary v1 Compiler
// ============================================================================

struct WFuncSig {
    std::vector<WValType> params;
    WValType ret = WValType::Void;
    std::uint32_t funcIndex = 0;
    std::uint32_t typeIndex = 0;
    bool isImport = false;
    std::string name;
};

struct WVarSlot {
    bool isGlobal = false;
    std::uint32_t index = 0;
    WValType type = WValType::I64;
    bool isConst = false;
};

struct WLocalDecl {
    std::uint32_t count = 1;
    std::uint8_t valType = WASM_TYPE_I64;
};

struct WFuncBody {
    std::uint32_t typeIndex = 0;
    std::vector<WLocalDecl> locals;
    std::vector<std::uint8_t> code;
};

struct WLoopTargets {
    std::uint32_t breakTarget = 0;
    std::uint32_t continueTarget = 0;
};

struct WTypeSigKey {
    std::vector<std::uint8_t> params;
    std::vector<std::uint8_t> results;
    bool operator<(const WTypeSigKey& o) const {
        if (params != o.params) return params < o.params;
        return results < o.results;
    }
};

class WasmCodegen {
public:
    WasmCodegen(const Program& prog, const WasmCompileOptions& opts)
        : program_(prog), options_(opts) {}

    WasmCompileResult compile() {
        WasmCompileResult res;
        res.usesWasi = options_.wasi;

        // Pass 1: Allocate string pool helpers + optional WASI imports
        if (options_.wasi) {
            fnFdWrite_ = addImport("wasi_snapshot_preview1", "fd_write",
                                   {WASM_TYPE_I32, WASM_TYPE_I32, WASM_TYPE_I32, WASM_TYPE_I32},
                                   {WASM_TYPE_I32});
            fnProcExit_ = addImport("wasi_snapshot_preview1", "proc_exit",
                                    {WASM_TYPE_I32}, {});
            res.imports.push_back("wasi_snapshot_preview1.fd_write");
            res.imports.push_back("wasi_snapshot_preview1.proc_exit");

            fnWrite_ = reserveDefinedFunc("__muz_write", {WASM_TYPE_I32, WASM_TYPE_I32}, {});
            fnPrintU64_ = reserveDefinedFunc("__muz_print_u64", {WASM_TYPE_I64}, {});
            fnPrintI64_ = reserveDefinedFunc("__muz_print_i64", {WASM_TYPE_I64}, {});
            fnPrintF64_ = reserveDefinedFunc("__muz_print_f64", {WASM_TYPE_F64}, {});
            fnPrintBool_ = reserveDefinedFunc("__muz_print_bool", {WASM_TYPE_I32}, {});
            fnPrintStr_ = reserveDefinedFunc("__muz_print_str", {WASM_TYPE_I64}, {});

            emitHelperWrite(fnWrite_);
            emitHelperPrintU64(fnPrintU64_);
            emitHelperPrintI64(fnPrintI64_);
            emitHelperPrintF64(fnPrintF64_);
            emitHelperPrintBool(fnPrintBool_);
            emitHelperPrintStr(fnPrintStr_);
        }

        // Pre-intern common literal strings used by print helpers
        internString("\n");
        internString("true");
        internString("false");
        internString("null");
        internString("-");
        internString(".");
        internString("nan");
        internString("inf");

        // Pass 2: Pre-register all top-level functions and top-level variables
        std::vector<const FnDeclStmt*> userFns;
        std::vector<const Stmt*> topExecStmts;

        for (const auto& stmtPtr : program_.statements) {
            const Stmt* s = stmtPtr.get();
            if (auto* fn = dynamic_cast<const FnDeclStmt*>(s)) {
                if (fn->isAsync || fn->isGenerator || fn->isVariadic) {
                    return fail(fn->location,
                                "Async, generator, and variadic functions are not supported by the WebAssembly target.");
                }
                if (functions_.count(fn->name)) {
                    return fail(fn->location, "Duplicate function declaration '" + fn->name + "'.");
                }
                WFuncSig sig;
                sig.name = fn->name;
                for (std::size_t i = 0; i < fn->paramDecls.size(); ++i) {
                    const auto& pd = fn->paramDecls[i];
                    if (pd.defaultValue) {
                        return fail(pd.location, "Default parameter values are not supported by the WebAssembly target.");
                    }
                    WValType pt = WValType::I64;
                    if (pd.typeAnnot) {
                        if (!mapTypeAnnotation(pd.typeAnnot.get(), pt, pd.location)) {
                            return fail(pd.location, error_);
                        }
                    }
                    sig.params.push_back(pt);
                }
                if (fn->returnTypeAnnot) {
                    if (!mapTypeAnnotation(fn->returnTypeAnnot.get(), sig.ret, fn->location)) {
                        return fail(fn->location, error_);
                    }
                } else {
                    sig.ret = inferFunctionReturnType(fn, sig.params);
                }

                std::vector<std::uint8_t> rawParams;
                for (WValType pt : sig.params) rawParams.push_back(encodeValType(pt));
                std::vector<std::uint8_t> rawResults;
                if (sig.ret != WValType::Void) rawResults.push_back(encodeValType(sig.ret));

                sig.typeIndex = internType(rawParams, rawResults);
                sig.funcIndex = nextFuncIndex_++;
                definedBodies_.push_back({sig.typeIndex, {}, {}});
                functions_[fn->name] = sig;
                userFns.push_back(fn);
            } else if (auto* vd = dynamic_cast<const VarDeclStmt*>(s)) {
                WValType vt = WValType::I64;
                if (vd->typeAnnot) {
                    if (!mapTypeAnnotation(vd->typeAnnot.get(), vt, vd->location)) {
                        return fail(vd->location, error_);
                    }
                } else if (vd->initializer) {
                    vt = inferExprType(vd->initializer.get(), {});
                    if (vt == WValType::Void) vt = WValType::I64;
                }
                if (globals_.count(vd->name)) {
                    return fail(vd->location, "Duplicate top-level variable '" + vd->name + "'.");
                }
                std::uint32_t gIdx = static_cast<std::uint32_t>(globalDefs_.size());
                globalDefs_.push_back(encodeValType(vt));
                globals_[vd->name] = WVarSlot{true, gIdx, vt, vd->isConst};
                topExecStmts.push_back(s);
            } else if (dynamic_cast<const ImportStmt*>(s)) {
                return fail(s->location,
                            "Module imports are not supported by the single-file WebAssembly target.");
            } else if (dynamic_cast<const StructDeclStmt*>(s) ||
                       dynamic_cast<const EnumDeclStmt*>(s) ||
                       dynamic_cast<const InterfaceDeclStmt*>(s)) {
                return fail(s->location,
                            "Structs, enums, and interfaces are not supported by the WebAssembly target.");
            } else if (dynamic_cast<const DestructureVarStmt*>(s)) {
                return fail(s->location,
                            "Destructuring declarations are not supported by the WebAssembly target.");
            } else if (dynamic_cast<const ExportListStmt*>(s)) {
                // Ignore export lists; exportAllFunctions handles exports
            } else {
                topExecStmts.push_back(s);
            }
        }

        // Pass 3: Compile user function bodies
        for (const FnDeclStmt* fn : userFns) {
            const WFuncSig& sig = functions_.at(fn->name);
            if (!compileFunctionBody(fn, sig)) {
                return fail(errorLoc_, error_);
            }
        }

        // Pass 4: Compile _start (WASI) or __muz_init (standalone) if top-level statements exist
        bool hasEntryFunc = false;
        std::uint32_t entryFuncIdx = 0;
        std::string entryName = options_.wasi ? "_start" : "__muz_init";
        if (options_.wasi || !topExecStmts.empty()) {
            hasEntryFunc = true;
            entryFuncIdx = reserveDefinedFunc(entryName, {}, {});
            if (!compileEntryBody(entryFuncIdx, topExecStmts)) {
                return fail(errorLoc_, error_);
            }
        }

        // Pass 5: Assemble genuine WebAssembly MVP v1 binary
        std::vector<std::uint8_t> wasm;
        wasm.insert(wasm.end(), {0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00});

        // Section 1: Type
        {
            std::vector<std::uint8_t> sec;
            writeU32Leb(sec, static_cast<std::uint32_t>(types_.size()));
            for (const auto& t : types_) {
                sec.push_back(0x60);
                writeU32Leb(sec, static_cast<std::uint32_t>(t.params.size()));
                sec.insert(sec.end(), t.params.begin(), t.params.end());
                writeU32Leb(sec, static_cast<std::uint32_t>(t.results.size()));
                sec.insert(sec.end(), t.results.begin(), t.results.end());
            }
            appendSection(wasm, WASM_SECTION_TYPE, sec);
        }

        // Section 2: Import
        if (!imports_.empty()) {
            std::vector<std::uint8_t> sec;
            writeU32Leb(sec, static_cast<std::uint32_t>(imports_.size()));
            for (const auto& imp : imports_) {
                writeString(sec, imp.module);
                writeString(sec, imp.field);
                sec.push_back(0x00); // func import
                writeU32Leb(sec, imp.typeIndex);
            }
            appendSection(wasm, WASM_SECTION_IMPORT, sec);
        }

        // Section 3: Function
        if (!definedBodies_.empty()) {
            std::vector<std::uint8_t> sec;
            writeU32Leb(sec, static_cast<std::uint32_t>(definedBodies_.size()));
            for (const auto& b : definedBodies_) {
                writeU32Leb(sec, b.typeIndex);
            }
            appendSection(wasm, WASM_SECTION_FUNCTION, sec);
        }

        // Section 5: Memory (1 page minimum, bounded max pages)
        std::uint32_t neededPages = static_cast<std::uint32_t>(
            (STATIC_DATA_START + stringPool_.size() + 65535u) / 65536u);
        std::uint32_t initPages = std::max(options_.initialMemoryPages, std::max(1u, neededPages));
        std::uint32_t maxPages = std::max(initPages, options_.maxMemoryPages);
        {
            std::vector<std::uint8_t> sec;
            writeU32Leb(sec, 1);
            sec.push_back(0x01); // flags: has max
            writeU32Leb(sec, initPages);
            writeU32Leb(sec, maxPages);
            appendSection(wasm, WASM_SECTION_MEMORY, sec);
        }

        // Section 6: Global
        if (!globalDefs_.empty()) {
            std::vector<std::uint8_t> sec;
            writeU32Leb(sec, static_cast<std::uint32_t>(globalDefs_.size()));
            for (std::uint8_t vt : globalDefs_) {
                sec.push_back(vt);
                sec.push_back(0x01); // mutable so _start / __muz_init can initialize
                if (vt == WASM_TYPE_I32) {
                    sec.push_back(0x41); writeI32Leb(sec, 0);
                } else if (vt == WASM_TYPE_I64) {
                    sec.push_back(0x42); writeI64Leb(sec, 0);
                } else if (vt == WASM_TYPE_F64) {
                    sec.push_back(0x44); writeF64(sec, 0.0);
                }
                sec.push_back(0x0b);
            }
            appendSection(wasm, WASM_SECTION_GLOBAL, sec);
        }

        // Section 7: Export
        {
            struct ExportEntry { std::string name; std::uint8_t kind; std::uint32_t index; };
            std::vector<ExportEntry> exps;
            exps.push_back({"memory", 0x02, 0});
            res.exports.push_back("memory");
            if (hasEntryFunc) {
                exps.push_back({entryName, 0x00, entryFuncIdx});
                res.exports.push_back(entryName);
            }
            if (options_.exportAllFunctions) {
                for (const FnDeclStmt* fn : userFns) {
                    if (fn->name == entryName) continue;
                    const WFuncSig& sig = functions_.at(fn->name);
                    exps.push_back({fn->name, 0x00, sig.funcIndex});
                    res.exports.push_back(fn->name);
                }
            }
            std::vector<std::uint8_t> sec;
            writeU32Leb(sec, static_cast<std::uint32_t>(exps.size()));
            for (const auto& e : exps) {
                writeString(sec, e.name);
                sec.push_back(e.kind);
                writeU32Leb(sec, e.index);
            }
            appendSection(wasm, WASM_SECTION_EXPORT, sec);
        }

        // Section 10: Code
        if (!definedBodies_.empty()) {
            std::vector<std::uint8_t> sec;
            writeU32Leb(sec, static_cast<std::uint32_t>(definedBodies_.size()));
            for (const auto& b : definedBodies_) {
                std::vector<std::uint8_t> body;
                writeU32Leb(body, static_cast<std::uint32_t>(b.locals.size()));
                for (const auto& ld : b.locals) {
                    writeU32Leb(body, ld.count);
                    body.push_back(ld.valType);
                }
                body.insert(body.end(), b.code.begin(), b.code.end());
                body.push_back(0x0b); // end
                writeU32Leb(sec, static_cast<std::uint32_t>(body.size()));
                sec.insert(sec.end(), body.begin(), body.end());
            }
            appendSection(wasm, WASM_SECTION_CODE, sec);
        }

        // Section 11: Data
        if (!stringPool_.empty()) {
            std::vector<std::uint8_t> sec;
            writeU32Leb(sec, 1);
            sec.push_back(0x00); // active segment, memory 0
            sec.push_back(0x41); writeI32Leb(sec, static_cast<std::int32_t>(STATIC_DATA_START));
            sec.push_back(0x0b);
            writeU32Leb(sec, static_cast<std::uint32_t>(stringPool_.size()));
            sec.insert(sec.end(), stringPool_.begin(), stringPool_.end());
            appendSection(wasm, WASM_SECTION_DATA, sec);
        }

        res.ok = true;
        res.wasmBytes = std::move(wasm);
        std::string raw(reinterpret_cast<const char*>(res.wasmBytes.data()), res.wasmBytes.size());
        res.sha256 = sha256Hex(raw);
        res.functionCount = definedBodies_.size();
        res.globalCount = globalDefs_.size();
        res.dataBytes = stringPool_.size();
        return res;
    }

private:
    struct ImportEntry {
        std::string module;
        std::string field;
        std::uint32_t typeIndex = 0;
    };

    const Program& program_;
    const WasmCompileOptions& options_;

    std::vector<WTypeSigKey> types_;
    std::map<WTypeSigKey, std::uint32_t> typeMap_;
    std::vector<ImportEntry> imports_;
    std::vector<WFuncBody> definedBodies_;
    std::uint32_t nextFuncIndex_ = 0;

    std::vector<std::uint8_t> globalDefs_;
    std::unordered_map<std::string, WVarSlot> globals_;
    std::unordered_map<std::string, WFuncSig> functions_;

    std::vector<std::uint8_t> stringPool_;
    std::unordered_map<std::string, std::pair<std::uint32_t, std::uint32_t>> internedStrings_;

    std::uint32_t fnFdWrite_ = 0;
    std::uint32_t fnProcExit_ = 0;
    std::uint32_t fnWrite_ = 0;
    std::uint32_t fnPrintU64_ = 0;
    std::uint32_t fnPrintI64_ = 0;
    std::uint32_t fnPrintF64_ = 0;
    std::uint32_t fnPrintBool_ = 0;
    std::uint32_t fnPrintStr_ = 0;

    // Active function compilation state
    std::vector<std::uint8_t>* code_ = nullptr;
    std::vector<WLocalDecl>* curLocals_ = nullptr;
    std::uint32_t nextLocalIndex_ = 0;
    std::vector<std::unordered_map<std::string, WVarSlot>> scopes_;
    std::vector<WLoopTargets> loopStack_;
    std::uint32_t controlDepth_ = 0;
    WValType curReturnType_ = WValType::Void;
    bool inEntryFunc_ = false;
    bool hasError_ = false;
    SourceLocation errorLoc_;
    std::string error_;

    WasmCompileResult fail(const SourceLocation& loc, const std::string& msg) {
        WasmCompileResult r;
        r.ok = false;
        r.error = formatLoc(loc) + ": " + msg;
        return r;
    }

    bool setError(const SourceLocation& loc, const std::string& msg) {
        if (!hasError_) {
            hasError_ = true;
            errorLoc_ = loc;
            error_ = msg;
        }
        return false;
    }

    std::uint32_t internType(const std::vector<std::uint8_t>& params,
                             const std::vector<std::uint8_t>& results) {
        WTypeSigKey key{params, results};
        auto it = typeMap_.find(key);
        if (it != typeMap_.end()) return it->second;
        std::uint32_t idx = static_cast<std::uint32_t>(types_.size());
        types_.push_back(key);
        typeMap_[key] = idx;
        return idx;
    }

    std::uint32_t addImport(const std::string& mod,
                            const std::string& field,
                            const std::vector<std::uint8_t>& params,
                            const std::vector<std::uint8_t>& results) {
        std::uint32_t ti = internType(params, results);
        imports_.push_back({mod, field, ti});
        return nextFuncIndex_++;
    }

    std::uint32_t reserveDefinedFunc(const std::string& /*name*/,
                                     const std::vector<std::uint8_t>& params,
                                     const std::vector<std::uint8_t>& results) {
        std::uint32_t ti = internType(params, results);
        definedBodies_.push_back({ti, {}, {}});
        return nextFuncIndex_++;
    }

    WFuncBody& bodyForFuncIndex(std::uint32_t funcIdx) {
        return definedBodies_[funcIdx - static_cast<std::uint32_t>(imports_.size())];
    }

    std::pair<std::uint32_t, std::uint32_t> internString(const std::string& s) {
        auto it = internedStrings_.find(s);
        if (it != internedStrings_.end()) return it->second;
        std::uint32_t offset = STATIC_DATA_START + static_cast<std::uint32_t>(stringPool_.size());
        std::uint32_t len = static_cast<std::uint32_t>(s.size());
        stringPool_.insert(stringPool_.end(), s.begin(), s.end());
        auto entry = std::make_pair(offset, len);
        internedStrings_[s] = entry;
        return entry;
    }

    std::int64_t packStringRef(std::uint32_t offset, std::uint32_t len) {
        std::uint64_t v = (static_cast<std::uint64_t>(offset) << 32) | static_cast<std::uint64_t>(len);
        return static_cast<std::int64_t>(v);
    }

    // ---- Low-level WASM instruction emitters ----
    void op(std::uint8_t b) { code_->push_back(b); }
    void opU32(std::uint8_t b, std::uint32_t v) { code_->push_back(b); writeU32Leb(*code_, v); }
    void opI32(std::int32_t v) { code_->push_back(0x41); writeI32Leb(*code_, v); }
    void opI64(std::int64_t v) { code_->push_back(0x42); writeI64Leb(*code_, v); }
    void opF64(double v) { code_->push_back(0x44); writeF64(*code_, v); }
    void emitMemOp(std::uint8_t opc, std::uint32_t align, std::uint32_t offset) {
        code_->push_back(opc);
        writeU32Leb(*code_, align);
        writeU32Leb(*code_, offset);
    }

    std::uint32_t allocLocal(std::uint8_t valType) {
        curLocals_->push_back({1, valType});
        return nextLocalIndex_++;
    }

    // ---- Pure-WASM runtime helpers for WASI output ----
    void emitHelperWrite(std::uint32_t funcIdx) {
        auto& b = bodyForFuncIndex(funcIdx);
        code_ = &b.code;
        curLocals_ = &b.locals;
        // params: 0=ptr(i32), 1=len(i32)
        opI32(SCRATCH_IOV_PTR);
        opU32(0x20, 0); // local.get ptr
        emitMemOp(0x36, 2, 0); // i32.store
        opI32(SCRATCH_IOV_PTR + 4);
        opU32(0x20, 1); // local.get len
        emitMemOp(0x36, 2, 0); // i32.store
        opI32(1); // stdout fd
        opI32(SCRATCH_IOV_PTR);
        opI32(1); // iovcnt
        opI32(SCRATCH_NWRITTEN);
        opU32(0x10, fnFdWrite_);
        op(0x1a); // drop
    }

    void emitHelperPrintU64(std::uint32_t funcIdx) {
        auto& b = bodyForFuncIndex(funcIdx);
        code_ = &b.code;
        curLocals_ = &b.locals;
        nextLocalIndex_ = 1; // param 0 = val(i64)
        std::uint32_t locPos = allocLocal(WASM_TYPE_I32);
        std::uint32_t locDigit = allocLocal(WASM_TYPE_I32);

        opI32(SCRATCH_NUM_END);
        opU32(0x21, locPos);

        // if val == 0
        opU32(0x20, 0);
        op(0x50); // i64.eqz
        op(0x04); op(WASM_TYPE_VOID);
          opU32(0x20, locPos); opI32(1); op(0x6b); opU32(0x21, locPos);
          opU32(0x20, locPos); opI32('0'); emitMemOp(0x3a, 0, 0); // i32.store8
        op(0x05); // else
          op(0x03); op(WASM_TYPE_VOID); // loop
            opU32(0x20, 0); opI64(10); op(0x82); // i64.rem_u
            op(0xa7); // i32.wrap_i64
            opI32('0'); op(0x6a); // i32.add
            opU32(0x21, locDigit);
            opU32(0x20, locPos); opI32(1); op(0x6b); opU32(0x21, locPos);
            opU32(0x20, locPos); opU32(0x20, locDigit); emitMemOp(0x3a, 0, 0);
            opU32(0x20, 0); opI64(10); op(0x80); // i64.div_u
            opU32(0x22, 0); // local.tee 0
            opI64(0); op(0x52); // i64.ne
            opU32(0x0d, 0); // br_if loop
          op(0x0b); // end loop
        op(0x0b); // end if

        opU32(0x20, locPos);
        opI32(SCRATCH_NUM_END);
        opU32(0x20, locPos);
        op(0x6b); // len = end - pos
        opU32(0x10, fnWrite_);
    }

    void emitHelperPrintI64(std::uint32_t funcIdx) {
        auto& b = bodyForFuncIndex(funcIdx);
        code_ = &b.code;
        curLocals_ = &b.locals;
        nextLocalIndex_ = 1; // param 0 = val(i64)
        auto minusRef = internString("-");

        opU32(0x20, 0);
        opI64(0);
        op(0x53); // i64.lt_s
        op(0x04); op(WASM_TYPE_VOID);
          opI32(static_cast<std::int32_t>(minusRef.first));
          opI32(static_cast<std::int32_t>(minusRef.second));
          opU32(0x10, fnWrite_);
          // unsigned magnitude = 0 - val (handles INT64_MIN safely in two's complement!)
          opI64(0); opU32(0x20, 0); op(0x7d); // i64.sub
          opU32(0x10, fnPrintU64_);
        op(0x05);
          opU32(0x20, 0);
          opU32(0x10, fnPrintU64_);
        op(0x0b);
    }

    void emitHelperPrintF64(std::uint32_t funcIdx) {
        auto& b = bodyForFuncIndex(funcIdx);
        code_ = &b.code;
        curLocals_ = &b.locals;
        nextLocalIndex_ = 1; // param 0 = val(f64)
        std::uint32_t locInt = allocLocal(WASM_TYPE_I64);
        std::uint32_t locFrac = allocLocal(WASM_TYPE_I64);
        std::uint32_t locPos = allocLocal(WASM_TYPE_I32);
        std::uint32_t locPow = allocLocal(WASM_TYPE_I64);
        std::uint32_t locLen = allocLocal(WASM_TYPE_I32);
        auto nanRef = internString("nan");
        auto infRef = internString("inf");
        auto minusRef = internString("-");
        auto dotRef = internString(".");

        // if val != val -> nan
        opU32(0x20, 0); opU32(0x20, 0); op(0x62); // f64.ne
        op(0x04); op(WASM_TYPE_VOID);
          opI32(static_cast<std::int32_t>(nanRef.first));
          opI32(static_cast<std::int32_t>(nanRef.second));
          opU32(0x10, fnWrite_);
          op(0x0f); // return
        op(0x0b);

        // if val < 0 -> print '-', val = -val
        opU32(0x20, 0); opF64(0.0); op(0x63); // f64.lt
        op(0x04); op(WASM_TYPE_VOID);
          opI32(static_cast<std::int32_t>(minusRef.first));
          opI32(static_cast<std::int32_t>(minusRef.second));
          opU32(0x10, fnWrite_);
          opU32(0x20, 0); op(0x9a); opU32(0x21, 0); // f64.neg
        op(0x0b);

        // if val - val != 0 -> inf
        opU32(0x20, 0); opU32(0x20, 0); op(0xa1); // f64.sub
        opF64(0.0); op(0x62); // f64.ne
        op(0x04); op(WASM_TYPE_VOID);
          opI32(static_cast<std::int32_t>(infRef.first));
          opI32(static_cast<std::int32_t>(infRef.second));
          opU32(0x10, fnWrite_);
          op(0x0f);
        op(0x0b);

        // intPart = i64.trunc_f64_u(floor(val))
        opU32(0x20, 0); op(0x9c); // f64.floor
        op(0xb1); // i64.trunc_f64_u
        opU32(0x21, locInt);

        // frac = round((val - float(intPart)) * 1000000.0)
        opU32(0x20, 0);
        opU32(0x20, locInt); op(0xba); // f64.convert_i64_u
        op(0xa1); // f64.sub
        opF64(1000000.0); op(0xa2); // f64.mul
        opF64(0.5); op(0xa0); // f64.add
        op(0xb1); // i64.trunc_f64_u
        opU32(0x21, locFrac);

        // carry if frac >= 1000000
        opU32(0x20, locFrac); opI64(1000000); op(0x59); // i64.ge_u
        op(0x04); op(WASM_TYPE_VOID);
          opU32(0x20, locInt); opI64(1); op(0x7c); opU32(0x21, locInt);
          opU32(0x20, locFrac); opI64(1000000); op(0x7d); opU32(0x21, locFrac);
        op(0x0b);

        // print int part
        opU32(0x20, locInt);
        opU32(0x10, fnPrintU64_);

        // if frac > 0 print '.' + 6 digits with trailing zeros trimmed
        opU32(0x20, locFrac); opI64(0); op(0x52); // i64.ne
        op(0x04); op(WASM_TYPE_VOID);
          opI32(static_cast<std::int32_t>(dotRef.first));
          opI32(static_cast<std::int32_t>(dotRef.second));
          opU32(0x10, fnWrite_);

          // Write 6 digits into [SCRATCH_NUM_BUF .. SCRATCH_NUM_BUF+6)
          opI64(100000); opU32(0x21, locPow);
          opI32(SCRATCH_NUM_BUF); opU32(0x21, locPos);
          op(0x03); op(WASM_TYPE_VOID);
            opU32(0x20, locPos);
            opU32(0x20, locFrac); opU32(0x20, locPow); op(0x80); // div_u
            op(0xa7); opI32('0'); op(0x6a);
            emitMemOp(0x3a, 0, 0); // store8

            opU32(0x20, locFrac); opU32(0x20, locPow); op(0x82); opU32(0x21, locFrac);
            opU32(0x20, locPos); opI32(1); op(0x6a); opU32(0x21, locPos);
            opU32(0x20, locPow); opI64(10); op(0x80); opU32(0x22, locPow);
            opI64(0); op(0x52);
            opU32(0x0d, 0);
          op(0x0b);

          // Trim trailing '0'
          opI32(6); opU32(0x21, locLen);
          op(0x03); op(WASM_TYPE_VOID);
            opU32(0x20, locLen); opI32(1); op(0x4a); // i32.gt_s
            op(0x04); op(WASM_TYPE_VOID);
              opI32(SCRATCH_NUM_BUF); opU32(0x20, locLen); op(0x6a); opI32(1); op(0x6b);
              emitMemOp(0x2d, 0, 0); // i32.load8_u
              opI32('0'); op(0x46); // i32.eq
              op(0x04); op(WASM_TYPE_VOID);
                opU32(0x20, locLen); opI32(1); op(0x6b); opU32(0x21, locLen);
                opU32(0x0c, 2); // continue trim loop
              op(0x0b);
            op(0x0b);
          op(0x0b);

          opI32(SCRATCH_NUM_BUF);
          opU32(0x20, locLen);
          opU32(0x10, fnWrite_);
        op(0x0b);
    }

    void emitHelperPrintBool(std::uint32_t funcIdx) {
        auto& b = bodyForFuncIndex(funcIdx);
        code_ = &b.code;
        curLocals_ = &b.locals;
        auto trueRef = internString("true");
        auto falseRef = internString("false");
        opU32(0x20, 0);
        op(0x04); op(WASM_TYPE_VOID);
          opI32(static_cast<std::int32_t>(trueRef.first));
          opI32(static_cast<std::int32_t>(trueRef.second));
          opU32(0x10, fnWrite_);
        op(0x05);
          opI32(static_cast<std::int32_t>(falseRef.first));
          opI32(static_cast<std::int32_t>(falseRef.second));
          opU32(0x10, fnWrite_);
        op(0x0b);
    }

    void emitHelperPrintStr(std::uint32_t funcIdx) {
        auto& b = bodyForFuncIndex(funcIdx);
        code_ = &b.code;
        curLocals_ = &b.locals;
        // param 0 = packed i64: (offset << 32) | len
        opU32(0x20, 0); opI64(32); op(0x88); op(0xa7); // i64.shr_u, i32.wrap_i64
        opU32(0x20, 0); op(0xa7); // i32.wrap_i64
        opU32(0x10, fnWrite_);
    }

    // ---- Type mapping & inference ----
    bool mapTypeAnnotation(const TypeAnnotation* ta, WValType& out, const SourceLocation& loc) {
        if (!ta) { out = WValType::I64; return true; }
        if (ta->kind != TypeAnnotKind::Named) {
            return setError(loc, "Complex type annotation '" + ta->toString() +
                                     "' is not supported by the WebAssembly target.");
        }
        if (ta->name == "int") { out = WValType::I64; return true; }
        if (ta->name == "float") { out = WValType::F64; return true; }
        if (ta->name == "bool") { out = WValType::I32; return true; }
        if (ta->name == "string") { out = WValType::String; return true; }
        if (ta->name == "void" || ta->name == "null") { out = WValType::Void; return true; }
        if (ta->name == "any" || ta->name == "unknown") { out = WValType::I64; return true; }
        return setError(loc, "Unsupported type '" + ta->name + "' for WebAssembly target.");
    }

    WValType lookupVarType(const std::string& name,
                           const std::unordered_map<std::string, WValType>& localTypes) const {
        auto lit = localTypes.find(name);
        if (lit != localTypes.end()) return lit->second;
        auto git = globals_.find(name);
        if (git != globals_.end()) return git->second.type;
        return WValType::I64;
    }

    WValType inferExprType(const Expr* e,
                           const std::unordered_map<std::string, WValType>& localTypes) const {
        if (!e) return WValType::Void;
        if (auto* lit = dynamic_cast<const LiteralExpr*>(e)) {
            switch (lit->kind) {
                case LiteralKind::Int: return WValType::I64;
                case LiteralKind::Float: return WValType::F64;
                case LiteralKind::Bool: return WValType::I32;
                case LiteralKind::String: return WValType::String;
                case LiteralKind::Null: return WValType::I64;
            }
        }
        if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
            return lookupVarType(id->name, localTypes);
        }
        if (auto* g = dynamic_cast<const GroupingExpr*>(e)) {
            return inferExprType(g->expression.get(), localTypes);
        }
        if (auto* u = dynamic_cast<const UnaryExpr*>(e)) {
            if (u->op == UnaryOp::LogicalNot) return WValType::I32;
            return inferExprType(u->operand.get(), localTypes);
        }
        if (auto* b = dynamic_cast<const BinaryExpr*>(e)) {
            switch (b->op) {
                case BinaryOp::Eq:
                case BinaryOp::Neq:
                case BinaryOp::Lt:
                case BinaryOp::Lte:
                case BinaryOp::Gt:
                case BinaryOp::Gte:
                case BinaryOp::And:
                case BinaryOp::Or:
                    return WValType::I32;
                default: {
                    WValType lt = inferExprType(b->left.get(), localTypes);
                    WValType rt = inferExprType(b->right.get(), localTypes);
                    if (lt == WValType::F64 || rt == WValType::F64) return WValType::F64;
                    return WValType::I64;
                }
            }
        }
        if (auto* a = dynamic_cast<const AssignExpr*>(e)) {
            return lookupVarType(a->name, localTypes);
        }
        if (auto* c = dynamic_cast<const CallExpr*>(e)) {
            if (auto* cid = dynamic_cast<const IdentifierExpr*>(c->callee.get())) {
                if (cid->name == "say" || cid->name == "print" || cid->name == "exit") {
                    return WValType::Void;
                }
                if (cid->name == "to_int") return WValType::I64;
                if (cid->name == "to_float" || cid->name == "sqrt" ||
                    cid->name == "floor" || cid->name == "ceil") {
                    return WValType::F64;
                }
                if (cid->name == "abs" || cid->name == "min" || cid->name == "max") {
                    for (const auto& a : c->args) {
                        if (inferExprType(a.get(), localTypes) == WValType::F64) {
                            return WValType::F64;
                        }
                    }
                    return WValType::I64;
                }
                auto fit = functions_.find(cid->name);
                if (fit != functions_.end()) return fit->second.ret;
            }
        }
        return WValType::I64;
    }

    void scanReturnTypes(const Stmt* s,
                         const std::unordered_map<std::string, WValType>& localTypes,
                         bool& hasValueReturn,
                         bool& hasFloat,
                         bool& hasString,
                         bool& hasBool,
                         bool& hasInt) const {
        if (!s) return;
        if (auto* r = dynamic_cast<const ReturnStmt*>(s)) {
            if (r->value) {
                hasValueReturn = true;
                WValType t = inferExprType(r->value.get(), localTypes);
                if (t == WValType::F64) hasFloat = true;
                else if (t == WValType::String) hasString = true;
                else if (t == WValType::I32) hasBool = true;
                else hasInt = true;
            }
            return;
        }
        if (auto* blk = dynamic_cast<const BlockStmt*>(s)) {
            for (const auto& st : blk->statements) {
                scanReturnTypes(st.get(), localTypes, hasValueReturn, hasFloat, hasString, hasBool, hasInt);
            }
        } else if (auto* ifs = dynamic_cast<const IfStmt*>(s)) {
            scanReturnTypes(ifs->thenBranch.get(), localTypes, hasValueReturn, hasFloat, hasString, hasBool, hasInt);
            scanReturnTypes(ifs->elseBranch.get(), localTypes, hasValueReturn, hasFloat, hasString, hasBool, hasInt);
        } else if (auto* ws = dynamic_cast<const WhileStmt*>(s)) {
            scanReturnTypes(ws->body.get(), localTypes, hasValueReturn, hasFloat, hasString, hasBool, hasInt);
        } else if (auto* fs = dynamic_cast<const ForStmt*>(s)) {
            scanReturnTypes(fs->body.get(), localTypes, hasValueReturn, hasFloat, hasString, hasBool, hasInt);
        }
    }

    WValType inferFunctionReturnType(const FnDeclStmt* fn, const std::vector<WValType>& paramTypes) const {
        std::unordered_map<std::string, WValType> localTypes;
        for (std::size_t i = 0; i < fn->paramDecls.size() && i < paramTypes.size(); ++i) {
            localTypes[fn->paramDecls[i].name] = paramTypes[i];
        }
        bool hasVal = false, hasFloat = false, hasStr = false, hasBool = false, hasInt = false;
        scanReturnTypes(fn->body.get(), localTypes, hasVal, hasFloat, hasStr, hasBool, hasInt);
        if (!hasVal) return WValType::Void;
        if (hasFloat) return WValType::F64;
        if (hasStr && !hasInt && !hasBool) return WValType::String;
        if (hasBool && !hasInt) return WValType::I32;
        return WValType::I64;
    }

    // ---- Scope helpers ----
    void pushScope() { scopes_.emplace_back(); }
    void popScope() { scopes_.pop_back(); }

    bool lookupVar(const std::string& name, WVarSlot& out) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto f = it->find(name);
            if (f != it->end()) { out = f->second; return true; }
        }
        auto g = globals_.find(name);
        if (g != globals_.end()) { out = g->second; return true; }
        return false;
    }

    void coerceTop(WValType actual, WValType target) {
        if (actual == target) return;
        if (actual == WValType::I64 && target == WValType::F64) {
            op(0xb9); // f64.convert_i64_s
        } else if (actual == WValType::F64 && target == WValType::I64) {
            op(0xb0); // i64.trunc_f64_s
        } else if (actual == WValType::I32 && target == WValType::I64) {
            op(0xad); // i64.extend_i32_u
        } else if (actual == WValType::I64 && target == WValType::I32) {
            opI64(0); op(0x52); // i64.ne (truthiness)
        } else if (actual == WValType::F64 && target == WValType::I32) {
            opF64(0.0); op(0x62); // f64.ne
        } else if (actual == WValType::I32 && target == WValType::F64) {
            op(0xb8); // f64.convert_i32_u
        } else if (actual == WValType::String && target == WValType::I32) {
            op(0xa7); // low 32 bits = len -> non-empty is truthy
            opI32(0); op(0x47); // i32.ne
        } else if (actual == WValType::Void && target == WValType::I64) {
            opI64(0);
        } else if (actual == WValType::Void && target == WValType::I32) {
            opI32(0);
        } else if (actual == WValType::Void && target == WValType::F64) {
            opF64(0.0);
        }
    }

    // ---- Function / Entry compilation ----
    bool compileFunctionBody(const FnDeclStmt* fn, const WFuncSig& sig) {
        auto& body = bodyForFuncIndex(sig.funcIndex);
        code_ = &body.code;
        curLocals_ = &body.locals;
        nextLocalIndex_ = static_cast<std::uint32_t>(sig.params.size());
        scopes_.clear();
        loopStack_.clear();
        controlDepth_ = 0;
        curReturnType_ = sig.ret;
        inEntryFunc_ = false;

        pushScope();
        for (std::size_t i = 0; i < fn->paramDecls.size(); ++i) {
            scopes_.back()[fn->paramDecls[i].name] = WVarSlot{
                false, static_cast<std::uint32_t>(i), sig.params[i], false
            };
        }

        if (fn->body) {
            for (const auto& st : fn->body->statements) {
                if (!emitStmt(st.get())) return false;
            }
        }
        popScope();

        // Ensure fallthrough return value if function returns non-void
        if (sig.ret == WValType::I32) opI32(0);
        else if (sig.ret == WValType::I64 || sig.ret == WValType::String) opI64(0);
        else if (sig.ret == WValType::F64) opF64(0.0);

        return !hasError_;
    }

    bool compileEntryBody(std::uint32_t entryFuncIdx, const std::vector<const Stmt*>& stmts) {
        auto& body = bodyForFuncIndex(entryFuncIdx);
        code_ = &body.code;
        curLocals_ = &body.locals;
        nextLocalIndex_ = 0;
        scopes_.clear();
        loopStack_.clear();
        controlDepth_ = 0;
        curReturnType_ = WValType::Void;
        inEntryFunc_ = true;

        for (const Stmt* st : stmts) {
            if (!emitStmt(st)) return false;
        }
        return !hasError_;
    }

    // ---- Statements ----
    bool emitStmt(const Stmt* s) {
        if (!s || hasError_) return !hasError_;
        if (auto* vd = dynamic_cast<const VarDeclStmt*>(s)) {
            if (inEntryFunc_ && scopes_.empty()) {
                // Already registered as top-level global
                WVarSlot slot = globals_.at(vd->name);
                if (vd->initializer) {
                    WValType t = emitExpr(vd->initializer.get());
                    if (hasError_) return false;
                    coerceTop(t, slot.type);
                    opU32(0x24, slot.index); // global.set
                }
                return true;
            }
            WValType vt = WValType::I64;
            if (vd->typeAnnot) {
                if (!mapTypeAnnotation(vd->typeAnnot.get(), vt, vd->location)) return false;
            } else if (vd->initializer) {
                std::unordered_map<std::string, WValType> lt;
                for (const auto& sc : scopes_) {
                    for (const auto& kv : sc) lt[kv.first] = kv.second.type;
                }
                vt = inferExprType(vd->initializer.get(), lt);
                if (vt == WValType::Void) vt = WValType::I64;
            }
            std::uint32_t lidx = allocLocal(encodeValType(vt));
            scopes_.back()[vd->name] = WVarSlot{false, lidx, vt, vd->isConst};
            if (vd->initializer) {
                WValType t = emitExpr(vd->initializer.get());
                if (hasError_) return false;
                coerceTop(t, vt);
                opU32(0x21, lidx); // local.set
            }
            return true;
        }
        if (auto* es = dynamic_cast<const ExprStmt*>(s)) {
            WValType t = emitExpr(es->expression.get());
            if (hasError_) return false;
            if (t != WValType::Void) op(0x1a); // drop
            return true;
        }
        if (auto* blk = dynamic_cast<const BlockStmt*>(s)) {
            pushScope();
            for (const auto& st : blk->statements) {
                if (!emitStmt(st.get())) { popScope(); return false; }
            }
            popScope();
            return true;
        }
        if (auto* ifs = dynamic_cast<const IfStmt*>(s)) {
            WValType ct = emitExpr(ifs->condition.get());
            if (hasError_) return false;
            coerceTop(ct, WValType::I32);
            op(0x04); op(WASM_TYPE_VOID);
            controlDepth_++;
            if (!emitStmt(ifs->thenBranch.get())) return false;
            if (ifs->elseBranch) {
                op(0x05); // else
                if (!emitStmt(ifs->elseBranch.get())) return false;
            }
            op(0x0b); // end if
            controlDepth_--;
            return true;
        }
        if (auto* ws = dynamic_cast<const WhileStmt*>(s)) {
            std::uint32_t breakTarget = controlDepth_;
            op(0x02); op(WASM_TYPE_VOID); controlDepth_++; // block $break
            std::uint32_t contTarget = controlDepth_;
            op(0x03); op(WASM_TYPE_VOID); controlDepth_++; // loop $cont

            WValType ct = emitExpr(ws->condition.get());
            if (hasError_) return false;
            coerceTop(ct, WValType::I32);
            op(0x45); // i32.eqz
            opU32(0x0d, controlDepth_ - breakTarget - 1); // br_if $break

            loopStack_.push_back({breakTarget, contTarget});
            if (!emitStmt(ws->body.get())) return false;
            loopStack_.pop_back();

            opU32(0x0c, controlDepth_ - contTarget - 1); // br $cont
            op(0x0b); controlDepth_--; // end loop
            op(0x0b); controlDepth_--; // end block
            return true;
        }
        if (auto* fs = dynamic_cast<const ForStmt*>(s)) {
            pushScope();
            if (fs->initializer) {
                if (!emitStmt(fs->initializer.get())) { popScope(); return false; }
            }
            std::uint32_t breakTarget = controlDepth_;
            op(0x02); op(WASM_TYPE_VOID); controlDepth_++; // block $break
            std::uint32_t loopTop = controlDepth_;
            op(0x03); op(WASM_TYPE_VOID); controlDepth_++; // loop $top

            if (fs->condition) {
                WValType ct = emitExpr(fs->condition.get());
                if (hasError_) { popScope(); return false; }
                coerceTop(ct, WValType::I32);
                op(0x45); // i32.eqz
                opU32(0x0d, controlDepth_ - breakTarget - 1); // br_if $break
            }

            std::uint32_t contTarget = controlDepth_;
            op(0x02); op(WASM_TYPE_VOID); controlDepth_++; // block $cont
            loopStack_.push_back({breakTarget, contTarget});
            if (!emitStmt(fs->body.get())) { popScope(); return false; }
            loopStack_.pop_back();
            op(0x0b); controlDepth_--; // end block $cont

            if (fs->increment) {
                WValType it = emitExpr(fs->increment.get());
                if (hasError_) { popScope(); return false; }
                if (it != WValType::Void) op(0x1a);
            }
            opU32(0x0c, controlDepth_ - loopTop - 1); // br $top
            op(0x0b); controlDepth_--; // end loop $top
            op(0x0b); controlDepth_--; // end block $break
            popScope();
            return true;
        }
        if (auto* ret = dynamic_cast<const ReturnStmt*>(s)) {
            if (inEntryFunc_) {
                if (options_.wasi && ret->value) {
                    WValType t = emitExpr(ret->value.get());
                    if (hasError_) return false;
                    coerceTop(t, WValType::I64);
                    op(0xa7); // i32.wrap_i64
                    opU32(0x10, fnProcExit_);
                }
                op(0x0f);
                return true;
            }
            if (ret->value) {
                WValType t = emitExpr(ret->value.get());
                if (hasError_) return false;
                if (curReturnType_ == WValType::Void) {
                    if (t != WValType::Void) op(0x1a);
                } else {
                    coerceTop(t, curReturnType_);
                }
            } else if (curReturnType_ != WValType::Void) {
                coerceTop(WValType::Void, curReturnType_);
            }
            op(0x0f); // return
            return true;
        }
        if (dynamic_cast<const BreakStmt*>(s)) {
            if (loopStack_.empty()) return setError(s->location, "'break' outside of loop.");
            std::uint32_t target = loopStack_.back().breakTarget;
            opU32(0x0c, controlDepth_ - target - 1);
            return true;
        }
        if (dynamic_cast<const ContinueStmt*>(s)) {
            if (loopStack_.empty()) return setError(s->location, "'continue' outside of loop.");
            std::uint32_t target = loopStack_.back().continueTarget;
            opU32(0x0c, controlDepth_ - target - 1);
            return true;
        }
        if (dynamic_cast<const ForInStmt*>(s)) {
            return setError(s->location, "'for..in' iteration is not supported by the WebAssembly target (use C-style 'for' or 'while').");
        }
        if (dynamic_cast<const TryStmt*>(s) || dynamic_cast<const ThrowStmt*>(s)) {
            return setError(s->location, "Exceptions (try/catch/throw) are not supported by the WebAssembly target.");
        }
        if (dynamic_cast<const FnDeclStmt*>(s)) {
            return setError(s->location, "Nested functions are not supported by the WebAssembly target.");
        }
        return setError(s->location, "Statement kind is not supported by the WebAssembly target.");
    }

    // ---- Expressions ----
    WValType emitExpr(const Expr* e) {
        if (!e || hasError_) return WValType::Void;

        if (auto* lit = dynamic_cast<const LiteralExpr*>(e)) {
            switch (lit->kind) {
                case LiteralKind::Int: opI64(lit->intValue); return WValType::I64;
                case LiteralKind::Float: opF64(lit->floatValue); return WValType::F64;
                case LiteralKind::Bool: opI32(lit->boolValue ? 1 : 0); return WValType::I32;
                case LiteralKind::Null: opI64(0); return WValType::I64;
                case LiteralKind::String: {
                    auto ref = internString(lit->stringValue);
                    opI64(packStringRef(ref.first, ref.second));
                    return WValType::String;
                }
            }
        }
        if (auto* id = dynamic_cast<const IdentifierExpr*>(e)) {
            WVarSlot slot;
            if (!lookupVar(id->name, slot)) {
                setError(id->location, "Undefined variable '" + id->name + "'.");
                return WValType::I64;
            }
            if (slot.isGlobal) opU32(0x23, slot.index); // global.get
            else opU32(0x20, slot.index);               // local.get
            return slot.type;
        }
        if (auto* g = dynamic_cast<const GroupingExpr*>(e)) {
            return emitExpr(g->expression.get());
        }
        if (auto* u = dynamic_cast<const UnaryExpr*>(e)) {
            WValType t = emitExpr(u->operand.get());
            if (hasError_) return WValType::I64;
            if (u->op == UnaryOp::Negate) {
                if (t == WValType::F64) { op(0x9a); return WValType::F64; }
                coerceTop(t, WValType::I64);
                // 0 - val
                std::uint32_t tmp = allocLocal(WASM_TYPE_I64);
                opU32(0x21, tmp); opI64(0); opU32(0x20, tmp); op(0x7d);
                return WValType::I64;
            }
            if (u->op == UnaryOp::LogicalNot) {
                coerceTop(t, WValType::I32);
                op(0x45); // i32.eqz
                return WValType::I32;
            }
        }
        if (auto* b = dynamic_cast<const BinaryExpr*>(e)) {
            if (b->op == BinaryOp::And) {
                WValType lt = emitExpr(b->left.get());
                if (hasError_) return WValType::I32;
                coerceTop(lt, WValType::I32);
                op(0x04); op(WASM_TYPE_I32);
                controlDepth_++;
                  WValType rt = emitExpr(b->right.get());
                  if (hasError_) return WValType::I32;
                  coerceTop(rt, WValType::I32);
                op(0x05);
                  opI32(0);
                op(0x0b);
                controlDepth_--;
                return WValType::I32;
            }
            if (b->op == BinaryOp::Or) {
                WValType lt = emitExpr(b->left.get());
                if (hasError_) return WValType::I32;
                coerceTop(lt, WValType::I32);
                op(0x04); op(WASM_TYPE_I32);
                controlDepth_++;
                  opI32(1);
                op(0x05);
                  WValType rt = emitExpr(b->right.get());
                  if (hasError_) return WValType::I32;
                  coerceTop(rt, WValType::I32);
                op(0x0b);
                controlDepth_--;
                return WValType::I32;
            }

            std::unordered_map<std::string, WValType> ltMap;
            for (const auto& sc : scopes_) {
                for (const auto& kv : sc) ltMap[kv.first] = kv.second.type;
            }
            WValType ltHint = inferExprType(b->left.get(), ltMap);
            WValType rtHint = inferExprType(b->right.get(), ltMap);

            if (ltHint == WValType::String || rtHint == WValType::String) {
                if (b->op == BinaryOp::Add) {
                    setError(b->location,
                             "Dynamic string concatenation is not supported by the WebAssembly MVP target (use separate print/say calls).");
                    return WValType::String;
                }
            }

            bool useFloat = (ltHint == WValType::F64 || rtHint == WValType::F64);
            WValType lt = emitExpr(b->left.get());
            if (hasError_) return WValType::I64;
            if (useFloat) coerceTop(lt, WValType::F64);
            else if (lt == WValType::I32 && (b->op != BinaryOp::Eq && b->op != BinaryOp::Neq)) coerceTop(lt, WValType::I64);
            else if (lt == WValType::I32 && rtHint != WValType::I32) coerceTop(lt, WValType::I64);

            WValType rt = emitExpr(b->right.get());
            if (hasError_) return WValType::I64;
            if (useFloat) coerceTop(rt, WValType::F64);
            else if (lt == WValType::I32 && rt == WValType::I32 && (b->op == BinaryOp::Eq || b->op == BinaryOp::Neq)) {
                op(b->op == BinaryOp::Eq ? 0x46 : 0x47);
                return WValType::I32;
            } else {
                coerceTop(rt, WValType::I64);
            }

            if (useFloat) {
                switch (b->op) {
                    case BinaryOp::Add: op(0xa0); return WValType::F64;
                    case BinaryOp::Sub: op(0xa1); return WValType::F64;
                    case BinaryOp::Mul: op(0xa2); return WValType::F64;
                    case BinaryOp::Div: op(0xa3); return WValType::F64;
                    case BinaryOp::Eq:  op(0x61); return WValType::I32;
                    case BinaryOp::Neq: op(0x62); return WValType::I32;
                    case BinaryOp::Lt:  op(0x63); return WValType::I32;
                    case BinaryOp::Gt:  op(0x64); return WValType::I32;
                    case BinaryOp::Lte: op(0x65); return WValType::I32;
                    case BinaryOp::Gte: op(0x66); return WValType::I32;
                    case BinaryOp::Mod:
                        setError(b->location, "Floating-point modulo is not supported by the WebAssembly target.");
                        return WValType::F64;
                    default: break;
                }
            } else {
                switch (b->op) {
                    case BinaryOp::Add: op(0x7c); return WValType::I64;
                    case BinaryOp::Sub: op(0x7d); return WValType::I64;
                    case BinaryOp::Mul: op(0x7e); return WValType::I64;
                    case BinaryOp::Div: op(0x7f); return WValType::I64; // i64.div_s
                    case BinaryOp::Mod: op(0x81); return WValType::I64; // i64.rem_s
                    case BinaryOp::Eq:  op(0x51); return WValType::I32;
                    case BinaryOp::Neq: op(0x52); return WValType::I32;
                    case BinaryOp::Lt:  op(0x53); return WValType::I32;
                    case BinaryOp::Gt:  op(0x55); return WValType::I32;
                    case BinaryOp::Lte: op(0x57); return WValType::I32;
                    case BinaryOp::Gte: op(0x59); return WValType::I32;
                    default: break;
                }
            }
        }
        if (auto* a = dynamic_cast<const AssignExpr*>(e)) {
            WVarSlot slot;
            if (!lookupVar(a->name, slot)) {
                setError(a->location, "Undefined variable '" + a->name + "'.");
                return WValType::I64;
            }
            if (slot.isConst) {
                setError(a->location, "Cannot reassign constant '" + a->name + "'.");
                return slot.type;
            }
            if (a->op == AssignOp::Assign) {
                WValType vt = emitExpr(a->value.get());
                if (hasError_) return slot.type;
                coerceTop(vt, slot.type);
            } else {
                if (slot.isGlobal) opU32(0x23, slot.index);
                else opU32(0x20, slot.index);
                WValType vt = emitExpr(a->value.get());
                if (hasError_) return slot.type;
                coerceTop(vt, slot.type);
                if (slot.type == WValType::F64) {
                    switch (a->op) {
                        case AssignOp::AddAssign: op(0xa0); break;
                        case AssignOp::SubAssign: op(0xa1); break;
                        case AssignOp::MulAssign: op(0xa2); break;
                        case AssignOp::DivAssign: op(0xa3); break;
                        default: break;
                    }
                } else {
                    switch (a->op) {
                        case AssignOp::AddAssign: op(0x7c); break;
                        case AssignOp::SubAssign: op(0x7d); break;
                        case AssignOp::MulAssign: op(0x7e); break;
                        case AssignOp::DivAssign: op(0x7f); break;
                        default: break;
                    }
                }
            }
            // Assignment expression evaluates to assigned value
            if (slot.isGlobal) {
                opU32(0x24, slot.index);
                opU32(0x23, slot.index);
            } else {
                opU32(0x22, slot.index); // local.tee
            }
            return slot.type;
        }
        if (auto* c = dynamic_cast<const CallExpr*>(e)) {
            auto* cid = dynamic_cast<const IdentifierExpr*>(c->callee.get());
            if (!cid) {
                setError(c->location, "Indirect/first-class calls are not supported by the WebAssembly target.");
                return WValType::I64;
            }
            if (cid->name == "say" || cid->name == "print") {
                if (!options_.wasi) {
                    setError(c->location, "'" + cid->name + "()' requires WASI target (use wasm32-wasi).");
                    return WValType::Void;
                }
                for (std::size_t i = 0; i < c->args.size(); ++i) {
                    if (i > 0 && cid->name == "say") {
                        auto sp = internString(" ");
                        opI32(static_cast<std::int32_t>(sp.first));
                        opI32(static_cast<std::int32_t>(sp.second));
                        opU32(0x10, fnWrite_);
                    }
                    WValType at = emitExpr(c->args[i].get());
                    if (hasError_) return WValType::Void;
                    switch (at) {
                        case WValType::String: opU32(0x10, fnPrintStr_); break;
                        case WValType::F64:    opU32(0x10, fnPrintF64_); break;
                        case WValType::I32:    opU32(0x10, fnPrintBool_); break;
                        case WValType::I64:    opU32(0x10, fnPrintI64_); break;
                        case WValType::Void: {
                            auto nr = internString("null");
                            opI32(static_cast<std::int32_t>(nr.first));
                            opI32(static_cast<std::int32_t>(nr.second));
                            opU32(0x10, fnWrite_);
                            break;
                        }
                    }
                }
                if (cid->name == "say") {
                    auto nl = internString("\n");
                    opI32(static_cast<std::int32_t>(nl.first));
                    opI32(static_cast<std::int32_t>(nl.second));
                    opU32(0x10, fnWrite_);
                }
                return WValType::Void;
            }
            if (cid->name == "exit") {
                if (!options_.wasi) {
                    setError(c->location, "'exit()' requires WASI target (use wasm32-wasi).");
                    return WValType::Void;
                }
                if (c->args.empty()) {
                    opI32(0);
                } else {
                    WValType at = emitExpr(c->args[0].get());
                    if (hasError_) return WValType::Void;
                    coerceTop(at, WValType::I64);
                    op(0xa7); // i32.wrap_i64
                }
                opU32(0x10, fnProcExit_);
                op(0x00); // unreachable
                return WValType::Void;
            }
            if (cid->name == "to_int" && c->args.size() == 1) {
                WValType at = emitExpr(c->args[0].get());
                if (hasError_) return WValType::I64;
                coerceTop(at, WValType::I64);
                return WValType::I64;
            }
            if (cid->name == "to_float" && c->args.size() == 1) {
                WValType at = emitExpr(c->args[0].get());
                if (hasError_) return WValType::F64;
                coerceTop(at, WValType::F64);
                return WValType::F64;
            }
            if (cid->name == "sqrt" && c->args.size() == 1) {
                WValType at = emitExpr(c->args[0].get());
                if (hasError_) return WValType::F64;
                coerceTop(at, WValType::F64);
                op(0x9f); // f64.sqrt
                return WValType::F64;
            }
            if (cid->name == "floor" && c->args.size() == 1) {
                WValType at = emitExpr(c->args[0].get());
                if (hasError_) return WValType::F64;
                coerceTop(at, WValType::F64);
                op(0x9c); // f64.floor
                return WValType::F64;
            }
            if (cid->name == "ceil" && c->args.size() == 1) {
                WValType at = emitExpr(c->args[0].get());
                if (hasError_) return WValType::F64;
                coerceTop(at, WValType::F64);
                op(0x9b); // f64.ceil
                return WValType::F64;
            }
            if (cid->name == "abs" && c->args.size() == 1) {
                WValType at = emitExpr(c->args[0].get());
                if (hasError_) return WValType::I64;
                if (at == WValType::F64) { op(0x99); return WValType::F64; }
                coerceTop(at, WValType::I64);
                std::uint32_t tmp = allocLocal(WASM_TYPE_I64);
                opU32(0x22, tmp);
                opI64(0); op(0x53); // lt_s
                op(0x04); op(WASM_TYPE_I64); controlDepth_++;
                  opI64(0); opU32(0x20, tmp); op(0x7d);
                op(0x05);
                  opU32(0x20, tmp);
                op(0x0b); controlDepth_--;
                return WValType::I64;
            }
            if ((cid->name == "min" || cid->name == "max") && c->args.size() == 2) {
                bool isMin = (cid->name == "min");
                std::unordered_map<std::string, WValType> ltMap;
                for (const auto& sc : scopes_) {
                    for (const auto& kv : sc) ltMap[kv.first] = kv.second.type;
                }
                bool useF = inferExprType(c->args[0].get(), ltMap) == WValType::F64 ||
                            inferExprType(c->args[1].get(), ltMap) == WValType::F64;
                if (useF) {
                    WValType t0 = emitExpr(c->args[0].get()); coerceTop(t0, WValType::F64);
                    WValType t1 = emitExpr(c->args[1].get()); coerceTop(t1, WValType::F64);
                    op(isMin ? 0xa4 : 0xa5); // f64.min / f64.max
                    return WValType::F64;
                }
                std::uint32_t aLoc = allocLocal(WASM_TYPE_I64);
                std::uint32_t bLoc = allocLocal(WASM_TYPE_I64);
                WValType t0 = emitExpr(c->args[0].get()); coerceTop(t0, WValType::I64); opU32(0x21, aLoc);
                WValType t1 = emitExpr(c->args[1].get()); coerceTop(t1, WValType::I64); opU32(0x21, bLoc);
                opU32(0x20, aLoc); opU32(0x20, bLoc); op(isMin ? 0x53 : 0x55);
                op(0x04); op(WASM_TYPE_I64); controlDepth_++;
                  opU32(0x20, aLoc);
                op(0x05);
                  opU32(0x20, bLoc);
                op(0x0b); controlDepth_--;
                return WValType::I64;
            }

            auto fit = functions_.find(cid->name);
            if (fit == functions_.end()) {
                setError(c->location, "Unknown or unsupported function '" + cid->name + "' for WebAssembly target.");
                return WValType::I64;
            }
            const WFuncSig& sig = fit->second;
            if (c->args.size() != sig.params.size()) {
                setError(c->location, "Function '" + cid->name + "' expects " +
                                          std::to_string(sig.params.size()) + " argument(s), got " +
                                          std::to_string(c->args.size()) + ".");
                return sig.ret;
            }
            for (std::size_t i = 0; i < c->args.size(); ++i) {
                WValType at = emitExpr(c->args[i].get());
                if (hasError_) return sig.ret;
                coerceTop(at, sig.params[i]);
            }
            opU32(0x10, sig.funcIndex);
            return sig.ret;
        }
        if (dynamic_cast<const ArrayExpr*>(e) || dynamic_cast<const DictExpr*>(e) ||
            dynamic_cast<const TupleExpr*>(e) || dynamic_cast<const StructInitExpr*>(e)) {
            setError(e->location, "Heap-allocated collections and structs are not supported by the WebAssembly MVP target.");
            return WValType::I64;
        }
        if (dynamic_cast<const FnExpr*>(e)) {
            setError(e->location, "Closures and anonymous functions are not supported by the WebAssembly target.");
            return WValType::I64;
        }
        if (dynamic_cast<const MatchExpr*>(e)) {
            setError(e->location, "'match' expressions are not supported by the WebAssembly MVP target.");
            return WValType::I64;
        }
        if (dynamic_cast<const YieldExpr*>(e) || dynamic_cast<const AwaitExpr*>(e)) {
            setError(e->location, "Async/await and generators are not supported by the WebAssembly target.");
            return WValType::I64;
        }
        setError(e->location, "Expression kind is not supported by the WebAssembly target.");
        return WValType::I64;
    }
};

// ============================================================================
// Host Node.js WebAssembly + node:wasi executor (zero shell!)
// ============================================================================

std::string findWasmRunnerScript() {
    std::vector<std::string> candidates;
    candidates.push_back("scripts/run_wasm.mjs");
    std::string exeDir = currentExecutableDir();
    if (!exeDir.empty()) {
        candidates.push_back(exeDir + "/scripts/run_wasm.mjs");
        candidates.push_back(exeDir + "/../scripts/run_wasm.mjs");
        candidates.push_back(exeDir + "/../../scripts/run_wasm.mjs");
    }
    for (const auto& c : candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(c, ec)) {
            return std::filesystem::weakly_canonical(c, ec).generic_string();
        }
    }
    return {};
}

#if (defined(__unix__) || defined(__APPLE__)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__)
void drainFdNonBlocking(int fd, std::string& out, bool& eof) {
    char buf[4096];
    for (;;) {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n > 0) {
            out.append(buf, static_cast<std::size_t>(n));
            if (out.size() > 4ULL * 1024ULL * 1024ULL) {
                eof = true;
                return;
            }
        } else if (n == 0) {
            eof = true;
            return;
        } else {
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            eof = true;
            return;
        }
    }
}
#endif

} // namespace

WasmCompileResult compileMuzSourceToWasm(const std::string& source,
                                         const std::string& filename,
                                         const WasmCompileOptions& options) {
    WasmCompileResult res;
    DiagnosticEngine diag;
    Lexer lexer(source, filename, diag);
    auto tokens = lexer.tokenize();
    if (diag.hasErrors()) {
        res.error = diag.diagnostics().front().format();
        return res;
    }
    Parser parser(std::move(tokens), diag);
    Program prog = parser.parse();
    if (diag.hasErrors()) {
        res.error = diag.diagnostics().front().format();
        return res;
    }
    WasmCodegen gen(prog, options);
    return gen.compile();
}

WasmCompileResult compileMuzFileToWasm(const std::string& inputPath,
                                       const WasmCompileOptions& options) {
    std::string ioErr;
    std::string source = readFileBytes(inputPath, ioErr);
    if (!ioErr.empty()) {
        WasmCompileResult r;
        r.error = ioErr;
        return r;
    }
    return compileMuzSourceToWasm(source, inputPath, options);
}

WasmModuleInfo inspectWasmModule(const std::vector<std::uint8_t>& bytes) {
    WasmModuleInfo info;
    info.sizeBytes = bytes.size();
    if (bytes.size() < 8) {
        info.error = "WASM binary too short (minimum 8 bytes for magic and version header).";
        return info;
    }
    if (bytes[0] != 0x00 || bytes[1] != 0x61 || bytes[2] != 0x73 || bytes[3] != 0x6d) {
        info.error = "Invalid WebAssembly magic header (expected \\0asm).";
        return info;
    }
    std::uint32_t ver = static_cast<std::uint32_t>(bytes[4]) |
                        (static_cast<std::uint32_t>(bytes[5]) << 8) |
                        (static_cast<std::uint32_t>(bytes[6]) << 16) |
                        (static_cast<std::uint32_t>(bytes[7]) << 24);
    info.version = ver;
    if (ver != 1) {
        info.error = "Unsupported WebAssembly binary version: " + std::to_string(ver) + " (expected 1).";
        return info;
    }

    std::string raw(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    info.sha256 = sha256Hex(raw);

    std::size_t pos = 8;
    int lastNonCustomSection = -1;
    std::size_t codeCount = 0;

    while (pos < bytes.size()) {
        std::uint8_t id = bytes[pos++];
        if (id > 11) {
            info.error = "Unknown WebAssembly section id: " + std::to_string(id) + ".";
            return info;
        }
        if (id != WASM_SECTION_CUSTOM) {
            if (static_cast<int>(id) <= lastNonCustomSection) {
                info.error = "Out-of-order or duplicate WebAssembly section: " + sectionName(id) + ".";
                return info;
            }
            lastNonCustomSection = static_cast<int>(id);
        }
        std::uint32_t secSize = 0;
        if (!readU32Leb(bytes, pos, secSize)) {
            info.error = "Malformed LEB128 section size.";
            return info;
        }
        std::size_t secStart = pos;
        std::size_t secEnd = pos + secSize;
        if (secEnd > bytes.size()) {
            info.error = "Truncated WebAssembly section '" + sectionName(id) + "'.";
            return info;
        }
        info.sections.push_back({id, sectionName(id), secStart, secSize});

        std::size_t sp = secStart;
        std::uint32_t count = 0;
        if (id == WASM_SECTION_TYPE) {
            if (!readU32Leb(bytes, sp, count)) { info.error = "Invalid type section count."; return info; }
            info.typeCount = count;
        } else if (id == WASM_SECTION_IMPORT) {
            if (!readU32Leb(bytes, sp, count)) { info.error = "Invalid import section count."; return info; }
            for (std::uint32_t i = 0; i < count; ++i) {
                std::string mod, field;
                if (!readWasmName(bytes, sp, secEnd, mod) || !readWasmName(bytes, sp, secEnd, field)) {
                    info.error = "Truncated import entry.";
                    return info;
                }
                if (sp >= secEnd) { info.error = "Missing import descriptor kind."; return info; }
                std::uint8_t kind = bytes[sp++];
                info.imports.push_back({mod, field, externKindName(kind)});
                if (kind == 0) {
                    std::uint32_t ti = 0;
                    if (!readU32Leb(bytes, sp, ti)) { info.error = "Invalid imported function type index."; return info; }
                } else if (kind == 1) {
                    if (sp + 1 >= secEnd) { info.error = "Truncated table import."; return info; }
                    sp++;
                    std::uint8_t flags = bytes[sp++];
                    std::uint32_t dummy = 0;
                    if (!readU32Leb(bytes, sp, dummy)) { info.error = "Invalid table min."; return info; }
                    if ((flags & 1) && !readU32Leb(bytes, sp, dummy)) { info.error = "Invalid table max."; return info; }
                } else if (kind == 2) {
                    if (sp >= secEnd) { info.error = "Truncated memory import."; return info; }
                    std::uint8_t flags = bytes[sp++];
                    std::uint32_t mn = 0, mx = 0;
                    if (!readU32Leb(bytes, sp, mn)) { info.error = "Invalid memory import min."; return info; }
                    if ((flags & 1) && !readU32Leb(bytes, sp, mx)) { info.error = "Invalid memory import max."; return info; }
                    info.hasMemory = true;
                    info.memoryMinPages = mn;
                    info.memoryHasMax = (flags & 1) != 0;
                    info.memoryMaxPages = mx;
                } else if (kind == 3) {
                    if (sp + 2 > secEnd) { info.error = "Truncated global import."; return info; }
                    sp += 2;
                } else {
                    info.error = "Invalid import kind: " + std::to_string(kind);
                    return info;
                }
            }
        } else if (id == WASM_SECTION_FUNCTION) {
            if (!readU32Leb(bytes, sp, count)) { info.error = "Invalid function section count."; return info; }
            info.functionCount = count;
        } else if (id == WASM_SECTION_MEMORY) {
            if (!readU32Leb(bytes, sp, count)) { info.error = "Invalid memory section count."; return info; }
            if (count > 0) {
                if (sp >= secEnd) { info.error = "Truncated memory limits."; return info; }
                std::uint8_t flags = bytes[sp++];
                std::uint32_t mn = 0, mx = 0;
                if (!readU32Leb(bytes, sp, mn)) { info.error = "Invalid memory min pages."; return info; }
                info.hasMemory = true;
                info.memoryMinPages = mn;
                if (flags & 1) {
                    if (!readU32Leb(bytes, sp, mx)) { info.error = "Invalid memory max pages."; return info; }
                    if (mx < mn) { info.error = "Memory max pages less than min pages."; return info; }
                    info.memoryHasMax = true;
                    info.memoryMaxPages = mx;
                }
            }
        } else if (id == WASM_SECTION_GLOBAL) {
            if (!readU32Leb(bytes, sp, count)) { info.error = "Invalid global section count."; return info; }
            info.globalCount = count;
        } else if (id == WASM_SECTION_EXPORT) {
            if (!readU32Leb(bytes, sp, count)) { info.error = "Invalid export section count."; return info; }
            for (std::uint32_t i = 0; i < count; ++i) {
                std::string name;
                if (!readWasmName(bytes, sp, secEnd, name)) { info.error = "Truncated export name."; return info; }
                if (sp >= secEnd) { info.error = "Missing export kind."; return info; }
                std::uint8_t kind = bytes[sp++];
                std::uint32_t idx = 0;
                if (!readU32Leb(bytes, sp, idx)) { info.error = "Invalid export index."; return info; }
                info.exports.push_back({name, externKindName(kind), idx});
            }
        } else if (id == WASM_SECTION_CODE) {
            if (!readU32Leb(bytes, sp, count)) { info.error = "Invalid code section count."; return info; }
            codeCount = count;
        } else if (id == WASM_SECTION_DATA) {
            if (!readU32Leb(bytes, sp, count)) { info.error = "Invalid data section count."; return info; }
            info.dataSegmentCount = count;
        }

        pos = secEnd;
    }

    if (info.functionCount != codeCount) {
        info.error = "Function section count (" + std::to_string(info.functionCount) +
                     ") does not match code section count (" + std::to_string(codeCount) + ").";
        return info;
    }

    info.valid = true;
    return info;
}

WasmModuleInfo inspectWasmFile(const std::string& wasmPath) {
    std::string err;
    std::string data = readFileBytes(wasmPath, err);
    if (!err.empty()) {
        WasmModuleInfo info;
        info.error = err;
        return info;
    }
    std::vector<std::uint8_t> bytes(data.begin(), data.end());
    return inspectWasmModule(bytes);
}

bool validateWasmModule(const std::vector<std::uint8_t>& wasmBytes, std::string& outError) {
    auto info = inspectWasmModule(wasmBytes);
    if (!info.valid) {
        outError = info.error;
        return false;
    }
    return true;
}

bool isWasmRuntimeAvailable(std::string& outRuntimeName) {
    std::string nodePath = findExecutableInPath("node");
    std::string runner = findWasmRunnerScript();
    if (!nodePath.empty() && !runner.empty()) {
        outRuntimeName = "node-wasi (" + nodePath + ")";
        return true;
    }
    outRuntimeName.clear();
    return false;
}

WasmRunResult runWasmFile(const std::string& wasmPath, const WasmRunOptions& options) {
    WasmRunResult res;
    auto t0 = std::chrono::steady_clock::now();

    std::string nodePath = findExecutableInPath("node");
    if (nodePath.empty()) {
        res.error = "No WebAssembly runtime found on host (node binary not in PATH).";
        return res;
    }
    std::string runnerScript = findWasmRunnerScript();
    if (runnerScript.empty()) {
        res.error = "WASM runtime helper scripts/run_wasm.mjs not found.";
        return res;
    }

    // Validate binary before spawning executor
    auto info = inspectWasmFile(wasmPath);
    if (!info.valid) {
        res.error = "WASM validation failed: " + info.error;
        return res;
    }

    res.runtimeName = "node-wasi";

#if (defined(__unix__) || defined(__APPLE__)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__)
    std::vector<std::string> argvStr;
    argvStr.push_back(nodePath);
    argvStr.push_back("--disable-warning=ExperimentalWarning");
    argvStr.push_back(runnerScript);
    argvStr.push_back(wasmPath);
    argvStr.push_back("--max-memory-pages");
    argvStr.push_back(std::to_string(options.maxMemoryPages));
    if (!options.exportName.empty()) {
        argvStr.push_back("--export");
        argvStr.push_back(options.exportName);
        for (const auto& a : options.args) {
            argvStr.push_back("--arg");
            argvStr.push_back(a);
        }
    } else if (!options.args.empty()) {
        argvStr.push_back("--");
        for (const auto& a : options.args) {
            argvStr.push_back(a);
        }
    }

    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};
    if (::pipe(outPipe) != 0 || ::pipe(errPipe) != 0) {
        if (outPipe[0] >= 0) ::close(outPipe[0]);
        if (outPipe[1] >= 0) ::close(outPipe[1]);
        if (errPipe[0] >= 0) ::close(errPipe[0]);
        if (errPipe[1] >= 0) ::close(errPipe[1]);
        res.error = "Failed to create pipes for WASM runtime execution.";
        return res;
    }

    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(outPipe[0]); ::close(outPipe[1]);
        ::close(errPipe[0]); ::close(errPipe[1]);
        res.error = "Failed to fork WASM runtime process.";
        return res;
    }

    if (pid == 0) {
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        ::close(outPipe[0]); ::close(outPipe[1]);
        ::close(errPipe[0]); ::close(errPipe[1]);
        int devNull = ::open("/dev/null", O_RDONLY);
        if (devNull >= 0) {
            ::dup2(devNull, STDIN_FILENO);
            ::close(devNull);
        }
        std::vector<char*> argv;
        argv.reserve(argvStr.size() + 1);
        for (auto& s : argvStr) argv.push_back(s.data());
        argv.push_back(nullptr);
        ::execv(nodePath.c_str(), argv.data());
        ::_exit(127);
    }

    ::close(outPipe[1]);
    ::close(errPipe[1]);
    ::fcntl(outPipe[0], F_SETFL, O_NONBLOCK);
    ::fcntl(errPipe[0], F_SETFL, O_NONBLOCK);

    bool outEof = false, errEof = false;
    bool timedOut = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(options.timeoutMs);

    while (!outEof || !errEof) {
        auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            timedOut = true;
            ::kill(pid, SIGKILL);
            break;
        }
        int remainingMs = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        if (remainingMs < 1) remainingMs = 1;
        if (remainingMs > 100) remainingMs = 100;

        struct pollfd fds[2];
        int nfds = 0;
        if (!outEof) fds[nfds++] = {outPipe[0], POLLIN, 0};
        if (!errEof) fds[nfds++] = {errPipe[0], POLLIN, 0};
        int pr = ::poll(fds, static_cast<nfds_t>(nfds), remainingMs);
        if (pr > 0) {
            if (!outEof) drainFdNonBlocking(outPipe[0], res.stdoutText, outEof);
            if (!errEof) drainFdNonBlocking(errPipe[0], res.stderrText, errEof);
        }
    }

    ::close(outPipe[0]);
    ::close(errPipe[0]);

    int status = 0;
    ::waitpid(pid, &status, 0);

    auto t1 = std::chrono::steady_clock::now();
    res.durationMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    if (timedOut) {
        res.exitCode = -1;
        res.error = "WASM execution timed out after " + std::to_string(options.timeoutMs) + " ms.";
        return res;
    }

    if (WIFEXITED(status)) {
        res.exitCode = WEXITSTATUS(status);
        res.ok = true;
        if (!options.exportName.empty() && res.exitCode == 0) {
            std::string trimmed = res.stdoutText;
            while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r')) {
                trimmed.pop_back();
            }
            res.returnValue = trimmed;
        }
        if (res.exitCode != 0 && !res.stderrText.empty()) {
            res.error = res.stderrText;
        }
    } else if (WIFSIGNALED(status)) {
        res.exitCode = 128 + WTERMSIG(status);
        res.error = "WASM runtime terminated by signal " + std::to_string(WTERMSIG(status)) + ".";
    } else {
        res.exitCode = -1;
        res.error = "WASM runtime exited abnormally.";
    }
    return res;
#elif defined(_WIN32)
    auto quoteWinArg = [](const std::string& arg) -> std::string {
        bool needQuotes = arg.empty() || arg.find_first_of(" \t\n\v\"") != std::string::npos;
        if (!needQuotes) return arg;
        std::string out = "\"";
        std::size_t backslashes = 0;
        for (char c : arg) {
            if (c == '\\') {
                ++backslashes;
            } else if (c == '"') {
                out.append(backslashes * 2 + 1, '\\');
                out.push_back('"');
                backslashes = 0;
            } else {
                out.append(backslashes, '\\');
                backslashes = 0;
                out.push_back(c);
            }
        }
        out.append(backslashes * 2, '\\');
        out.push_back('"');
        return out;
    };

    std::vector<std::string> argvStr;
    argvStr.push_back(nodePath);
    argvStr.push_back("--disable-warning=ExperimentalWarning");
    argvStr.push_back(runnerScript);
    argvStr.push_back(wasmPath);
    argvStr.push_back("--max-memory-pages");
    argvStr.push_back(std::to_string(options.maxMemoryPages));
    if (!options.exportName.empty()) {
        argvStr.push_back("--export");
        argvStr.push_back(options.exportName);
        for (const auto& a : options.args) {
            argvStr.push_back("--arg");
            argvStr.push_back(a);
        }
    } else if (!options.args.empty()) {
        argvStr.push_back("--");
        for (const auto& a : options.args) {
            argvStr.push_back(a);
        }
    }
    std::string cmdLine;
    for (std::size_t i = 0; i < argvStr.size(); ++i) {
        if (i > 0) cmdLine.push_back(' ');
        cmdLine += quoteWinArg(argvStr[i]);
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE outRead = nullptr, outWrite = nullptr;
    HANDLE errRead = nullptr, errWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0) || !CreatePipe(&errRead, &errWrite, &sa, 0)) {
        if (outRead) CloseHandle(outRead);
        if (outWrite) CloseHandle(outWrite);
        if (errRead) CloseHandle(errRead);
        if (errWrite) CloseHandle(errWrite);
        res.error = "Failed to create pipes for WASM runtime execution.";
        return res;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = outWrite;
    si.hStdError = errWrite;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    std::vector<char> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back('\0');
    BOOL ok = CreateProcessA(nodePath.c_str(), mutableCmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(outWrite);
    CloseHandle(errWrite);
    if (!ok) {
        CloseHandle(outRead);
        CloseHandle(errRead);
        res.error = "Failed to launch Node.js WASM runtime (CreateProcessA error " +
                    std::to_string(GetLastError()) + ").";
        return res;
    }

    auto drainPipeAvailable = [](HANDLE h, std::string& dst) {
        DWORD avail = 0;
        char buf[4096];
        while (PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD toRead = avail < sizeof(buf) ? avail : static_cast<DWORD>(sizeof(buf));
            DWORD got = 0;
            if (!ReadFile(h, buf, toRead, &got, nullptr) || got == 0) break;
            dst.append(buf, static_cast<std::size_t>(got));
        }
    };

    bool timedOut = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(options.timeoutMs);
    for (;;) {
        drainPipeAvailable(outRead, res.stdoutText);
        drainPipeAvailable(errRead, res.stderrText);
        DWORD waitRc = WaitForSingleObject(pi.hProcess, 25);
        if (waitRc == WAIT_OBJECT_0) {
            drainPipeAvailable(outRead, res.stdoutText);
            drainPipeAvailable(errRead, res.stderrText);
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timedOut = true;
            TerminateProcess(pi.hProcess, 137);
            WaitForSingleObject(pi.hProcess, 1000);
            drainPipeAvailable(outRead, res.stdoutText);
            drainPipeAvailable(errRead, res.stderrText);
            break;
        }
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(outRead);
    CloseHandle(errRead);

    auto t1 = std::chrono::steady_clock::now();
    res.durationMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

    if (timedOut) {
        res.exitCode = -1;
        res.error = "WASM execution timed out after " + std::to_string(options.timeoutMs) + " ms.";
        return res;
    }

    res.exitCode = static_cast<int>(exitCode);
    res.ok = true;
    if (!options.exportName.empty() && res.exitCode == 0) {
        std::string trimmed = res.stdoutText;
        while (!trimmed.empty() && (trimmed.back() == '\n' || trimmed.back() == '\r')) {
            trimmed.pop_back();
        }
        res.returnValue = trimmed;
    }
    if (res.exitCode != 0 && !res.stderrText.empty()) {
        res.error = res.stderrText;
    }
    return res;
#else
    (void)t0;
    (void)options;
    res.error = "Direct WASM subprocess execution requires POSIX fork/exec or Windows CreateProcess on this build; run scripts/run_wasm.mjs directly.";
    return res;
#endif
}

WasmRunResult runWasmBytes(const std::vector<std::uint8_t>& wasmBytes, const WasmRunOptions& options) {
    WasmRunResult res;
    std::string tempDir, err;
    if (!createSafeTempDirectory("muz-wasm-", tempDir, err)) {
        res.error = "Failed to create temp dir for WASM execution: " + err;
        return res;
    }
    std::string wasmPath = tempDir + "/module.wasm";
    {
        std::ofstream ofs(wasmPath, std::ios::binary);
        if (!ofs) {
            std::error_code ec;
            std::filesystem::remove_all(tempDir, ec);
            res.error = "Failed to write temporary WASM file.";
            return res;
        }
        ofs.write(reinterpret_cast<const char*>(wasmBytes.data()),
                  static_cast<std::streamsize>(wasmBytes.size()));
    }
    res = runWasmFile(wasmPath, options);
    std::error_code ec;
    std::filesystem::remove_all(tempDir, ec);
    return res;
}

std::string wasmCompileResultToJson(const WasmCompileResult& res) {
    std::ostringstream oss;
    oss << "{";
    oss << "\"ok\":" << (res.ok ? "true" : "false") << ",";
    oss << "\"sizeBytes\":" << res.wasmBytes.size() << ",";
    oss << "\"sha256\":\"" << escapeJson(res.sha256) << "\",";
    oss << "\"functionCount\":" << res.functionCount << ",";
    oss << "\"globalCount\":" << res.globalCount << ",";
    oss << "\"dataBytes\":" << res.dataBytes << ",";
    oss << "\"usesWasi\":" << (res.usesWasi ? "true" : "false") << ",";
    oss << "\"imports\":[";
    for (std::size_t i = 0; i < res.imports.size(); ++i) {
        if (i) oss << ",";
        oss << "\"" << escapeJson(res.imports[i]) << "\"";
    }
    oss << "],\"exports\":[";
    for (std::size_t i = 0; i < res.exports.size(); ++i) {
        if (i) oss << ",";
        oss << "\"" << escapeJson(res.exports[i]) << "\"";
    }
    oss << "],\"warnings\":[";
    for (std::size_t i = 0; i < res.warnings.size(); ++i) {
        if (i) oss << ",";
        oss << "\"" << escapeJson(res.warnings[i]) << "\"";
    }
    oss << "],\"error\":\"" << escapeJson(res.error) << "\"}";
    return oss.str();
}

std::string wasmModuleInfoToJson(const WasmModuleInfo& info) {
    std::ostringstream oss;
    oss << "{";
    oss << "\"valid\":" << (info.valid ? "true" : "false") << ",";
    oss << "\"sizeBytes\":" << info.sizeBytes << ",";
    oss << "\"sha256\":\"" << escapeJson(info.sha256) << "\",";
    oss << "\"version\":" << info.version << ",";
    oss << "\"hasMemory\":" << (info.hasMemory ? "true" : "false") << ",";
    oss << "\"memoryMinPages\":" << info.memoryMinPages << ",";
    oss << "\"memoryHasMax\":" << (info.memoryHasMax ? "true" : "false") << ",";
    oss << "\"memoryMaxPages\":" << info.memoryMaxPages << ",";
    oss << "\"typeCount\":" << info.typeCount << ",";
    oss << "\"functionCount\":" << info.functionCount << ",";
    oss << "\"globalCount\":" << info.globalCount << ",";
    oss << "\"dataSegmentCount\":" << info.dataSegmentCount << ",";
    oss << "\"sections\":[";
    for (std::size_t i = 0; i < info.sections.size(); ++i) {
        if (i) oss << ",";
        const auto& s = info.sections[i];
        oss << "{\"id\":" << static_cast<int>(s.id)
            << ",\"name\":\"" << escapeJson(s.name)
            << "\",\"offset\":" << s.offset
            << ",\"size\":" << s.size << "}";
    }
    oss << "],\"imports\":[";
    for (std::size_t i = 0; i < info.imports.size(); ++i) {
        if (i) oss << ",";
        const auto& im = info.imports[i];
        oss << "{\"module\":\"" << escapeJson(im.module)
            << "\",\"field\":\"" << escapeJson(im.field)
            << "\",\"kind\":\"" << escapeJson(im.kind) << "\"}";
    }
    oss << "],\"exports\":[";
    for (std::size_t i = 0; i < info.exports.size(); ++i) {
        if (i) oss << ",";
        const auto& ex = info.exports[i];
        oss << "{\"name\":\"" << escapeJson(ex.name)
            << "\",\"kind\":\"" << escapeJson(ex.kind)
            << "\",\"index\":" << ex.index << "}";
    }
    oss << "],\"error\":\"" << escapeJson(info.error) << "\"}";
    return oss.str();
}

std::string wasmRunResultToJson(const WasmRunResult& res) {
    std::ostringstream oss;
    oss << "{";
    oss << "\"ok\":" << (res.ok ? "true" : "false") << ",";
    oss << "\"exitCode\":" << res.exitCode << ",";
    oss << "\"stdout\":\"" << escapeJson(res.stdoutText) << "\",";
    oss << "\"stderr\":\"" << escapeJson(res.stderrText) << "\",";
    oss << "\"returnValue\":\"" << escapeJson(res.returnValue) << "\",";
    oss << "\"durationMs\":" << res.durationMs << ",";
    oss << "\"runtimeName\":\"" << escapeJson(res.runtimeName) << "\",";
    oss << "\"error\":\"" << escapeJson(res.error) << "\"}";
    return oss.str();
}

} // namespace muz
