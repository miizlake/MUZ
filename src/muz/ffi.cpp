#include "muz/ffi.hpp"

#include "muz/compat.hpp"
#include "muz/json.hpp"
#include "muz/semver.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace muz {

namespace {

bool isValidFfiName(const std::string& name) noexcept {
    if (name.empty() || name.size() > 128) return false;
    unsigned char first = static_cast<unsigned char>(name[0]);
    if (!std::isalpha(first) && first != '_') return false;
    for (unsigned char c : name) {
        if (!std::isalnum(c) && c != '_' && c != '.') return false;
    }
    return true;
}

std::string canonicalizeBestEffort(const std::string& raw) {
    std::error_code ec;
    fs::path p = fs::weakly_canonical(fs::path(raw), ec);
    if (ec) {
        p = fs::absolute(fs::path(raw), ec).lexically_normal();
    }
    return p.generic_string();
}

bool canonicalizeExisting(const std::string& raw, std::string& outCanon) {
    std::error_code ec;
    fs::path p = fs::canonical(fs::path(raw), ec);
    if (ec) return false;
    outCanon = p.generic_string();
    return true;
}

bool hasControlChars(const std::string& s) noexcept {
    for (unsigned char c : s) {
        if (c < 0x20 || c == 0x7F) return true;
    }
    return false;
}

bool hasNativeSharedLibMagic(const std::string& data) noexcept {
    if (data.size() < 4) return false;
    const auto b0 = static_cast<unsigned char>(data[0]);
    const auto b1 = static_cast<unsigned char>(data[1]);
    const auto b2 = static_cast<unsigned char>(data[2]);
    const auto b3 = static_cast<unsigned char>(data[3]);
    // ELF (Linux / Android)
    if (b0 == 0x7F && b1 == 'E' && b2 == 'L' && b3 == 'F') return true;
    // PE/COFF (Windows DLL)
    if (b0 == 'M' && b1 == 'Z') return true;
    // Mach-O 32/64/universal (macOS dylib)
    if ((b0 == 0xFE && b1 == 0xED && b2 == 0xFA && (b3 == 0xCE || b3 == 0xCF)) ||
        ((b0 == 0xCE || b0 == 0xCF) && b1 == 0xFA && b2 == 0xED && b3 == 0xFE) ||
        (b0 == 0xCA && b1 == 0xFE && b2 == 0xBA && b3 == 0xBE)) {
        return true;
    }
    return false;
}

} // namespace

std::string ffiTypeName(FfiType type) {
    switch (type) {
        case FfiType::Any: return "any";
        case FfiType::Null: return "null";
        case FfiType::Bool: return "bool";
        case FfiType::Int: return "int";
        case FfiType::Float: return "float";
        case FfiType::Number: return "number";
        case FfiType::String: return "string";
    }
    return "unknown";
}

bool valueMatchesFfiType(const Value& val, FfiType type) noexcept {
    switch (type) {
        case FfiType::Any: return true;
        case FfiType::Null: return val.isNull();
        case FfiType::Bool: return val.isBool();
        case FfiType::Int: return val.isInt();
        case FfiType::Float: return val.isFloat();
        case FfiType::Number: return val.isNumber();
        case FfiType::String: return val.isString();
    }
    return false;
}

FfiRegistry::~FfiRegistry() {
    clear();
}

void FfiRegistry::clear() noexcept {
    functions_.clear();
    libraries_.clear();
    loadedCanonicalPaths_.clear();
}

bool FfiRegistry::registerFunction(const FfiSignature& sig,
                                   FfiCallback callback,
                                   const std::string& sourceLibrary,
                                   std::string& outError) {
    outError.clear();
    if (!isValidFfiName(sig.name)) {
        outError = "Invalid FFI function name '" + sig.name + "'.";
        return false;
    }
    if (!callback) {
        outError = "FFI callback for '" + sig.name + "' must not be empty.";
        return false;
    }
    FfiFunctionEntry entry;
    entry.signature = sig;
    entry.callback = std::move(callback);
    entry.sourceLibrary = sourceLibrary;
    functions_[sig.name] = std::move(entry);
    return true;
}

bool FfiRegistry::unregisterFunction(const std::string& name) {
    return functions_.erase(name) > 0;
}

bool FfiRegistry::hasFunction(const std::string& name) const {
    return functions_.find(name) != functions_.end();
}

std::vector<std::string> FfiRegistry::listFunctionNames() const {
    std::vector<std::string> names;
    names.reserve(functions_.size());
    for (const auto& [k, _] : functions_) {
        names.push_back(k);
    }
    return names;
}

std::vector<FfiSignature> FfiRegistry::listSignatures() const {
    std::vector<FfiSignature> out;
    out.reserve(functions_.size());
    for (const auto& [_, entry] : functions_) {
        out.push_back(entry.signature);
    }
    return out;
}

bool FfiRegistry::invoke(const std::string& name,
                         const std::vector<Value>& args,
                         const RuntimePolicy& policy,
                         Value& outResult,
                         std::string& outError) const {
    outError.clear();
    outResult = Value::makeNull();
    if (policy.sandboxStrict) {
        outError = "FFI invocation denied: strict sandbox mode is active.";
        return false;
    }
    if (!policy.allowFfi) {
        outError = "FFI invocation denied: native FFI is disabled by runtime policy.";
        return false;
    }
    auto it = functions_.find(name);
    if (it == functions_.end()) {
        outError = "FFI function '" + name + "' is not registered on this runtime.";
        return false;
    }
    // Defense-in-depth: if the function originated from a dynamic plugin, re-verify
    // that its canonical source library is still authorized under the active policy.
    if (!it->second.sourceLibrary.empty()) {
        std::string canonCheck;
        std::string allowErr;
        if (!isFfiLibraryAllowed(it->second.sourceLibrary, policy, canonCheck, allowErr)) {
            outError = "FFI invocation denied: " + allowErr;
            return false;
        }
    }
    const FfiSignature& sig = it->second.signature;
    if (!sig.variadicAllowed) {
        if (args.size() != sig.paramTypes.size()) {
            outError = "FFI function '" + name + "' expects " + std::to_string(sig.paramTypes.size()) +
                       " argument(s), got " + std::to_string(args.size()) + ".";
            return false;
        }
        for (std::size_t i = 0; i < sig.paramTypes.size(); ++i) {
            if (!valueMatchesFfiType(args[i], sig.paramTypes[i])) {
                outError = "FFI function '" + name + "' argument " + std::to_string(i + 1) +
                           " expects '" + ffiTypeName(sig.paramTypes[i]) + "', got '" +
                           args[i].typeName() + "'.";
                return false;
            }
        }
    } else if (!sig.paramTypes.empty()) {
        if (args.size() < sig.paramTypes.size()) {
            outError = "FFI function '" + name + "' expects at least " +
                       std::to_string(sig.paramTypes.size()) + " argument(s), got " +
                       std::to_string(args.size()) + ".";
            return false;
        }
        for (std::size_t i = 0; i < sig.paramTypes.size(); ++i) {
            if (!valueMatchesFfiType(args[i], sig.paramTypes[i])) {
                outError = "FFI function '" + name + "' argument " + std::to_string(i + 1) +
                           " expects '" + ffiTypeName(sig.paramTypes[i]) + "', got '" +
                           args[i].typeName() + "'.";
                return false;
            }
        }
    }

    Value result = Value::makeNull();
    std::string cbErr;
    bool ok = false;
    try {
        ok = it->second.callback(args, result, cbErr);
    } catch (const std::exception& ex) {
        outError = "FFI function '" + name + "' threw C++ exception: " + ex.what();
        return false;
    } catch (...) {
        outError = "FFI function '" + name + "' threw an unknown native exception.";
        return false;
    }
    if (!ok) {
        outError = cbErr.empty() ? ("FFI function '" + name + "' reported failure.") : cbErr;
        return false;
    }
    if (!valueMatchesFfiType(result, sig.returnType)) {
        outError = "FFI function '" + name + "' returned incompatible type '" + result.typeName() +
                   "' (expected '" + ffiTypeName(sig.returnType) + "').";
        return false;
    }
    outResult = std::move(result);
    return true;
}

bool isFfiLibraryAllowed(const std::string& libraryPath,
                         const RuntimePolicy& policy,
                         std::string& outCanonicalPath,
                         std::string& outError) {
    outCanonicalPath.clear();
    outError.clear();
    if (policy.sandboxStrict) {
        outError = "Native library loading denied: strict sandbox mode is active.";
        return false;
    }
    if (!policy.allowFfi) {
        outError = "Native library loading denied: FFI is disabled by runtime policy.";
        return false;
    }
    if (libraryPath.empty() || hasControlChars(libraryPath)) {
        outError = "Invalid native library path.";
        return false;
    }
    if (policy.allowedFfiLibraries.empty()) {
        outError = "Native library loading denied: policy.allowedFfiLibraries allowlist is empty.";
        return false;
    }
    std::string realLib;
    if (!canonicalizeExisting(libraryPath, realLib)) {
        outError = "Native library does not exist or could not be canonicalized: '" + libraryPath + "'.";
        return false;
    }
    std::error_code ec;
    if (!fs::is_regular_file(fs::path(realLib), ec)) {
        outError = "Native library path is not a regular file: '" + realLib + "'.";
        return false;
    }
    outCanonicalPath = realLib;
    for (const auto& allowedRaw : policy.allowedFfiLibraries) {
        if (allowedRaw.empty() || hasControlChars(allowedRaw)) continue;
        std::string allowedCanon;
        if (!canonicalizeExisting(allowedRaw, allowedCanon)) continue;
        if (outCanonicalPath == allowedCanon) {
            return true;
        }
    }
    outError = "Native library '" + outCanonicalPath + "' is not listed in policy.allowedFfiLibraries.";
    return false;
}

bool FfiRegistry::loadPluginLibrary(const std::string& libraryPath,
                                    const RuntimePolicy& policy,
                                    void* cRuntimeOpaque,
                                    std::string& outError) {
    outError.clear();
    if (!DynamicLibrary::isSupportedOnHost()) {
        outError = "Native dynamic library loading is not supported on this platform.";
        return false;
    }
    if (!cRuntimeOpaque) {
        outError = "FFI plugin loading requires an initialized C ABI runtime handle.";
        return false;
    }
    std::string canonPath;
    if (!isFfiLibraryAllowed(libraryPath, policy, canonPath, outError)) {
        return false;
    }
    if (std::find(loadedCanonicalPaths_.begin(), loadedCanonicalPaths_.end(), canonPath) != loadedCanonicalPaths_.end()) {
        return true;
    }
    // Check binary header magic before calling dlopen / LoadLibraryA.
    {
        std::ifstream ifs(canonPath, std::ios::binary);
        if (!ifs) {
            outError = "Could not open native library for validation: '" + canonPath + "'.";
            return false;
        }
        char hdr[4] = {0, 0, 0, 0};
        ifs.read(hdr, 4);
        std::string hdrStr(hdr, static_cast<std::size_t>(ifs.gcount()));
        if (!hasNativeSharedLibMagic(hdrStr)) {
            outError = "Rejected native library '" + canonPath + "': unrecognized binary format (expected ELF, PE, or Mach-O).";
            return false;
        }
    }
    auto lib = std::make_shared<DynamicLibrary>();
    if (!lib->open(canonPath, outError)) {
        return false;
    }
    void* sym = lib->symbol("muz_ffi_plugin_init", outError);
    if (!sym) {
        return false;
    }
    using InitFn = int (*)(void*, std::uint32_t);
    auto initFn = reinterpret_cast<InitFn>(sym);
    int rc = 0;
    try {
        rc = initFn(cRuntimeOpaque, MUZ_FFI_INTERFACE_VERSION);
    } catch (...) {
        outError = "FFI plugin initializer in '" + canonPath + "' threw an exception.";
        return false;
    }
    if (rc != 0) {
        outError = "FFI plugin initializer in '" + canonPath + "' failed with status " + std::to_string(rc) + ".";
        return false;
    }
    loadedCanonicalPaths_.push_back(canonPath);
    libraries_.push_back(std::move(lib));
    return true;
}

std::vector<std::string> FfiRegistry::loadedLibraries() const {
    std::vector<std::string> out;
    out.reserve(libraries_.size());
    for (const auto& lib : libraries_) {
        if (lib && lib->isOpen()) out.push_back(lib->path());
    }
    return out;
}

NativeLibraryInspection inspectNativeLibrary(const std::string& path) {
    NativeLibraryInspection info;
    info.path = path;
    std::error_code ec;
    fs::path p(path);
    if (!fs::exists(p, ec) || !fs::is_regular_file(p, ec)) {
        info.error = "Native library not found: '" + path + "'.";
        return info;
    }
    info.canonicalPath = canonicalizeBestEffort(path);
    info.sizeBytes = static_cast<std::size_t>(fs::file_size(p, ec));
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) {
        info.error = "Could not open native library for inspection: '" + path + "'.";
        return info;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string fileData = oss.str();
    info.sha256 = sha256Hex(fileData);
    if (!hasNativeSharedLibMagic(fileData)) {
        info.error = "File does not appear to be a valid shared library (expected ELF, PE, or Mach-O header).";
        return info;
    }

    if (DynamicLibrary::isSupportedOnHost()) {
        DynamicLibrary lib;
        std::string err;
        if (lib.open(info.canonicalPath, err)) {
            std::string symErr;
            info.hasMuzCApi = (lib.symbol("muz_c_api_version_string", symErr) != nullptr);
            info.hasFfiPluginInit = (lib.symbol("muz_ffi_plugin_init", symErr) != nullptr);
            info.ok = true;
        } else {
            info.error = err;
            return info;
        }
    } else {
        info.ok = true;
    }
    return info;
}

std::string nativeLibraryInspectionToJson(const NativeLibraryInspection& info) {
    auto d = std::make_shared<DictData>();
    auto put = [&](const std::string& k, Value v) {
        DictKey dk;
        dk.kind = DictKey::Kind::String;
        dk.strVal = k;
        d->set(dk, Value::makeString(k), std::move(v));
    };
    put("ok", Value::makeBool(info.ok));
    put("path", Value::makeString(info.path));
    put("canonicalPath", Value::makeString(info.canonicalPath));
    put("sizeBytes", Value::makeInt(static_cast<std::int64_t>(info.sizeBytes)));
    put("sha256", Value::makeString(info.sha256));
    put("hasMuzCApi", Value::makeBool(info.hasMuzCApi));
    put("hasFfiPluginInit", Value::makeBool(info.hasFfiPluginInit));
    put("error", Value::makeString(info.error));
    std::string out, err;
    if (!stringifyJson(Value::makeDict(d), out, err, false, 2, JsonLimits{32, 1024 * 1024})) return "{}";
    return out;
}

} // namespace muz
