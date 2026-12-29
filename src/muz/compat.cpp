#include "muz/compat.hpp"

#include "muz/json.hpp"
#include "muz/platform.hpp"
#include "muz/semver.hpp"

#include <cstring>

namespace muz {

VersionInfo getSystemVersionInfo() {
    VersionInfo v;
    v.languageVersion = MUZ_LANGUAGE_VERSION;
    v.compilerVersion = MUZ_COMPILER_VERSION;
    v.runtimeVersion = MUZ_RUNTIME_VERSION;
    v.bytecodeFormatVersion = MUZ_BYTECODE_FORMAT_VERSION;
    v.packageFormatVersion = MUZ_APP_PACKAGE_FORMAT_VERSION;
    v.registryProtocolVersion = MUZ_REGISTRY_PROTOCOL_VERSION;
    v.cApiVersion = std::to_string(MUZ_C_API_VERSION_MAJOR) + "." +
                    std::to_string(MUZ_C_API_VERSION_MINOR) + "." +
                    std::to_string(MUZ_C_API_VERSION_PATCH);
    v.ffiInterfaceVersion = MUZ_FFI_INTERFACE_VERSION;
    return v;
}

static void setJsonKV(const std::shared_ptr<DictData>& d, const std::string& k, Value v) {
    DictKey dk;
    dk.kind = DictKey::Kind::String;
    dk.strVal = k;
    d->set(dk, Value::makeString(k), std::move(v));
}

std::string versionInfoToJson(const VersionInfo& info) {
    auto d = std::make_shared<DictData>();
    setJsonKV(d, "languageVersion", Value::makeString(info.languageVersion));
    setJsonKV(d, "compilerVersion", Value::makeString(info.compilerVersion));
    setJsonKV(d, "runtimeVersion", Value::makeString(info.runtimeVersion));
    setJsonKV(d, "bytecodeFormatVersion", Value::makeInt(static_cast<std::int64_t>(info.bytecodeFormatVersion)));
    setJsonKV(d, "packageFormatVersion", Value::makeInt(static_cast<std::int64_t>(info.packageFormatVersion)));
    setJsonKV(d, "registryProtocolVersion", Value::makeInt(static_cast<std::int64_t>(info.registryProtocolVersion)));
    setJsonKV(d, "cApiVersion", Value::makeString(info.cApiVersion));
    setJsonKV(d, "ffiInterfaceVersion", Value::makeInt(static_cast<std::int64_t>(info.ffiInterfaceVersion)));
    std::string out, err;
    if (!stringifyJson(Value::makeDict(d), out, err, false, 2, JsonLimits{32, 1024 * 1024})) return "{}";
    return out;
}

CompatibilityCheckResult checkBytecodeCompatibility(const std::vector<std::uint8_t>& bytes) {
    CompatibilityCheckResult res;
    res.component = "bytecode";
    res.expected = "MUZBC001 v" + std::to_string(MUZ_BYTECODE_FORMAT_VERSION);
    if (bytes.size() < 12) {
        res.actual = "truncated (" + std::to_string(bytes.size()) + " bytes)";
        res.message = "Bytecode buffer is too small to contain a valid MUZBC001 header.";
        return res;
    }
    std::string magic(reinterpret_cast<const char*>(bytes.data()), 8);
    if (magic != "MUZBC001") {
        res.actual = "unknown magic";
        res.message = "Incompatible bytecode header magic; expected 'MUZBC001'.";
        return res;
    }
    std::uint32_t ver = (static_cast<std::uint32_t>(bytes[8]) << 24) |
                        (static_cast<std::uint32_t>(bytes[9]) << 16) |
                        (static_cast<std::uint32_t>(bytes[10]) << 8) |
                        static_cast<std::uint32_t>(bytes[11]);
    res.actual = "MUZBC001 v" + std::to_string(ver);
    if (ver != MUZ_BYTECODE_FORMAT_VERSION) {
        res.message = "Unsupported MUZBC001 format version " + std::to_string(ver) +
                      " (runtime supports version " + std::to_string(MUZ_BYTECODE_FORMAT_VERSION) + ").";
        return res;
    }
    res.ok = true;
    res.message = "Bytecode format header is compatible.";
    return res;
}

CompatibilityCheckResult checkRuntimeRequirement(const std::string& requirementConstraint) {
    CompatibilityCheckResult res;
    res.component = "runtime";
    res.expected = requirementConstraint.empty() ? "*" : requirementConstraint;
    res.actual = MUZ_RUNTIME_VERSION;
    SemVer current;
    std::string err;
    if (!parseSemVer(MUZ_RUNTIME_VERSION, current, err)) {
        res.message = "Internal error parsing runtime version: " + err;
        return res;
    }
    if (requirementConstraint.empty() || requirementConstraint == "*") {
        res.ok = true;
        res.message = "Compatible with any MUZ runtime.";
        return res;
    }
    VersionConstraint vc;
    if (!VersionConstraint::parse(requirementConstraint, vc, err)) {
        res.message = "Invalid runtime requirement constraint '" + requirementConstraint + "': " + err;
        return res;
    }
    if (!vc.matches(current)) {
        res.message = "Runtime version " + std::string(MUZ_RUNTIME_VERSION) +
                      " does not satisfy requirement '" + requirementConstraint + "'.";
        return res;
    }
    res.ok = true;
    res.message = "Runtime version satisfies requirement.";
    return res;
}

CompatibilityCheckResult checkPackageFormatCompatibility(std::uint32_t formatVersion) {
    CompatibilityCheckResult res;
    res.component = "package";
    res.expected = "MUZAPP01 v" + std::to_string(MUZ_APP_PACKAGE_FORMAT_VERSION);
    res.actual = "MUZAPP01 v" + std::to_string(formatVersion);
    if (formatVersion != MUZ_APP_PACKAGE_FORMAT_VERSION) {
        res.message = "Unsupported application package format version " + std::to_string(formatVersion) +
                      " (expected " + std::to_string(MUZ_APP_PACKAGE_FORMAT_VERSION) + ").";
        return res;
    }
    res.ok = true;
    res.message = "Package format version is compatible.";
    return res;
}

CompatibilityCheckResult checkFfiVersionCompatibility(std::uint32_t pluginFfiVersion) {
    CompatibilityCheckResult res;
    res.component = "ffi";
    res.expected = "v" + std::to_string(MUZ_FFI_INTERFACE_VERSION);
    res.actual = "v" + std::to_string(pluginFfiVersion);
    if (pluginFfiVersion != MUZ_FFI_INTERFACE_VERSION) {
        res.message = "Incompatible FFI plugin ABI version " + std::to_string(pluginFfiVersion) +
                      " (runtime expects " + std::to_string(MUZ_FFI_INTERFACE_VERSION) + ").";
        return res;
    }
    res.ok = true;
    res.message = "FFI plugin version is compatible.";
    return res;
}

CompatibilityCheckResult checkTargetCompatibility(const std::string& targetId) {
    CompatibilityCheckResult res;
    res.component = "target";
    HostPlatformInfo host = detectHostPlatform();
    res.expected = host.targetId;
    res.actual = targetId;
    TargetSpec spec;
    if (!findTargetSpec(targetId, spec)) {
        res.message = "Unknown target platform '" + targetId + "'.";
        return res;
    }
    if (targetId == host.targetId) {
        res.ok = true;
        res.message = "Target matches host platform (" + host.targetId + ").";
    } else if (spec.available) {
        res.ok = true;
        res.message = "Cross-target '" + targetId + "' toolchain is available (runtime execution not tested on host).";
    } else {
        res.message = "Target '" + targetId + "' is not available on this host: " + spec.notes;
    }
    return res;
}

} // namespace muz
