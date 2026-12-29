#pragma once

#include "muz/platform.hpp"
#include "muz/runtime_env.hpp"
#include "muz/value.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace muz {

enum class FfiType {
    Any,
    Null,
    Bool,
    Int,
    Float,
    Number,
    String
};

std::string ffiTypeName(FfiType type);
bool valueMatchesFfiType(const Value& val, FfiType type) noexcept;

struct FfiSignature {
    std::string name;
    std::vector<FfiType> paramTypes; // empty + variadicAllowed means any arity/types
    FfiType returnType = FfiType::Any;
    bool variadicAllowed = false;
    std::string doc;
};

using FfiCallback = std::function<bool(const std::vector<Value>& args, Value& outResult, std::string& outError)>;

struct FfiFunctionEntry {
    FfiSignature signature;
    FfiCallback callback;
    std::string sourceLibrary; // empty if registered directly by host app
};

class FfiRegistry {
public:
    FfiRegistry() = default;
    ~FfiRegistry();

    FfiRegistry(const FfiRegistry&) = delete;
    FfiRegistry& operator=(const FfiRegistry&) = delete;

    // Register a validated native function on this runtime instance only.
    bool registerFunction(const FfiSignature& sig,
                          FfiCallback callback,
                          const std::string& sourceLibrary,
                          std::string& outError);

    bool unregisterFunction(const std::string& name);
    bool hasFunction(const std::string& name) const;
    std::vector<std::string> listFunctionNames() const;
    std::vector<FfiSignature> listSignatures() const;

    // Invoke with strict policy, arity, argument type, and return type validation.
    bool invoke(const std::string& name,
                const std::vector<Value>& args,
                const RuntimePolicy& policy,
                Value& outResult,
                std::string& outError) const;

    // Policy-checked dynamic library plugin loader.
    // Refuses loading unless policy.allowFfi is true AND canonical path is in policy.allowedFfiLibraries.
    // Looks up versioned C symbol: int muz_ffi_plugin_init(void* runtime_opaque, uint32_t expected_ffi_version)
    bool loadPluginLibrary(const std::string& libraryPath,
                           const RuntimePolicy& policy,
                           void* cRuntimeOpaque,
                           std::string& outError);

    std::vector<std::string> loadedLibraries() const;
    void clear() noexcept;

private:
    std::map<std::string, FfiFunctionEntry> functions_;
    std::vector<std::shared_ptr<DynamicLibrary>> libraries_;
    std::vector<std::string> loadedCanonicalPaths_;
};

// Validates that a canonicalized library path is allowed by policy.allowedFfiLibraries.
bool isFfiLibraryAllowed(const std::string& libraryPath,
                         const RuntimePolicy& policy,
                         std::string& outCanonicalPath,
                         std::string& outError);

// Shared-library inspection (checks existence, size, platform suffix, and plugin symbol probe when permitted).
struct NativeLibraryInspection {
    bool ok = false;
    std::string path;
    std::string canonicalPath;
    std::size_t sizeBytes = 0;
    std::string sha256;
    bool hasMuzCApi = false;
    bool hasFfiPluginInit = false;
    std::string error;
};

NativeLibraryInspection inspectNativeLibrary(const std::string& path);
std::string nativeLibraryInspectionToJson(const NativeLibraryInspection& info);

} // namespace muz
