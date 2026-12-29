#include "muz/muz_c_api.h"

#include "muz/bytecode.hpp"
#include "muz/common.hpp"
#include "muz/compat.hpp"
#include "muz/engine.hpp"
#include "muz/ffi.hpp"
#include "muz/runtime_env.hpp"
#include "muz/stdlib.hpp"
#include "muz/value.hpp"
#include "muz/vm.hpp"

#include <cstring>
#include <fstream>
#include <memory>
#include <new>
#include <sstream>
#include <string>
#include <vector>

struct muz_value {
    muz::Value inner;
    std::string cachedString;
};

struct muz_bytecode {
    muz::BytecodeProgram program;
    std::size_t serializedSize = 0;
};

struct muz_runtime {
    muz::DiagnosticEngine diagnostics;
    std::ostringstream stdoutBuf;
    std::istringstream stdinBuf{""};
    muz::RuntimePolicy policy;
    std::shared_ptr<muz::FfiRegistry> ffi;
    std::unique_ptr<muz::VirtualMachine> vm;
    muz::BytecodeProgram lastProgram;
    bool hasLastProgram = false;

    std::size_t maxMemoryBytes = 64ULL * 1024ULL * 1024ULL;
    std::size_t maxSteps = 20000000ULL;
    std::size_t maxCallDepth = 256;

    std::string lastStdout;
    std::string lastError;
    muz_error_code_t lastErrorCode = MUZ_OK;

    muz_runtime() : ffi(std::make_shared<muz::FfiRegistry>()) {
        policy.executableName = "muz-embedded";
        policy.allowEnv = false; // Embedded runtimes default to strict host env isolation
        policy.allowChdir = false;
        policy.allowFfi = false; // Default-deny FFI
        recreateVm();
    }

    void recreateVm() {
        vm = std::make_unique<muz::VirtualMachine>(diagnostics, stdoutBuf, stdinBuf);
        vm->setPolicy(policy);
        vm->runtimeState().ffi = ffi;
        vm->runtimeState().cRuntimeOpaque = this;
        vm->setMaxMemoryBytes(maxMemoryBytes);
        vm->setMaxSteps(maxSteps);
        vm->setMaxCallDepth(maxCallDepth);
    }

    void setError(muz_error_code_t code, std::string msg) {
        lastErrorCode = code;
        lastError = std::move(msg);
    }

    void clearErr() {
        lastErrorCode = MUZ_OK;
        lastError.clear();
        diagnostics.clear();
    }
};

namespace {

std::string cApiVersionStr() {
    return std::to_string(MUZ_C_API_VERSION_MAJOR_NUM) + "." +
           std::to_string(MUZ_C_API_VERSION_MINOR_NUM) + "." +
           std::to_string(MUZ_C_API_VERSION_PATCH_NUM);
}

void writeErrBuf(char* buf, size_t bufSize, const std::string& msg) {
    if (!buf || bufSize == 0) return;
    std::size_t n = msg.size() < (bufSize - 1) ? msg.size() : (bufSize - 1);
    std::memcpy(buf, msg.data(), n);
    buf[n] = '\0';
}

muz::Value fromCVal(const muz_value_t* v) {
    return v ? v->inner : muz::Value::makeNull();
}

muz_value_t* toCVal(muz::Value v) {
    try {
        auto* out = new muz_value();
        out->inner = std::move(v);
        return out;
    } catch (...) {
        return nullptr;
    }
}

} // namespace

extern "C" {

uint32_t muz_c_api_version_major(void) { return MUZ_C_API_VERSION_MAJOR_NUM; }
uint32_t muz_c_api_version_minor(void) { return MUZ_C_API_VERSION_MINOR_NUM; }
uint32_t muz_c_api_version_patch(void) { return MUZ_C_API_VERSION_PATCH_NUM; }
const char* muz_c_api_version_string(void) {
    static const std::string s = cApiVersionStr();
    return s.c_str();
}
const char* muz_version_string(void) { return muz::MUZ_VERSION; }
uint32_t muz_bytecode_format_version(void) { return muz::MUZ_BYTECODE_FORMAT_VERSION; }
uint32_t muz_ffi_version(void) { return muz::MUZ_FFI_INTERFACE_VERSION; }

muz_runtime_t* muz_runtime_create(void) {
    try {
        return new muz_runtime();
    } catch (...) {
        return nullptr;
    }
}

void muz_runtime_destroy(muz_runtime_t* rt) {
    delete rt;
}

void muz_runtime_reset(muz_runtime_t* rt) {
    if (!rt) return;
    rt->stdoutBuf.str("");
    rt->stdoutBuf.clear();
    rt->lastStdout.clear();
    rt->clearErr();
    rt->hasLastProgram = false;
    rt->lastProgram = muz::BytecodeProgram{};
    rt->recreateVm();
}

muz_error_code_t muz_runtime_set_limits(muz_runtime_t* rt,
                                        size_t max_memory_bytes,
                                        size_t max_steps,
                                        size_t max_call_depth) {
    if (!rt) return MUZ_ERR_INVALID_ARG;
    if (max_memory_bytes > 0) rt->maxMemoryBytes = max_memory_bytes;
    rt->maxSteps = max_steps;
    if (max_call_depth > 0) rt->maxCallDepth = max_call_depth;
    rt->vm->setMaxMemoryBytes(rt->maxMemoryBytes);
    rt->vm->setMaxSteps(rt->maxSteps);
    rt->vm->setMaxCallDepth(rt->maxCallDepth);
    return MUZ_OK;
}

muz_error_code_t muz_runtime_set_max_file_bytes(muz_runtime_t* rt, size_t max_file_bytes) {
    if (!rt) return MUZ_ERR_INVALID_ARG;
    rt->policy.maxFileBytes = max_file_bytes;
    rt->vm->setPolicy(rt->policy);
    rt->vm->runtimeState().ffi = rt->ffi;
    rt->vm->runtimeState().cRuntimeOpaque = rt;
    return MUZ_OK;
}

muz_error_code_t muz_runtime_add_fs_root(muz_runtime_t* rt, const char* root_path) {
    if (!rt || !root_path || !*root_path) return MUZ_ERR_INVALID_ARG;
    if (rt->policy.sandboxStrict) {
        rt->setError(MUZ_ERR_POLICY, "Cannot add filesystem root while strict sandbox mode is active.");
        return MUZ_ERR_POLICY;
    }
    rt->policy.addFsRoot(root_path);
    rt->vm->setPolicy(rt->policy);
    return MUZ_OK;
}

muz_error_code_t muz_runtime_add_module_path(muz_runtime_t* rt, const char* dir_path) {
    if (!rt || !dir_path || !*dir_path) return MUZ_ERR_INVALID_ARG;
    rt->policy.addModuleSearchPath(dir_path);
    rt->vm->setPolicy(rt->policy);
    return MUZ_OK;
}

muz_error_code_t muz_runtime_set_allow_env(muz_runtime_t* rt, int allow_env) {
    if (!rt) return MUZ_ERR_INVALID_ARG;
    if (allow_env && rt->policy.sandboxStrict) {
        rt->setError(MUZ_ERR_POLICY, "Cannot enable environment access while strict sandbox mode is active.");
        return MUZ_ERR_POLICY;
    }
    rt->policy.allowEnv = (allow_env != 0);
    rt->vm->setPolicy(rt->policy);
    return MUZ_OK;
}

muz_error_code_t muz_runtime_allow_env_key(muz_runtime_t* rt, const char* key) {
    if (!rt || !key || !*key) return MUZ_ERR_INVALID_ARG;
    if (rt->policy.sandboxStrict) {
        rt->setError(MUZ_ERR_POLICY, "Cannot allow environment keys while strict sandbox mode is active.");
        return MUZ_ERR_POLICY;
    }
    rt->policy.allowEnvKey(key);
    rt->vm->setPolicy(rt->policy);
    return MUZ_OK;
}

muz_error_code_t muz_runtime_set_env_override(muz_runtime_t* rt, const char* key, const char* value) {
    if (!rt || !key || !*key || !value) return MUZ_ERR_INVALID_ARG;
    if (rt->policy.sandboxStrict) {
        rt->setError(MUZ_ERR_POLICY, "Cannot set environment overrides while strict sandbox mode is active.");
        return MUZ_ERR_POLICY;
    }
    rt->policy.setEnvOverride(key, value);
    rt->vm->setPolicy(rt->policy);
    return MUZ_OK;
}

muz_error_code_t muz_runtime_set_sandbox_strict(muz_runtime_t* rt, int strict) {
    if (!rt) return MUZ_ERR_INVALID_ARG;
    rt->policy.sandboxStrict = (strict != 0);
    if (rt->policy.sandboxStrict) {
        rt->policy.fsRoots.clear();
        rt->policy.allowedEnvKeys.clear();
        rt->policy.envOverrides.clear();
        rt->policy.allowedFfiLibraries.clear();
        rt->policy.allowEnv = false;
        rt->policy.allowChdir = false;
        rt->policy.allowFfi = false;
    }
    rt->vm->setPolicy(rt->policy);
    return MUZ_OK;
}

muz_error_code_t muz_runtime_set_allow_ffi(muz_runtime_t* rt, int allow_ffi) {
    if (!rt) return MUZ_ERR_INVALID_ARG;
    if (allow_ffi && rt->policy.sandboxStrict) {
        rt->setError(MUZ_ERR_POLICY, "Cannot enable FFI while strict sandbox mode is active.");
        return MUZ_ERR_POLICY;
    }
    rt->policy.allowFfi = (allow_ffi != 0);
    rt->vm->setPolicy(rt->policy);
    return MUZ_OK;
}

muz_error_code_t muz_runtime_allow_ffi_library(muz_runtime_t* rt, const char* library_path) {
    if (!rt || !library_path || !*library_path) return MUZ_ERR_INVALID_ARG;
    if (rt->policy.sandboxStrict) {
        rt->setError(MUZ_ERR_POLICY, "Cannot allowlist FFI libraries while strict sandbox mode is active.");
        return MUZ_ERR_POLICY;
    }
    rt->policy.allowFfiLibrary(library_path);
    rt->vm->setPolicy(rt->policy);
    return MUZ_OK;
}

const char* muz_runtime_last_stdout(const muz_runtime_t* rt) {
    return rt ? rt->lastStdout.c_str() : "";
}

const char* muz_runtime_last_error(const muz_runtime_t* rt) {
    return rt ? rt->lastError.c_str() : "";
}

muz_error_code_t muz_runtime_last_error_code(const muz_runtime_t* rt) {
    return rt ? rt->lastErrorCode : MUZ_ERR_INVALID_ARG;
}

void muz_runtime_clear_error(muz_runtime_t* rt) {
    if (rt) rt->clearErr();
}

size_t muz_runtime_memory_bytes(const muz_runtime_t* rt) {
    return (rt && rt->vm) ? rt->vm->currentMemoryBytes() : 0;
}

size_t muz_runtime_peak_memory_bytes(const muz_runtime_t* rt) {
    return (rt && rt->vm) ? rt->vm->peakMemoryBytes() : 0;
}

muz_error_code_t muz_runtime_compile_source(muz_runtime_t* rt,
                                            const char* source,
                                            const char* filename,
                                            muz_bytecode_t** out_bc) {
    if (!rt || !source || !out_bc) return MUZ_ERR_INVALID_ARG;
    *out_bc = nullptr;
    rt->clearErr();
    try {
        muz::MuzEngine engine;
        engine.setPolicy(rt->policy);
        auto art = engine.compile(source, filename ? filename : "<embedded>", rt->diagnostics);
        if (!art.ok || rt->diagnostics.hasErrors()) {
            std::ostringstream dss;
            rt->diagnostics.printAll(dss, source);
            rt->setError(MUZ_ERR_COMPILE, dss.str());
            return MUZ_ERR_COMPILE;
        }
        std::vector<std::uint8_t> serialized;
        std::string serErr;
        if (!muz::serializeBytecode(art.bytecode, serialized, serErr)) {
            rt->setError(MUZ_ERR_BYTECODE, serErr);
            return MUZ_ERR_BYTECODE;
        }
        auto* bc = new muz_bytecode();
        bc->program = std::move(art.bytecode);
        bc->serializedSize = serialized.size();
        *out_bc = bc;
        return MUZ_OK;
    } catch (const std::bad_alloc&) {
        rt->setError(MUZ_ERR_OOM, "Out of memory during compilation.");
        return MUZ_ERR_OOM;
    } catch (const std::exception& ex) {
        rt->setError(MUZ_ERR_INTERNAL, ex.what());
        return MUZ_ERR_INTERNAL;
    }
}

muz_error_code_t muz_runtime_exec_bytecode(muz_runtime_t* rt, const muz_bytecode_t* bc) {
    if (!rt || !bc) return MUZ_ERR_INVALID_ARG;
    rt->clearErr();
    rt->stdoutBuf.str("");
    rt->stdoutBuf.clear();
    rt->lastStdout.clear();
    try {
        rt->vm->setPolicy(rt->policy);
        rt->vm->runtimeState().ffi = rt->ffi;
        rt->vm->runtimeState().cRuntimeOpaque = rt;
        rt->vm->setMaxMemoryBytes(rt->maxMemoryBytes);
        rt->vm->setMaxSteps(rt->maxSteps);
        rt->vm->setMaxCallDepth(rt->maxCallDepth);
        bool ok = rt->vm->execute(bc->program);
        rt->lastStdout = rt->stdoutBuf.str();
        rt->lastProgram = bc->program;
        rt->hasLastProgram = ok;
        if (!ok || rt->diagnostics.hasErrors()) {
            std::ostringstream dss;
            rt->diagnostics.printAll(dss);
            rt->setError(MUZ_ERR_RUNTIME, dss.str());
            return MUZ_ERR_RUNTIME;
        }
        return MUZ_OK;
    } catch (const std::bad_alloc&) {
        rt->setError(MUZ_ERR_OOM, "Out of memory during execution.");
        return MUZ_ERR_OOM;
    } catch (const std::exception& ex) {
        rt->setError(MUZ_ERR_INTERNAL, ex.what());
        return MUZ_ERR_INTERNAL;
    }
}

muz_error_code_t muz_runtime_eval_source(muz_runtime_t* rt, const char* source, const char* filename) {
    if (!rt || !source) return MUZ_ERR_INVALID_ARG;
    muz_bytecode_t* bc = nullptr;
    muz_error_code_t rc = muz_runtime_compile_source(rt, source, filename, &bc);
    if (rc != MUZ_OK) return rc;
    rc = muz_runtime_exec_bytecode(rt, bc);
    muz_bytecode_destroy(bc);
    return rc;
}

muz_error_code_t muz_runtime_load_bytecode(muz_runtime_t* rt,
                                           const uint8_t* data,
                                           size_t size,
                                           muz_bytecode_t** out_bc) {
    if (!rt || !data || size == 0 || !out_bc) return MUZ_ERR_INVALID_ARG;
    *out_bc = nullptr;
    rt->clearErr();
    try {
        std::vector<std::uint8_t> vec(data, data + size);
        auto compat = muz::checkBytecodeCompatibility(vec);
        if (!compat.ok) {
            rt->setError(MUZ_ERR_VERSION, compat.message);
            return MUZ_ERR_VERSION;
        }
        auto* bc = new muz_bytecode();
        std::string err;
        if (!muz::deserializeBytecode(vec, muz::StdLib::builtins().size(), bc->program, err)) {
            delete bc;
            rt->setError(MUZ_ERR_BYTECODE, err);
            return MUZ_ERR_BYTECODE;
        }
        bc->serializedSize = size;
        *out_bc = bc;
        return MUZ_OK;
    } catch (const std::bad_alloc&) {
        rt->setError(MUZ_ERR_OOM, "Out of memory loading bytecode.");
        return MUZ_ERR_OOM;
    } catch (const std::exception& ex) {
        rt->setError(MUZ_ERR_INTERNAL, ex.what());
        return MUZ_ERR_INTERNAL;
    }
}

muz_error_code_t muz_runtime_load_bytecode_file(muz_runtime_t* rt,
                                                const char* path,
                                                muz_bytecode_t** out_bc) {
    if (!rt || !path || !*path || !out_bc) return MUZ_ERR_INVALID_ARG;
    *out_bc = nullptr;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        rt->setError(MUZ_ERR_IO, std::string("Could not open bytecode file '") + path + "'.");
        return MUZ_ERR_IO;
    }
    ifs.seekg(0, std::ios::end);
    std::streamoff fileSize = ifs.tellg();
    constexpr std::streamoff kMaxBytecodeFileBytes = 64LL * 1024LL * 1024LL;
    if (fileSize < 0 || fileSize > kMaxBytecodeFileBytes) {
        rt->setError(MUZ_ERR_IO, "Bytecode file size exceeds 64 MiB limit or is unreadable.");
        return MUZ_ERR_IO;
    }
    ifs.seekg(0, std::ios::beg);
    std::string data;
    data.resize(static_cast<std::size_t>(fileSize));
    if (fileSize > 0 && !ifs.read(data.data(), fileSize)) {
        rt->setError(MUZ_ERR_IO, std::string("Failed reading bytecode file '") + path + "'.");
        return MUZ_ERR_IO;
    }
    return muz_runtime_load_bytecode(
        rt, reinterpret_cast<const uint8_t*>(data.data()), data.size(), out_bc);
}

muz_error_code_t muz_bytecode_save_file(const muz_bytecode_t* bc,
                                        const char* path,
                                        char* err_buf,
                                        size_t err_buf_size) {
    if (!bc || !path || !*path) {
        writeErrBuf(err_buf, err_buf_size, "Invalid argument.");
        return MUZ_ERR_INVALID_ARG;
    }
    std::string err;
    if (!muz::saveBytecodeFile(path, bc->program, err)) {
        writeErrBuf(err_buf, err_buf_size, err);
        return MUZ_ERR_IO;
    }
    return MUZ_OK;
}

size_t muz_bytecode_size(const muz_bytecode_t* bc) {
    return bc ? bc->serializedSize : 0;
}

void muz_bytecode_destroy(muz_bytecode_t* bc) {
    delete bc;
}

muz_error_code_t muz_runtime_call_function(muz_runtime_t* rt,
                                           const char* func_name,
                                           size_t argc,
                                           const muz_value_t* const* argv,
                                           muz_value_t** out_result) {
    if (!rt || !func_name || !*func_name || (argc > 0 && !argv)) return MUZ_ERR_INVALID_ARG;
    if (out_result) *out_result = nullptr;
    rt->clearErr();
    if (!rt->hasLastProgram) {
        rt->setError(MUZ_ERR_RUNTIME, "No bytecode program has been executed on this runtime yet.");
        return MUZ_ERR_RUNTIME;
    }
    try {
        std::vector<muz::Value> args;
        args.reserve(argc);
        for (size_t i = 0; i < argc; ++i) {
            args.push_back(fromCVal(argv[i]));
        }
        muz::Value result;
        std::string err;
        rt->stdoutBuf.str("");
        rt->stdoutBuf.clear();
        bool ok = rt->vm->invokeGlobalFunction(rt->lastProgram, func_name, std::move(args), result, err);
        rt->lastStdout = rt->stdoutBuf.str();
        if (!ok) {
            rt->setError(MUZ_ERR_RUNTIME, err);
            return MUZ_ERR_RUNTIME;
        }
        if (out_result) {
            *out_result = toCVal(std::move(result));
            if (!*out_result) {
                rt->setError(MUZ_ERR_OOM, "Out of memory allocating return value.");
                return MUZ_ERR_OOM;
            }
        }
        return MUZ_OK;
    } catch (const std::exception& ex) {
        rt->setError(MUZ_ERR_INTERNAL, ex.what());
        return MUZ_ERR_INTERNAL;
    }
}

muz_value_t* muz_value_null(void) { return toCVal(muz::Value::makeNull()); }
muz_value_t* muz_value_bool(int val) { return toCVal(muz::Value::makeBool(val != 0)); }
muz_value_t* muz_value_int(int64_t val) { return toCVal(muz::Value::makeInt(val)); }
muz_value_t* muz_value_float(double val) { return toCVal(muz::Value::makeFloat(val)); }
muz_value_t* muz_value_string(const char* utf8, size_t len) {
    if (!utf8 && len > 0) return nullptr;
    return toCVal(muz::Value::makeString(std::string(utf8 ? utf8 : "", len)));
}

muz_value_kind_t muz_value_kind(const muz_value_t* val) {
    if (!val || val->inner.isNull()) return MUZ_VAL_NULL;
    if (val->inner.isBool()) return MUZ_VAL_BOOL;
    if (val->inner.isInt()) return MUZ_VAL_INT;
    if (val->inner.isFloat()) return MUZ_VAL_FLOAT;
    if (val->inner.isString()) return MUZ_VAL_STRING;
    return MUZ_VAL_OTHER;
}

int muz_value_as_bool(const muz_value_t* val) {
    return (val && val->inner.isBool() && val->inner.asBool()) ? 1 : 0;
}

int64_t muz_value_as_int(const muz_value_t* val) {
    return (val && val->inner.isInt()) ? val->inner.asInt() : 0;
}

double muz_value_as_float(const muz_value_t* val) {
    if (!val) return 0.0;
    if (val->inner.isFloat()) return val->inner.asFloat();
    if (val->inner.isInt()) return static_cast<double>(val->inner.asInt());
    return 0.0;
}

const char* muz_value_as_string(const muz_value_t* val, size_t* out_len) {
    if (!val) {
        if (out_len) *out_len = 0;
        return "";
    }
    if (val->inner.isString()) {
        if (out_len) *out_len = val->inner.asString().size();
        return val->inner.asString().c_str();
    }
    auto* mut = const_cast<muz_value_t*>(val);
    mut->cachedString = val->inner.toString();
    if (out_len) *out_len = mut->cachedString.size();
    return mut->cachedString.c_str();
}

void muz_value_destroy(muz_value_t* val) {
    delete val;
}

muz_error_code_t muz_runtime_register_native_fn(muz_runtime_t* rt,
                                                const char* name,
                                                size_t min_args,
                                                size_t max_args,
                                                muz_native_fn_t callback,
                                                void* user_data) {
    if (!rt || !name || !*name || !callback || min_args > max_args) return MUZ_ERR_INVALID_ARG;
    muz::FfiSignature sig;
    sig.name = name;
    sig.variadicAllowed = true;
    sig.returnType = muz::FfiType::Any;

    auto cb = [rt, nameStr = std::string(name), min_args, max_args, callback, user_data](
                  const std::vector<muz::Value>& args,
                  muz::Value& outResult,
                  std::string& outError) -> bool {
        if (args.size() < min_args || args.size() > max_args) {
            outError = "FFI function '" + nameStr + "' expects between " + std::to_string(min_args) +
                       " and " + std::to_string(max_args) + " argument(s), got " + std::to_string(args.size()) + ".";
            return false;
        }
        std::vector<muz_value_t*> wrapped;
        std::vector<const muz_value_t*> ptrs;
        wrapped.reserve(args.size());
        ptrs.reserve(args.size());
        for (const auto& a : args) {
            muz_value_t* w = toCVal(a);
            wrapped.push_back(w);
            ptrs.push_back(w);
        }
        muz_value_t* retPtr = nullptr;
        char errBuf[512];
        errBuf[0] = '\0';
        muz_error_code_t rc = callback(rt, ptrs.size(), ptrs.data(), &retPtr, errBuf, sizeof(errBuf), user_data);
        for (auto* w : wrapped) muz_value_destroy(w);
        if (rc != MUZ_OK) {
            if (retPtr) muz_value_destroy(retPtr);
            outError = errBuf[0] ? std::string(errBuf) : ("Native function '" + nameStr + "' returned error " + std::to_string(static_cast<int>(rc)) + ".");
            return false;
        }
        if (retPtr) {
            outResult = retPtr->inner;
            muz_value_destroy(retPtr);
        } else {
            outResult = muz::Value::makeNull();
        }
        return true;
    };

    std::string err;
    if (!rt->ffi->registerFunction(sig, std::move(cb), "", err)) {
        rt->setError(MUZ_ERR_FFI, err);
        return MUZ_ERR_FFI;
    }
    return MUZ_OK;
}

muz_error_code_t muz_runtime_load_ffi_library(muz_runtime_t* rt, const char* library_path) {
    if (!rt || !library_path || !*library_path) return MUZ_ERR_INVALID_ARG;
    rt->clearErr();
    std::string err;
    if (!rt->ffi->loadPluginLibrary(library_path, rt->policy, rt, err)) {
        muz_error_code_t code = (rt->policy.sandboxStrict || !rt->policy.allowFfi ||
                                 err.find("allowlist") != std::string::npos ||
                                 err.find("not listed") != std::string::npos ||
                                 err.find("denied") != std::string::npos)
                                    ? MUZ_ERR_POLICY
                                    : MUZ_ERR_FFI;
        rt->setError(code, err);
        return code;
    }
    return MUZ_OK;
}

muz_error_code_t muz_sandbox_run_bytecode(const uint8_t* data,
                                           size_t size,
                                           size_t max_memory_bytes,
                                           size_t max_steps,
                                           char* stdout_buf,
                                           size_t stdout_buf_size,
                                           char* err_buf,
                                           size_t err_buf_size) {
    writeErrBuf(stdout_buf, stdout_buf_size, "");
    writeErrBuf(err_buf, err_buf_size, "");
    if (!data || size == 0) {
        writeErrBuf(err_buf, err_buf_size, "Empty bytecode buffer.");
        return MUZ_ERR_INVALID_ARG;
    }
    muz_runtime_t* rt = muz_runtime_create();
    if (!rt) {
        writeErrBuf(err_buf, err_buf_size, "Failed to allocate MUZ runtime.");
        return MUZ_ERR_OOM;
    }
    // Strict host-side sandbox: zero filesystem, zero env, zero FFI, explicit memory/step caps.
    // This runs MUZBC001 bytecode on the native C++20 VM (NOT WebAssembly).
    muz_runtime_set_sandbox_strict(rt, 1);
    muz_runtime_set_limits(rt,
                           max_memory_bytes > 0 ? max_memory_bytes : (16ULL * 1024ULL * 1024ULL),
                           max_steps > 0 ? max_steps : 2000000ULL,
                           128);
    muz_bytecode_t* bc = nullptr;
    muz_error_code_t rc = muz_runtime_load_bytecode(rt, data, size, &bc);
    if (rc != MUZ_OK) {
        writeErrBuf(err_buf, err_buf_size, muz_runtime_last_error(rt));
        muz_runtime_destroy(rt);
        return rc;
    }
    rc = muz_runtime_exec_bytecode(rt, bc);
    writeErrBuf(stdout_buf, stdout_buf_size, muz_runtime_last_stdout(rt));
    if (rc != MUZ_OK) {
        writeErrBuf(err_buf, err_buf_size, muz_runtime_last_error(rt));
    }
    muz_bytecode_destroy(bc);
    muz_runtime_destroy(rt);
    return rc;
}

muz_error_code_t muz_wasm_run_bytecode(const uint8_t* data,
                                       size_t size,
                                       size_t max_memory_bytes,
                                       size_t max_steps,
                                       char* stdout_buf,
                                       size_t stdout_buf_size,
                                       char* err_buf,
                                       size_t err_buf_size) {
    // Deprecated compatibility alias; forwards to host-side MUZBC001 sandbox (NOT WebAssembly).
    return muz_sandbox_run_bytecode(
        data, size, max_memory_bytes, max_steps, stdout_buf, stdout_buf_size, err_buf, err_buf_size);
}

} // extern "C"
