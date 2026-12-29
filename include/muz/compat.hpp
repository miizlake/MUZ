#pragma once

#include "muz/bytecode.hpp"
#include "muz/common.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace muz {

// Central Phase 9 version and compatibility constants
inline constexpr const char* MUZ_LANGUAGE_VERSION = "0.9.4";
inline constexpr const char* MUZ_COMPILER_VERSION = MUZ_VERSION;
inline constexpr const char* MUZ_RUNTIME_VERSION = MUZ_VERSION;

inline constexpr std::uint32_t MUZ_APP_PACKAGE_FORMAT_VERSION = 1;
inline constexpr std::uint32_t MUZ_REGISTRY_PROTOCOL_VERSION = 1;

inline constexpr std::uint32_t MUZ_C_API_VERSION_MAJOR = 1;
inline constexpr std::uint32_t MUZ_C_API_VERSION_MINOR = 0;
inline constexpr std::uint32_t MUZ_C_API_VERSION_PATCH = 0;
inline constexpr std::uint32_t MUZ_FFI_INTERFACE_VERSION = 1;

struct CompatibilityCheckResult {
    bool ok = false;
    std::string component;
    std::string expected;
    std::string actual;
    std::string message;
};

struct VersionInfo {
    std::string languageVersion;
    std::string compilerVersion;
    std::string runtimeVersion;
    std::uint32_t bytecodeFormatVersion = 0;
    std::uint32_t packageFormatVersion = 0;
    std::uint32_t registryProtocolVersion = 0;
    std::string cApiVersion;
    std::uint32_t ffiInterfaceVersion = 0;
};

VersionInfo getSystemVersionInfo();
std::string versionInfoToJson(const VersionInfo& info);

CompatibilityCheckResult checkBytecodeCompatibility(const std::vector<std::uint8_t>& bytes);
CompatibilityCheckResult checkRuntimeRequirement(const std::string& requirementConstraint);
CompatibilityCheckResult checkPackageFormatCompatibility(std::uint32_t formatVersion);
CompatibilityCheckResult checkFfiVersionCompatibility(std::uint32_t pluginFfiVersion);
CompatibilityCheckResult checkTargetCompatibility(const std::string& targetId);

} // namespace muz
