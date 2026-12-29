#include "muz/deploy.hpp"

#include "muz/bytecode.hpp"
#include "muz/compat.hpp"
#include "muz/engine.hpp"
#include "muz/json.hpp"
#include "muz/pkg.hpp"
#include "muz/platform.hpp"
#include "muz/semver.hpp"
#include "muz/stdlib.hpp"
#include "muz/wasm_backend.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#if (defined(__unix__) || defined(__APPLE__)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__)
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#elif defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

namespace fs = std::filesystem;

namespace muz {

namespace {

constexpr const char* kAppMagic = "MUZAPP01";

void writeU32BE(std::string& out, std::uint32_t v) {
    out.push_back(static_cast<char>((v >> 24) & 0xFF));
    out.push_back(static_cast<char>((v >> 16) & 0xFF));
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
    out.push_back(static_cast<char>(v & 0xFF));
}

bool readU32BE(const std::string& in, std::size_t& off, std::uint32_t& out) {
    if (off + 4 > in.size()) return false;
    out = (static_cast<std::uint32_t>(static_cast<unsigned char>(in[off])) << 24) |
          (static_cast<std::uint32_t>(static_cast<unsigned char>(in[off + 1])) << 16) |
          (static_cast<std::uint32_t>(static_cast<unsigned char>(in[off + 2])) << 8) |
          static_cast<std::uint32_t>(static_cast<unsigned char>(in[off + 3]));
    off += 4;
    return true;
}

bool readBinaryFile(const fs::path& p, std::string& out, std::string& outErr) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) {
        outErr = "Could not open file '" + p.generic_string() + "'.";
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    out = oss.str();
    return true;
}

bool writeBinaryFile(const fs::path& p, const std::string& data, std::string& outErr) {
    std::error_code ec;
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        outErr = "Could not write file '" + p.generic_string() + "'.";
        return false;
    }
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!ofs) {
        outErr = "Failed writing file '" + p.generic_string() + "'.";
        return false;
    }
    return true;
}

std::string stripShaPrefix(const std::string& h) {
    if (h.rfind("sha256:", 0) == 0) return h.substr(7);
    return h;
}

std::string sanitizeName(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '-' || c == '_') out.push_back(static_cast<char>(c));
        else out.push_back('_');
    }
    return out.empty() ? "muz_app" : out;
}

std::string cppStringLiteral(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out.push_back(c); break;
        }
    }
    out += "\"";
    return out;
}

std::string generateLauncherCpp(const std::vector<std::uint8_t>& bcBytes,
                                const ExecutionEnvironment& env,
                                const std::string& appName,
                                const std::string& appVersion) {
    std::ostringstream oss;
    oss << "// Auto-generated standalone MUZ v" << MUZ_VERSION << " launcher for '" << appName << "' v" << appVersion << "\n"
        << "// Embeds validated MUZBC001 bytecode + baked execution policy.\n"
        << "#include \"muz/bytecode.hpp\"\n"
        << "#include \"muz/common.hpp\"\n"
        << "#include \"muz/runtime_env.hpp\"\n"
        << "#include \"muz/stdlib.hpp\"\n"
        << "#include \"muz/vm.hpp\"\n"
        << "#include <cstdint>\n"
        << "#include <iostream>\n"
        << "#include <string>\n"
        << "#include <vector>\n\n"
        << "static const std::uint8_t kEmbeddedBytecode[] = {\n";
    for (std::size_t i = 0; i < bcBytes.size(); ++i) {
        if (i % 16 == 0) oss << "    ";
        oss << static_cast<unsigned>(bcBytes[i]);
        if (i + 1 < bcBytes.size()) oss << ",";
        if ((i + 1) % 16 == 0 || i + 1 == bcBytes.size()) oss << "\n";
    }
    if (bcBytes.empty()) oss << "    0\n";
    oss << "};\n\n"
        << "int main(int argc, char** argv) {\n"
        << "    std::vector<std::uint8_t> bytes(kEmbeddedBytecode, kEmbeddedBytecode + " << bcBytes.size() << ");\n"
        << "    muz::BytecodeProgram prog;\n"
        << "    std::string err;\n"
        << "    if (!muz::deserializeBytecode(bytes, muz::StdLib::builtins().size(), prog, err)) {\n"
        << "        std::cerr << \"[MUZ launcher error] Invalid embedded bytecode: \" << err << \"\\n\";\n"
        << "        return 4;\n"
        << "    }\n"
        << "    muz::RuntimePolicy policy;\n"
        << "    policy.executableName = (argc > 0 && argv[0]) ? argv[0] : " << cppStringLiteral(appName) << ";\n"
        << "    for (int i = 1; i < argc; ++i) policy.scriptArgs.emplace_back(argv[i]);\n"
        << "    policy.sandboxStrict = " << (env.sandboxStrict ? "true" : "false") << ";\n"
        << "    policy.allowEnv = " << ((env.allowEnv && !env.sandboxStrict) ? "true" : "false") << ";\n"
        << "    policy.allowChdir = " << ((env.allowChdir && !env.sandboxStrict) ? "true" : "false") << ";\n"
        << "    policy.allowFfi = false;\n"
        << "    policy.maxFileBytes = " << env.maxFileBytes << "ULL;\n"
        << "    policy.maxJsonDepth = " << env.maxJsonDepth << "ULL;\n"
        << "    policy.maxJsonBytes = " << env.maxJsonBytes << "ULL;\n"
        << "    policy.maxTasks = " << env.maxTasks << "ULL;\n"
        << "    policy.maxGeneratorDepth = " << env.maxGeneratorDepth << "ULL;\n";
    if (!env.sandboxStrict) {
        for (const auto& k : env.allowedEnvKeys) {
            oss << "    policy.allowEnvKey(" << cppStringLiteral(k) << ");\n";
        }
        for (const auto& [k, v] : env.envVars) {
            oss << "    policy.setEnvOverride(" << cppStringLiteral(k) << ", " << cppStringLiteral(v) << ");\n";
        }
    }
    if (!env.sandboxStrict) {
        for (const auto& r : env.fsRoots) {
            oss << "    policy.addFsRoot(" << cppStringLiteral(r) << ");\n";
        }
    }
    oss << "    muz::DiagnosticEngine diag;\n"
        << "    muz::VirtualMachine vm(diag, std::cout, std::cin);\n"
        << "    vm.setPolicy(std::move(policy));\n"
        << "    vm.setMaxMemoryBytes(" << env.maxMemoryBytes << "ULL);\n"
        << "    vm.setMaxSteps(" << env.maxSteps << "ULL);\n"
        << "    vm.setMaxCallDepth(" << env.maxCallDepth << "ULL);\n"
        << "    bool ok = vm.execute(prog);\n"
        << "    if (diag.hasErrors()) {\n"
        << "        diag.printAll(std::cerr);\n"
        << "    }\n"
        << "    if (vm.exitRequested()) return vm.exitCode();\n"
        << "    return ok ? 0 : 3;\n"
        << "}\n";
    return oss.str();
}

std::string findProjectIncludeDir() {
    std::error_code ec;
    if (fs::exists("include/muz/vm.hpp", ec)) return fs::absolute("include").generic_string();
    std::string exeDir = currentExecutableDir();
    if (!exeDir.empty()) {
        for (const fs::path& base : {fs::path(exeDir).parent_path(), fs::path(exeDir).parent_path().parent_path()}) {
            fs::path cand = base / "include";
            ec.clear();
            if (fs::exists(cand / "muz/vm.hpp", ec)) return cand.generic_string();
        }
    }
    return "";
}

std::string findCoreStaticLib() {
    std::error_code ec;
    const std::vector<std::string> relCandidates = {
        "build/libmuz_core.a",
        "build/muz_core.lib",
        "build/Release/muz_core.lib",
        "build/Debug/muz_core.lib"
    };
    for (const auto& rel : relCandidates) {
        ec.clear();
        if (fs::exists(rel, ec)) return fs::absolute(rel).generic_string();
    }
    std::string exeDir = currentExecutableDir();
    if (!exeDir.empty()) {
        for (const char* name : {"libmuz_core.a", "muz_core.lib"}) {
            fs::path cand = fs::path(exeDir) / name;
            ec.clear();
            if (fs::exists(cand, ec)) return cand.generic_string();
        }
    }
    return "";
}

DictKey strKey(const std::string& k) {
    DictKey dk;
    dk.kind = DictKey::Kind::String;
    dk.strVal = k;
    return dk;
}
void setVal(const std::shared_ptr<DictData>& d, const std::string& k, Value v) {
    d->set(strKey(k), Value::makeString(k), std::move(v));
}
void setStr(const std::shared_ptr<DictData>& d, const std::string& k, const std::string& v) {
    setVal(d, k, Value::makeString(v));
}
void setInt(const std::shared_ptr<DictData>& d, const std::string& k, std::int64_t v) {
    setVal(d, k, Value::makeInt(v));
}
void setBool(const std::shared_ptr<DictData>& d, const std::string& k, bool v) {
    setVal(d, k, Value::makeBool(v));
}
std::string toJsonStr(const Value& v, bool pretty = false) {
    std::string out, err;
    if (!stringifyJson(v, out, err, pretty, 2, JsonLimits{32, 1024 * 1024})) return "{}";
    return out;
}
std::string getStr(const std::shared_ptr<DictData>& d, const std::string& k, const std::string& def = "") {
    if (const Value* v = d->find(strKey(k)); v && v->isString()) return v->asString();
    return def;
}
bool getBool(const std::shared_ptr<DictData>& d, const std::string& k, bool def = false) {
    if (const Value* v = d->find(strKey(k)); v && v->isBool()) return v->asBool();
    return def;
}
std::size_t getSize(const std::shared_ptr<DictData>& d, const std::string& k, std::size_t def = 0) {
    if (const Value* v = d->find(strKey(k)); v && v->isInt() && v->asInt() >= 0) return static_cast<std::size_t>(v->asInt());
    return def;
}
std::vector<std::string> getStrArr(const std::shared_ptr<DictData>& d, const std::string& k) {
    std::vector<std::string> out;
    if (const Value* v = d->find(strKey(k)); v && v->isArray() && v->asArray()) {
        for (const auto& item : *v->asArray()) {
            if (item.isString()) out.push_back(item.asString());
        }
    }
    return out;
}

std::shared_ptr<DictData> manifestToDict(const AppPackageManifest& m) {
    auto d = std::make_shared<DictData>();
    setInt(d, "formatVersion", static_cast<std::int64_t>(m.formatVersion));
    setStr(d, "name", m.name);
    setStr(d, "version", m.version);
    setStr(d, "description", m.description);
    setStr(d, "entry", m.entry);
    setStr(d, "targetPlatform", m.targetPlatform);
    setStr(d, "runtimeRequirement", m.runtimeRequirement);
    setStr(d, "buildProfile", m.buildProfile);
    setBool(d, "portable", m.portable);
    setStr(d, "environment", m.environment);
    setStr(d, "bytecodeFile", m.bytecodeFile);
    setStr(d, "bytecodeSha256", m.bytecodeSha256);
    setStr(d, "launcherFile", m.launcherFile);
    setStr(d, "launcherSha256", m.launcherSha256);

    auto deps = std::make_shared<DictData>();
    for (const auto& [k, v] : m.dependencies) setStr(deps, k, v);
    setVal(d, "dependencies", Value::makeDict(deps));

    auto resArr = std::make_shared<ArrayData>();
    for (const auto& r : m.resources) resArr->push_back(Value::makeString(r));
    setVal(d, "resources", Value::makeArray(resArr));

    auto perms = std::make_shared<DictData>();
    auto fsArr = std::make_shared<ArrayData>();
    for (const auto& f : m.permissions.fsRoots) fsArr->push_back(Value::makeString(f));
    setVal(perms, "fsRoots", Value::makeArray(fsArr));
    setBool(perms, "allowEnv", m.permissions.allowEnv);
    auto ekArr = std::make_shared<ArrayData>();
    for (const auto& k : m.permissions.allowedEnvKeys) ekArr->push_back(Value::makeString(k));
    setVal(perms, "allowedEnvKeys", Value::makeArray(ekArr));
    setBool(perms, "allowChdir", m.permissions.allowChdir);
    setBool(perms, "allowFfi", m.permissions.allowFfi);
    auto ffiArr = std::make_shared<ArrayData>();
    for (const auto& l : m.permissions.allowedFfiLibraries) ffiArr->push_back(Value::makeString(l));
    setVal(perms, "allowedFfiLibraries", Value::makeArray(ffiArr));
    setBool(perms, "sandboxStrict", m.permissions.sandboxStrict);
    setInt(perms, "maxMemoryBytes", static_cast<std::int64_t>(m.permissions.maxMemoryBytes));
    setInt(perms, "maxSteps", static_cast<std::int64_t>(m.permissions.maxSteps));
    setInt(perms, "maxCallDepth", static_cast<std::int64_t>(m.permissions.maxCallDepth));
    setInt(perms, "maxFileBytes", static_cast<std::int64_t>(m.permissions.maxFileBytes));
    setVal(d, "permissions", Value::makeDict(perms));

    auto hashes = std::make_shared<DictData>();
    for (const auto& [k, v] : m.fileHashes) setStr(hashes, k, v);
    setVal(d, "fileHashes", Value::makeDict(hashes));
    return d;
}

bool parseAppManifestJson(const std::string& jsonText, AppPackageManifest& out, std::string& outErr) {
    Value parsed;
    if (!parseJson(jsonText, parsed, outErr, JsonLimits{32, 4ULL * 1024ULL * 1024ULL})) {
        return false;
    }
    if (!parsed.isDict() || !parsed.asDict()) {
        outErr = "app-manifest.json must be a JSON object.";
        return false;
    }
    auto d = parsed.asDict();
    out.formatVersion = static_cast<std::uint32_t>(getSize(d, "formatVersion", 0));
    out.name = getStr(d, "name");
    out.version = getStr(d, "version");
    out.description = getStr(d, "description");
    out.entry = getStr(d, "entry", "src/main.muz");
    out.targetPlatform = getStr(d, "targetPlatform");
    out.runtimeRequirement = getStr(d, "runtimeRequirement", ">=0.9.4");
    out.buildProfile = getStr(d, "buildProfile", "release");
    out.portable = getBool(d, "portable", false);
    out.environment = getStr(d, "environment", "production");
    out.bytecodeFile = getStr(d, "bytecodeFile", "app.mbc");
    out.bytecodeSha256 = getStr(d, "bytecodeSha256");
    out.launcherFile = getStr(d, "launcherFile");
    out.launcherSha256 = getStr(d, "launcherSha256");
    out.resources = getStrArr(d, "resources");

    if (const Value* v = d->find(strKey("dependencies")); v && v->isDict() && v->asDict()) {
        for (const auto& [k, dv] : v->asDict()->entries) {
            if (k.isString() && dv.isString()) {
                out.dependencies[k.asString()] = dv.asString();
            }
        }
    }
    if (const Value* v = d->find(strKey("permissions")); v && v->isDict() && v->asDict()) {
        auto pd = v->asDict();
        out.permissions.fsRoots = getStrArr(pd, "fsRoots");
        out.permissions.allowEnv = getBool(pd, "allowEnv", false);
        out.permissions.allowedEnvKeys = getStrArr(pd, "allowedEnvKeys");
        out.permissions.allowChdir = getBool(pd, "allowChdir", false);
        out.permissions.allowFfi = getBool(pd, "allowFfi", false);
        out.permissions.allowedFfiLibraries = getStrArr(pd, "allowedFfiLibraries");
        out.permissions.sandboxStrict = getBool(pd, "sandboxStrict", false);
        out.permissions.maxMemoryBytes = getSize(pd, "maxMemoryBytes", 32ULL * 1024ULL * 1024ULL);
        out.permissions.maxSteps = getSize(pd, "maxSteps", 10000000ULL);
        out.permissions.maxCallDepth = getSize(pd, "maxCallDepth", 256);
        out.permissions.maxFileBytes = getSize(pd, "maxFileBytes", 4ULL * 1024ULL * 1024ULL);
    }
    if (const Value* v = d->find(strKey("fileHashes")); v && v->isDict() && v->asDict()) {
        for (const auto& [k, hv] : v->asDict()->entries) {
            if (k.isString() && hv.isString()) {
                out.fileHashes[k.asString()] = hv.asString();
            }
        }
    }
    if (out.name.empty() || !isValidPackageName(out.name)) {
        outErr = "Invalid package name in app-manifest.json: '" + out.name + "'.";
        return false;
    }
    SemVer sv;
    if (!parseSemVer(out.version, sv, outErr)) {
        outErr = "Invalid version in app-manifest.json: " + outErr;
        return false;
    }
    return true;
}

bool serializeAppArchive(const std::vector<std::pair<std::string, std::string>>& entries,
                         std::string& outBytes,
                         std::string& outSha256,
                         std::string& outErr,
                         std::size_t maxFiles,
                         std::size_t maxTotalBytes) {
    if (entries.size() > maxFiles) {
        outErr = "Archive entry count exceeds maximum (" + std::to_string(maxFiles) + ").";
        return false;
    }
    std::vector<std::pair<std::string, std::string>> sorted = entries;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });
    std::size_t total = 0;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        if (!isSafeRelativeArchivePath(sorted[i].first)) {
            outErr = "Unsafe archive path rejected: '" + sorted[i].first + "'.";
            return false;
        }
        if (i > 0 && sorted[i].first == sorted[i - 1].first) {
            outErr = "Duplicate file path rejected in archive: '" + sorted[i].first + "'.";
            return false;
        }
        if (total + sorted[i].second.size() > maxTotalBytes) {
            outErr = "Archive total size exceeds maximum (" + std::to_string(maxTotalBytes) + " bytes).";
            return false;
        }
        total += sorted[i].second.size();
    }

    std::string buf;
    buf.append(kAppMagic, 8);
    writeU32BE(buf, MUZ_APP_PACKAGE_FORMAT_VERSION);
    writeU32BE(buf, static_cast<std::uint32_t>(sorted.size()));
    for (const auto& [rel, content] : sorted) {
        writeU32BE(buf, static_cast<std::uint32_t>(rel.size()));
        buf.append(rel);
        writeU32BE(buf, static_cast<std::uint32_t>(content.size()));
        buf.append(content);
    }
    outBytes = std::move(buf);
    outSha256 = sha256Hex(outBytes);
    return true;
}

bool deserializeAppArchive(const std::string& bytes,
                           std::uint32_t& outFormatVersion,
                           std::vector<std::pair<std::string, std::string>>& outEntries,
                           std::string& outErr,
                           std::size_t maxFiles,
                           std::size_t maxTotalBytes) {
    outEntries.clear();
    if (bytes.size() < 16 || bytes.compare(0, 8, kAppMagic) != 0) {
        outErr = "Invalid application package header; expected 'MUZAPP01'.";
        return false;
    }
    std::size_t off = 8;
    if (!readU32BE(bytes, off, outFormatVersion)) {
        outErr = "Truncated package format version.";
        return false;
    }
    auto compat = checkPackageFormatCompatibility(outFormatVersion);
    if (!compat.ok) {
        outErr = compat.message;
        return false;
    }
    std::uint32_t count = 0;
    if (!readU32BE(bytes, off, count)) {
        outErr = "Truncated package file count.";
        return false;
    }
    if (count > maxFiles) {
        outErr = "Package contains too many files (" + std::to_string(count) + " > " + std::to_string(maxFiles) + ").";
        return false;
    }
    std::size_t total = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t pathLen = 0;
        if (!readU32BE(bytes, off, pathLen) || off + pathLen > bytes.size()) {
            outErr = "Truncated package entry path.";
            return false;
        }
        std::string rel = bytes.substr(off, pathLen);
        off += pathLen;
        if (!isSafeRelativeArchivePath(rel)) {
            outErr = "Unsafe archive path rejected (possible path traversal): '" + rel + "'.";
            return false;
        }
        for (const auto& existing : outEntries) {
            if (existing.first == rel) {
                outErr = "Duplicate file entry rejected in package: '" + rel + "'.";
                return false;
            }
        }
        std::uint32_t dataLen = 0;
        if (!readU32BE(bytes, off, dataLen) || off + dataLen > bytes.size()) {
            outErr = "Truncated package entry data for '" + rel + "'.";
            return false;
        }
        if (total + dataLen > maxTotalBytes) {
            outErr = "Package extracted size exceeds maximum limit (" + std::to_string(maxTotalBytes) + " bytes).";
            return false;
        }
        std::string data = bytes.substr(off, dataLen);
        off += dataLen;
        total += dataLen;
        outEntries.emplace_back(std::move(rel), std::move(data));
    }
    if (off != bytes.size()) {
        outErr = "Package contains unexpected trailing bytes.";
        return false;
    }
    return true;
}

bool pathHasSymlinkInside(const fs::path& baseDir, const std::string& relPath, std::string& outErr) {
    std::error_code ec;
    fs::path cur = baseDir;
    fs::path rel(relPath);
    for (const auto& part : rel) {
        if (part.empty() || part == ".") continue;
        cur /= part;
        auto st = fs::symlink_status(cur, ec);
        if (!ec && st.type() == fs::file_type::symlink) {
            outErr = "Refusing symlink path component: '" + relPath + "'.";
            return true;
        }
    }
    return false;
}

bool isPathStrictlyInside(const fs::path& child, const fs::path& base) {
    std::string c = child.generic_string();
    std::string b = base.generic_string();
    if (b.size() > 1 && b.back() == '/') b.pop_back();
    if (b == "/") return c.size() > 1 && c[0] == '/';
    return c.size() > b.size() && c.compare(0, b.size(), b) == 0 && c[b.size()] == '/';
}

bool isPathEqualOrInside(const fs::path& child, const fs::path& base) {
    std::string c = child.generic_string();
    std::string b = base.generic_string();
    if (b.size() > 1 && b.back() == '/') b.pop_back();
    if (c.size() > 1 && c.back() == '/') c.pop_back();
    if (c == b) return true;
    return isPathStrictlyInside(c, b);
}

#if (defined(__unix__) || defined(__APPLE__)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__)
bool runCompilerDirect(const std::string& compilerPath,
                       const std::vector<std::string>& args,
                       std::string& outCombined,
                       int& outExitCode) {
    outCombined.clear();
    outExitCode = -1;
    int pipefd[2];
    if (::pipe(pipefd) != 0) return false;
    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return false;
    }
    if (pid == 0) {
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::dup2(pipefd[1], STDERR_FILENO);
        ::close(pipefd[1]);
        int devNull = ::open("/dev/null", O_RDONLY);
        if (devNull >= 0) {
            ::dup2(devNull, STDIN_FILENO);
            ::close(devNull);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 2);
        argv.push_back(const_cast<char*>(compilerPath.c_str()));
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execv(compilerPath.c_str(), argv.data());
        _exit(127);
    }
    ::close(pipefd[1]);
    char buf[512];
    for (;;) {
        ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
        if (n > 0) outCombined.append(buf, static_cast<std::size_t>(n));
        else if (n == 0) break;
        else if (errno != EINTR) break;
    }
    ::close(pipefd[0]);
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return false;
    }
    if (WIFEXITED(status)) outExitCode = WEXITSTATUS(status);
    else outExitCode = 128;
    return true;
}
#elif defined(_WIN32)
bool runCompilerDirect(const std::string& compilerPath,
                       const std::vector<std::string>& args,
                       std::string& outCombined,
                       int& outExitCode) {
    outCombined.clear();
    outExitCode = -1;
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

    std::string exeNative = fs::path(compilerPath).make_preferred().string();
    std::string cmdLine = quoteWinArg(exeNative);
    for (const auto& a : args) {
        cmdLine.push_back(' ');
        cmdLine += quoteWinArg(a);
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;
    HANDLE pipeRead = nullptr, pipeWrite = nullptr;
    if (!CreatePipe(&pipeRead, &pipeWrite, &sa, 0)) return false;
    SetHandleInformation(pipeRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = pipeWrite;
    si.hStdError = pipeWrite;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    std::vector<char> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back('\0');
    BOOL ok = CreateProcessA(exeNative.c_str(), mutableCmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(pipeWrite);
    if (!ok) {
        CloseHandle(pipeRead);
        return false;
    }

    char buf[512];
    DWORD got = 0;
    while (ReadFile(pipeRead, buf, sizeof(buf), &got, nullptr) && got > 0) {
        outCombined.append(buf, static_cast<std::size_t>(got));
    }
    CloseHandle(pipeRead);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    outExitCode = static_cast<int>(exitCode);
    return true;
}
#endif

} // namespace

AppBuildResult buildApplication(const AppBuildConfig& cfg) {
    auto t0 = std::chrono::steady_clock::now();
    AppBuildResult res;
    res.mode = cfg.mode.empty() ? "bytecode" : cfg.mode;
    if (res.mode == "executable") res.mode = "launcher";
    res.buildProfile = cfg.release ? "release" : "debug";
    res.environment = cfg.envName.empty() ? "production" : cfg.envName;

    HostPlatformInfo host = detectHostPlatform();
    res.targetId = cfg.targetId.empty() ? host.targetId : cfg.targetId;

    TargetSpec target;
    if (!findTargetSpec(res.targetId, target)) {
        res.error = "Unknown build target '" + res.targetId + "'. Run 'muz targets' to list supported targets.";
        return res;
    }
    bool isWasmTarget = (res.targetId == "wasm32" || res.targetId == "wasm32-wasi" || res.mode == "wasm");
    if (res.mode != "bytecode" && res.mode != "launcher" && res.mode != "wasm") {
        res.error = "Unknown build mode '" + cfg.mode + "'. Expected 'bytecode', 'launcher', 'executable', or 'wasm'.";
        return res;
    }
    if (isWasmTarget) {
        res.mode = "wasm";
        if (res.targetId != "wasm32" && res.targetId != "wasm32-wasi") {
            res.targetId = "wasm32-wasi";
        }
        target.id = res.targetId;
    }
    if (res.mode == "launcher" && !target.available) {
        res.error = "Cannot build native launcher for target '" + res.targetId + "': " + target.notes;
        return res;
    }
    if (res.mode == "launcher" && res.targetId != host.targetId) {
        res.error = "Cross-target launcher linking for '" + res.targetId +
                    "' requires a matching cross-compiled libmuz_core.a (not present on host '" + host.targetId + "'). "
                    "Use '--mode bytecode' for portable MUZBC001 output.";
        return res;
    }

    std::error_code ec;
    fs::path projCanon = fs::weakly_canonical(fs::path(cfg.projectDir), ec);
    if (ec) projCanon = fs::absolute(fs::path(cfg.projectDir), ec).lexically_normal();

    PackageManifest manifest;
    std::string err;
    fs::path manifestPath = projCanon / "muz.toml";
    if (fs::exists(manifestPath, ec)) {
        if (!loadManifestFile(manifestPath.generic_string(), manifest, err)) {
            res.error = "Manifest error: " + err;
            return res;
        }
        res.projectName = manifest.name;
        res.version = manifest.version;
        res.entryFile = cfg.entryOverride.empty()
                            ? (manifest.entry.empty() ? "src/main.muz" : manifest.entry)
                            : cfg.entryOverride;
    } else {
        res.projectName = sanitizeName(projCanon.filename().generic_string());
        res.version = "0.1.0";
        if (!cfg.entryOverride.empty()) res.entryFile = cfg.entryOverride;
        else if (fs::exists(projCanon / "src/main.muz", ec)) res.entryFile = "src/main.muz";
        else if (fs::exists(projCanon / "main.muz", ec)) res.entryFile = "main.muz";
        else {
            res.error = "No muz.toml or entry .muz file found in '" + projCanon.generic_string() + "'.";
            return res;
        }
    }

    EnvironmentStore store;
    if (!loadEnvironmentStore(projCanon.generic_string(), store, err)) {
        res.error = err;
        return res;
    }
    const ExecutionEnvironment* env = findEnvironment(store, res.environment);
    if (!env) {
        res.error = "Unknown execution environment '" + res.environment + "'.";
        return res;
    }
    RuntimePolicy policy;
    if (!toRuntimePolicy(*env, projCanon.generic_string(), policy, err)) {
        res.error = err;
        return res;
    }

    if (fs::path(res.entryFile).is_relative() && !isSafeRelativeArchivePath(res.entryFile)) {
        res.error = "Unsafe relative entry path rejected: '" + res.entryFile + "'.";
        return res;
    }
    if (res.mode == "bytecode" && !target.available) {
        res.warnings.push_back("Target '" + res.targetId +
                               "' toolchain is unavailable on host '" + host.targetId +
                               "'. Generated portable MUZBC001 bytecode; runtime execution on target was NOT tested.");
    }
    fs::path entryAbs = fs::path(res.entryFile).is_relative() ? (projCanon / res.entryFile) : fs::path(res.entryFile);
    if (!fs::exists(entryAbs, ec)) {
        res.error = "Entry file not found: '" + entryAbs.generic_string() + "'.";
        return res;
    }

    if (res.mode == "wasm") {
        fs::path outAbs = fs::path(cfg.outDir).is_relative() ? (projCanon / cfg.outDir) : fs::path(cfg.outDir);
        fs::create_directories(outAbs, ec);
        if (ec) {
            res.error = "Failed to create output directory '" + outAbs.generic_string() + "': " + ec.message();
            return res;
        }
        WasmCompileOptions wopts;
        wopts.wasi = (res.targetId == "wasm32-wasi");
        auto wres = compileMuzFileToWasm(entryAbs.generic_string(), wopts);
        if (!wres.ok) {
            res.error = "WebAssembly compilation failed: " + wres.error;
            return res;
        }
        std::string safeName = sanitizeName(res.projectName);
        fs::path wasmFile = outAbs / (safeName + ".wasm");
        std::string wasmStr(reinterpret_cast<const char*>(wres.wasmBytes.data()), wres.wasmBytes.size());
        if (!writeBinaryFile(wasmFile, wasmStr, err)) {
            res.error = err;
            return res;
        }
        res.wasmPath = wasmFile.generic_string();
        res.wasmBytes = wres.wasmBytes.size();
        res.wasmSha256 = wres.sha256;
        res.usesWasi = wres.usesWasi;
        res.functionCount = wres.functionCount;
        res.globalCount = wres.globalCount;
        res.warnings.insert(res.warnings.end(), wres.warnings.begin(), wres.warnings.end());

        auto bm = std::make_shared<DictData>();
        setStr(bm, "name", res.projectName);
        setStr(bm, "version", res.version);
        setStr(bm, "muzVersion", MUZ_VERSION);
        setStr(bm, "runtimeRequirement", std::string(">=") + MUZ_VERSION);
        setStr(bm, "target", res.targetId);
        setStr(bm, "mode", res.mode);
        setStr(bm, "profile", res.buildProfile);
        setStr(bm, "environment", res.environment);
        setStr(bm, "entry", res.entryFile);
        setStr(bm, "wasmFile", wasmFile.filename().generic_string());
        setStr(bm, "wasmSha256", res.wasmSha256);
        setInt(bm, "wasmBytes", static_cast<std::int64_t>(res.wasmBytes));
        setVal(bm, "usesWasi", Value::makeBool(res.usesWasi));
        setStr(bm, "wasmBackend", "native-wasm-mvp-v1");
        fs::path bmPath = outAbs / "build-manifest.json";
        if (!writeBinaryFile(bmPath, toJsonStr(Value::makeDict(bm), true) + "\n", err)) {
            res.error = err;
            return res;
        }
        res.manifestPath = bmPath.generic_string();
        res.ok = true;
        auto t1 = std::chrono::steady_clock::now();
        res.durationMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
        return res;
    }

    MuzEngine engine;
    engine.setPolicy(policy);
    DiagnosticEngine diag;
    auto art = engine.compileFile(entryAbs.generic_string(), diag);
    if (!art.ok || diag.hasErrors()) {
        std::ostringstream dss;
        diag.printAll(dss);
        res.error = dss.str().empty() ? "Compilation failed." : dss.str();
        return res;
    }

    std::vector<std::uint8_t> bcBytes;
    if (!serializeBytecode(art.bytecode, bcBytes, err)) {
        res.error = err;
        return res;
    }
    std::string bcStr(reinterpret_cast<const char*>(bcBytes.data()), bcBytes.size());

    fs::path outAbs = fs::path(cfg.outDir).is_relative() ? (projCanon / cfg.outDir) : fs::path(cfg.outDir);
    fs::create_directories(outAbs, ec);
    if (ec) {
        res.error = "Failed to create output directory '" + outAbs.generic_string() + "': " + ec.message();
        return res;
    }

    std::string safeName = sanitizeName(res.projectName);
    fs::path bcFile = outAbs / (safeName + ".mbc");
    if (!writeBinaryFile(bcFile, bcStr, err)) {
        res.error = err;
        return res;
    }

    res.bytecodePath = bcFile.generic_string();
    res.bytecodeBytes = bcBytes.size();
    res.bytecodeSha256 = sha256Hex(bcStr);
    res.functionCount = art.bytecode.functions.size();
    res.globalCount = art.bytecode.globalCount;
    res.moduleCount = art.bytecode.modules.size();

    if (res.mode == "launcher") {
        std::string incDir = findProjectIncludeDir();
        std::string coreLib = findCoreStaticLib();
        if (incDir.empty() || coreLib.empty()) {
            res.error = "Native launcher generation requires 'include/muz/' and 'build/libmuz_core.a'. Run 'make -j4 all' first.";
            return res;
        }
        std::string tmpDir;
        if (!createSafeTempDirectory("muz_launcher", tmpDir, err)) {
            res.error = err;
            return res;
        }
        fs::path launcherSrc = fs::path(tmpDir) / "launcher.cpp";
        std::string srcText = generateLauncherCpp(bcBytes, *env, res.projectName, res.version);
        if (!writeBinaryFile(launcherSrc, srcText, err)) {
            fs::remove_all(tmpDir, ec);
            res.error = err;
            return res;
        }
        fs::path launcherBin = outAbs / (safeName + target.exeSuffix);
#if (defined(__unix__) || defined(__APPLE__)) && !defined(__wasi__) && !defined(__EMSCRIPTEN__)
        std::vector<std::string> compArgs;
        compArgs.push_back("-std=c++20");
        if (cfg.release) {
            compArgs.push_back("-O2");
        } else {
            compArgs.push_back("-O0");
            compArgs.push_back("-g");
        }
        compArgs.push_back("-I" + incDir);
        compArgs.push_back(launcherSrc.generic_string());
        compArgs.push_back(coreLib);
        compArgs.push_back("-ldl");
        compArgs.push_back("-pthread");
        compArgs.push_back("-o");
        compArgs.push_back(launcherBin.generic_string());
        std::string compOut;
        int rc = -1;
        bool launched = runCompilerDirect(target.resolvedToolchainPath, compArgs, compOut, rc);
        fs::remove_all(tmpDir, ec);
        if (!launched) {
            res.error = "Failed to invoke compiler toolchain '" + target.resolvedToolchainPath + "'.";
            return res;
        }
        if (rc != 0) {
            res.error = "Launcher compilation failed:\n" + compOut;
            return res;
        }
#elif defined(_WIN32)
        std::string compName = fs::path(target.resolvedToolchainPath).filename().string();
        std::string lowerName = compName;
        for (char& c : lowerName) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        bool isMsvc = (lowerName == "cl.exe" || lowerName == "cl");
        std::vector<std::string> compArgs;
        if (isMsvc) {
            compArgs.push_back("/nologo");
            compArgs.push_back("/std:c++20");
            compArgs.push_back("/EHsc");
            compArgs.push_back("/utf-8");
            compArgs.push_back(cfg.release ? "/O2" : "/Od");
            if (!cfg.release) compArgs.push_back("/Zi");
            compArgs.push_back("/I" + fs::path(incDir).make_preferred().string());
            compArgs.push_back(fs::path(launcherSrc).make_preferred().string());
            compArgs.push_back(fs::path(coreLib).make_preferred().string());
            compArgs.push_back("/Fe:" + fs::path(launcherBin).make_preferred().string());
            compArgs.push_back("/Fo:" + fs::path(tmpDir).make_preferred().string() + "\\");
        } else {
            compArgs.push_back("-std=c++20");
            if (cfg.release) {
                compArgs.push_back("-O2");
            } else {
                compArgs.push_back("-O0");
                compArgs.push_back("-g");
            }
            compArgs.push_back("-I" + incDir);
            compArgs.push_back(launcherSrc.generic_string());
            compArgs.push_back(coreLib);
            compArgs.push_back("-static");
            compArgs.push_back("-o");
            compArgs.push_back(launcherBin.generic_string());
        }
        std::string compOut;
        int rc = -1;
        bool launched = runCompilerDirect(target.resolvedToolchainPath, compArgs, compOut, rc);
        fs::remove_all(tmpDir, ec);
        if (!launched) {
            res.error = "Failed to invoke compiler toolchain '" + target.resolvedToolchainPath + "'.";
            return res;
        }
        if (rc != 0) {
            res.error = "Launcher compilation failed:\n" + compOut;
            return res;
        }
#else
        fs::remove_all(tmpDir, ec);
        res.error = "Native launcher compilation is not supported on this host environment; use '--mode bytecode' or '--target wasm32-wasi'.";
        return res;
#endif
        std::string binData;
        if (!readBinaryFile(launcherBin, binData, err)) {
            res.error = err;
            return res;
        }
        res.launcherPath = launcherBin.generic_string();
        res.launcherBytes = binData.size();
        res.launcherSha256 = sha256Hex(binData);
    }

    auto bm = std::make_shared<DictData>();
    setStr(bm, "name", res.projectName);
    setStr(bm, "version", res.version);
    setStr(bm, "muzVersion", MUZ_VERSION);
    setStr(bm, "runtimeRequirement", std::string(">=") + MUZ_VERSION);
    setInt(bm, "bytecodeFormatVersion", static_cast<std::int64_t>(MUZ_BYTECODE_FORMAT_VERSION));
    setStr(bm, "target", res.targetId);
    setStr(bm, "mode", res.mode);
    setStr(bm, "profile", res.buildProfile);
    setStr(bm, "environment", res.environment);
    setStr(bm, "entry", res.entryFile);
    setStr(bm, "bytecodeFile", bcFile.filename().generic_string());
    setStr(bm, "bytecodeSha256", res.bytecodeSha256);
    setInt(bm, "bytecodeBytes", static_cast<std::int64_t>(res.bytecodeBytes));
    if (!res.launcherPath.empty()) {
        setStr(bm, "launcherFile", fs::path(res.launcherPath).filename().generic_string());
        setStr(bm, "launcherSha256", res.launcherSha256);
        setInt(bm, "launcherBytes", static_cast<std::int64_t>(res.launcherBytes));
    }
    if (!res.warnings.empty()) {
        auto wArr = std::make_shared<ArrayData>();
        for (const auto& w : res.warnings) wArr->push_back(Value::makeString(w));
        setVal(bm, "warnings", Value::makeArray(wArr));
    }
    fs::path bmPath = outAbs / "build-manifest.json";
    if (!writeBinaryFile(bmPath, toJsonStr(Value::makeDict(bm), true) + "\n", err)) {
        res.error = err;
        return res;
    }
    res.manifestPath = bmPath.generic_string();

    if (cfg.includePackage) {
        AppPackageConfig pcfg;
        pcfg.projectDir = projCanon.generic_string();
        pcfg.envName = res.environment;
        pcfg.targetId = res.targetId;
        pcfg.release = cfg.release;
        pcfg.portable = (res.mode == "launcher");
        pcfg.outPath = (outAbs / (safeName + "-" + res.version + ".muzapp")).generic_string();
        auto pr = createAppPackage(pcfg);
        if (!pr.ok) {
            res.error = pr.error;
            return res;
        }
        res.packagePath = pr.packagePath;
    }

    res.ok = true;
    auto t1 = std::chrono::steady_clock::now();
    res.durationMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

AppPackageResult createAppPackage(const AppPackageConfig& cfg) {
    auto t0 = std::chrono::steady_clock::now();
    AppPackageResult res;

    AppBuildConfig bcfg;
    bcfg.projectDir = cfg.projectDir;
    bcfg.envName = cfg.envName;
    bcfg.targetId = cfg.targetId;
    bcfg.release = cfg.release;
    bcfg.mode = cfg.portable ? "launcher" : "bytecode";

    std::string tmpOut;
    std::string err;
    if (!createSafeTempDirectory("muz_pkg_build", tmpOut, err)) {
        res.error = err;
        return res;
    }
    bcfg.outDir = tmpOut;
    auto build = buildApplication(bcfg);
    std::error_code ec;
    if (!build.ok) {
        fs::remove_all(tmpOut, ec);
        res.error = build.error;
        return res;
    }

    AppPackageManifest m;
    m.formatVersion = MUZ_APP_PACKAGE_FORMAT_VERSION;
    m.name = build.projectName;
    m.version = build.version;
    m.entry = build.entryFile;
    m.targetPlatform = build.targetId;
    m.runtimeRequirement = std::string(">=") + MUZ_VERSION;
    m.buildProfile = build.buildProfile;
    m.portable = cfg.portable;
    m.environment = build.environment;
    m.bytecodeFile = "app.mbc";
    m.bytecodeSha256 = build.bytecodeSha256;

    PackageManifest projManifest;
    fs::path projCanon = fs::canonical(fs::path(cfg.projectDir), ec);
    if (ec) projCanon = fs::weakly_canonical(fs::path(cfg.projectDir), ec);
    if (ec) projCanon = fs::absolute(fs::path(cfg.projectDir), ec).lexically_normal();
    std::vector<std::string> allResources;
    std::set<std::string> seenResources;
    auto addResource = [&](const std::string& r) {
        if (seenResources.insert(r).second) allResources.push_back(r);
    };
    if (fs::exists(projCanon / "muz.toml", ec)) {
        if (loadManifestFile((projCanon / "muz.toml").generic_string(), projManifest, err)) {
            m.description = projManifest.description;
            for (const auto& [k, v] : projManifest.dependencies) {
                m.dependencies[k] = v.versionConstraint;
            }
            for (const auto& r : projManifest.resources) {
                addResource(r);
            }
        }
    }
    for (const auto& r : cfg.resources) {
        addResource(r);
    }

    EnvironmentStore store;
    if (loadEnvironmentStore(projCanon.generic_string(), store, err)) {
        if (const auto* env = findEnvironment(store, build.environment)) {
            m.permissions.fsRoots = env->sandboxStrict ? std::vector<std::string>{} : env->fsRoots;
            m.permissions.allowEnv = env->allowEnv && !env->sandboxStrict;
            m.permissions.allowedEnvKeys = env->sandboxStrict ? std::vector<std::string>{} : env->allowedEnvKeys;
            m.permissions.allowChdir = env->allowChdir && !env->sandboxStrict;
            m.permissions.allowFfi = false; // Packaged apps deny arbitrary FFI unless host explicitly overrides
            m.permissions.sandboxStrict = env->sandboxStrict;
            m.permissions.maxMemoryBytes = env->maxMemoryBytes;
            m.permissions.maxSteps = env->maxSteps;
            m.permissions.maxCallDepth = env->maxCallDepth;
            m.permissions.maxFileBytes = env->maxFileBytes;
        }
    }

    std::vector<std::pair<std::string, std::string>> entries;
    std::string bcData;
    if (!readBinaryFile(build.bytecodePath, bcData, err)) {
        fs::remove_all(tmpOut, ec);
        res.error = err;
        return res;
    }
    m.fileHashes["app.mbc"] = sha256Hex(bcData);
    entries.emplace_back("app.mbc", std::move(bcData));

    if (cfg.portable && !build.launcherPath.empty()) {
        std::string lName = "bin/" + fs::path(build.launcherPath).filename().generic_string();
        std::string lData;
        if (!readBinaryFile(build.launcherPath, lData, err)) {
            fs::remove_all(tmpOut, ec);
            res.error = err;
            return res;
        }
        m.launcherFile = lName;
        m.launcherSha256 = sha256Hex(lData);
        m.fileHashes[lName] = m.launcherSha256;
        entries.emplace_back(lName, std::move(lData));
    }

    for (const auto& r : allResources) {
        if (!isSafeRelativeArchivePath(r)) {
            fs::remove_all(tmpOut, ec);
            res.error = "Unsafe resource path rejected: '" + r + "'.";
            return res;
        }
        if (pathHasSymlinkInside(projCanon, r, err)) {
            fs::remove_all(tmpOut, ec);
            res.error = err;
            return res;
        }
        fs::path rp = projCanon / r;
        auto lst = fs::symlink_status(rp, ec);
        if (ec || lst.type() == fs::file_type::symlink || lst.type() != fs::file_type::regular) {
            fs::remove_all(tmpOut, ec);
            res.error = "Included resource file not found or not a regular file: '" + r + "'.";
            return res;
        }
        fs::path rpCanon = fs::canonical(rp, ec);
        if (ec || !isPathStrictlyInside(rpCanon, projCanon)) {
            fs::remove_all(tmpOut, ec);
            res.error = "Resource path escapes project directory: '" + r + "'.";
            return res;
        }
        std::string rData;
        if (!readBinaryFile(rpCanon, rData, err)) {
            fs::remove_all(tmpOut, ec);
            res.error = err;
            return res;
        }
        std::string arcPath = "resources/" + r;
        m.resources.push_back(arcPath);
        m.fileHashes[arcPath] = sha256Hex(rData);
        entries.emplace_back(arcPath, std::move(rData));
    }

    fs::remove_all(tmpOut, ec);

    std::string mJson = toJsonStr(Value::makeDict(manifestToDict(m)), true) + "\n";
    entries.emplace_back("app-manifest.json", mJson);

    std::string arcBytes;
    std::string arcSha;
    if (!serializeAppArchive(entries, arcBytes, arcSha, err, cfg.maxFiles, cfg.maxTotalBytes)) {
        res.error = err;
        return res;
    }

    fs::path outFile;
    if (!cfg.outPath.empty()) {
        outFile = fs::path(cfg.outPath).is_relative() ? (projCanon / cfg.outPath) : fs::path(cfg.outPath);
    } else {
        outFile = projCanon / "dist" / (sanitizeName(m.name) + "-" + m.version + ".muzapp");
    }
    if (!writeBinaryFile(outFile, arcBytes, err)) {
        res.error = err;
        return res;
    }

    res.ok = true;
    res.packagePath = outFile.generic_string();
    res.sha256 = arcSha;
    res.sizeBytes = arcBytes.size();
    res.fileCount = entries.size();
    res.manifest = std::move(m);
    auto t1 = std::chrono::steady_clock::now();
    res.durationMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

AppPackageInspection inspectAppPackage(const std::string& packagePath) {
    AppPackageInspection insp;
    insp.packagePath = packagePath;
    std::string bytes;
    std::string err;
    if (!readBinaryFile(packagePath, bytes, err)) {
        insp.error = err;
        return insp;
    }
    insp.sizeBytes = bytes.size();
    insp.sha256 = sha256Hex(bytes);

    if (bytes.size() >= 8 && bytes.compare(0, 8, kAppMagic) == 0) {
        insp.formatKind = "muzapp";
        std::vector<std::pair<std::string, std::string>> entries;
        if (!deserializeAppArchive(bytes, insp.formatVersion, entries, err, 1024, 128ULL * 1024ULL * 1024ULL)) {
            insp.error = err;
            return insp;
        }
        insp.fileCount = entries.size();
        bool foundManifest = false;
        std::string manifestText;
        std::map<std::string, std::string> actualHashes;
        for (const auto& [rel, content] : entries) {
            insp.files.push_back(rel);
            actualHashes[rel] = sha256Hex(content);
            if (rel == "app-manifest.json") {
                foundManifest = true;
                manifestText = content;
            }
        }
        if (!foundManifest) {
            insp.error = "Package is missing required 'app-manifest.json'.";
            return insp;
        }
        if (!parseAppManifestJson(manifestText, insp.manifest, err)) {
            insp.error = err;
            return insp;
        }
        auto fmtCheck = checkPackageFormatCompatibility(insp.manifest.formatVersion);
        if (!fmtCheck.ok) {
            insp.error = fmtCheck.message;
            return insp;
        }
        if (fs::path(insp.manifest.entry).is_relative() && !isSafeRelativeArchivePath(insp.manifest.entry)) {
            insp.error = "Unsafe entry path in app-manifest.json: '" + insp.manifest.entry + "'.";
            return insp;
        }
        if (insp.manifest.bytecodeFile.empty() || !isSafeRelativeArchivePath(insp.manifest.bytecodeFile)) {
            insp.error = "Invalid bytecodeFile path in app-manifest.json: '" + insp.manifest.bytecodeFile + "'.";
            return insp;
        }
        if (!insp.manifest.launcherFile.empty() && !isSafeRelativeArchivePath(insp.manifest.launcherFile)) {
            insp.error = "Invalid launcherFile path in app-manifest.json: '" + insp.manifest.launcherFile + "'.";
            return insp;
        }
        auto rtCheck = checkRuntimeRequirement(insp.manifest.runtimeRequirement);
        if (!rtCheck.ok) {
            insp.error = rtCheck.message;
            return insp;
        }
        // Reject self-referential manifest hash entry
        if (insp.manifest.fileHashes.find("app-manifest.json") != insp.manifest.fileHashes.end()) {
            insp.error = "Manifest fileHashes must not reference 'app-manifest.json'.";
            return insp;
        }
        // Verify per-file SHA-256 hashes recorded in manifest
        for (const auto& [rel, expectedHash] : insp.manifest.fileHashes) {
            auto it = actualHashes.find(rel);
            if (it == actualHashes.end()) {
                insp.error = "Manifest references missing file '" + rel + "'.";
                return insp;
            }
            if (it->second != stripShaPrefix(expectedHash)) {
                insp.error = "Integrity mismatch for file '" + rel + "' (expected " + expectedHash + ", got " + it->second + ").";
                return insp;
            }
        }
        // Enforce full coverage: every non-manifest file in the archive must be hashed
        for (const auto& [rel, actualHash] : actualHashes) {
            if (rel == "app-manifest.json") continue;
            if (insp.manifest.fileHashes.find(rel) == insp.manifest.fileHashes.end()) {
                insp.error = "Archive contains unhashed file not listed in manifest fileHashes: '" + rel + "'.";
                return insp;
            }
            (void)actualHash;
        }
        // Verify bytecode file presence, hash, header compatibility, and full payload deserialization
        bool foundBytecode = false;
        bool foundLauncher = false;
        for (const auto& [rel, content] : entries) {
            if (rel == insp.manifest.bytecodeFile) {
                foundBytecode = true;
                if (!insp.manifest.bytecodeSha256.empty() &&
                    actualHashes[rel] != stripShaPrefix(insp.manifest.bytecodeSha256)) {
                    insp.error = "Bytecode SHA-256 mismatch for '" + rel + "'.";
                    return insp;
                }
                std::vector<std::uint8_t> bcVec(content.begin(), content.end());
                auto bcCompat = checkBytecodeCompatibility(bcVec);
                if (!bcCompat.ok) {
                    insp.error = bcCompat.message;
                    return insp;
                }
                BytecodeProgram prog;
                std::string bcErr;
                if (!deserializeBytecode(bcVec, StdLib::builtins().size(), prog, bcErr)) {
                    insp.error = "Invalid bytecode payload in '" + rel + "': " + bcErr;
                    return insp;
                }
            }
            if (!insp.manifest.launcherFile.empty() && rel == insp.manifest.launcherFile) {
                foundLauncher = true;
                if (!insp.manifest.launcherSha256.empty() &&
                    actualHashes[rel] != stripShaPrefix(insp.manifest.launcherSha256)) {
                    insp.error = "Launcher SHA-256 mismatch for '" + rel + "'.";
                    return insp;
                }
            }
        }
        if (!foundBytecode) {
            insp.error = "Package is missing declared bytecodeFile '" + insp.manifest.bytecodeFile + "'.";
            return insp;
        }
        if (!insp.manifest.launcherFile.empty() && !foundLauncher) {
            insp.error = "Package is missing declared launcherFile '" + insp.manifest.launcherFile + "'.";
            return insp;
        }
        insp.ok = true;
        return insp;
    }

    // Fallback inspection for Phase 7 library .muzpkg archives (JSON envelope with format "muzpkg-v1")
    if (!bytes.empty() && bytes[0] == '{') {
        Value root;
        std::string parseErr;
        if (parseJson(bytes, root, parseErr, JsonLimits{16, 64ULL * 1024ULL * 1024ULL}) &&
            root.isDict() && root.asDict()) {
            const Value* fmtV = root.asDict()->find(strKey("format"));
            if (fmtV && fmtV->isString() && fmtV->asString() == "muzpkg-v1") {
                insp.formatKind = "muzpkg";
                insp.formatVersion = 1;
                std::string tmpDir;
                if (!createSafeTempDirectory("muz_pkg_insp", tmpDir, err)) {
                    insp.error = err;
                    return insp;
                }
                std::error_code ec;
                PackageOptions popts;
                bool ok = unpackPackageArchive(bytes, tmpDir, "sha256:" + insp.sha256, err, popts);
                if (!ok) {
                    fs::remove_all(tmpDir, ec);
                    insp.error = err;
                    return insp;
                }
                for (const auto& e : fs::recursive_directory_iterator(tmpDir, ec)) {
                    if (e.is_regular_file(ec)) {
                        insp.files.push_back(fs::relative(e.path(), tmpDir, ec).generic_string());
                    }
                }
                std::sort(insp.files.begin(), insp.files.end());
                insp.fileCount = insp.files.size();
                PackageManifest pm;
                if (fs::exists(fs::path(tmpDir) / "muz.toml", ec) &&
                    loadManifestFile((fs::path(tmpDir) / "muz.toml").generic_string(), pm, err)) {
                    insp.manifest.name = pm.name;
                    insp.manifest.version = pm.version;
                    insp.manifest.description = pm.description;
                    insp.manifest.entry = pm.entry;
                    insp.manifest.targetPlatform = "portable-source";
                    insp.manifest.portable = true;
                }
                fs::remove_all(tmpDir, ec);
                insp.ok = true;
                return insp;
            }
        }
    }

    insp.error = "Unrecognized package format (expected MUZAPP01 .muzapp or muzpkg-v1 .muzpkg).";
    return insp;
}

bool verifyAppPackage(const std::string& packagePath,
                      const std::string& expectedSha256,
                      AppPackageInspection& outInspection,
                      std::string& outError) {
    outError.clear();
    outInspection = inspectAppPackage(packagePath);
    if (!outInspection.ok) {
        outError = outInspection.error;
        return false;
    }
    if (!expectedSha256.empty()) {
        std::string exp = stripShaPrefix(expectedSha256);
        if (outInspection.sha256 != exp) {
            outError = "Package SHA-256 mismatch: expected '" + exp + "', got '" + outInspection.sha256 + "'.";
            outInspection.ok = false;
            outInspection.error = outError;
            return false;
        }
    }
    return true;
}

bool extractAppPackage(const std::string& packagePath,
                       const std::string& destDir,
                       const std::string& expectedSha256,
                       std::string& outError,
                       std::size_t maxFiles,
                       std::size_t maxTotalBytes) {
    outError.clear();
    AppPackageInspection insp;
    if (!verifyAppPackage(packagePath, expectedSha256, insp, outError)) {
        return false;
    }
    std::string bytes;
    if (!readBinaryFile(packagePath, bytes, outError)) return false;

    if (insp.formatKind == "muzpkg") {
        PackageOptions popts;
        popts.maxArchiveFiles = maxFiles;
        popts.maxArchiveBytes = maxTotalBytes;
        std::string expectedIntegrity = expectedSha256.empty()
                                            ? ("sha256:" + insp.sha256)
                                            : ("sha256:" + stripShaPrefix(expectedSha256));
        return unpackPackageArchive(bytes, destDir, expectedIntegrity, outError, popts);
    }

    std::uint32_t ver = 0;
    std::vector<std::pair<std::string, std::string>> entries;
    if (!deserializeAppArchive(bytes, ver, entries, outError, maxFiles, maxTotalBytes)) {
        return false;
    }
    std::error_code ec;
    fs::create_directories(destDir, ec);
    fs::path destCanon = fs::canonical(fs::path(destDir), ec);
    if (ec) {
        outError = "Failed to resolve destination directory '" + destDir + "'.";
        return false;
    }
    for (const auto& [rel, data] : entries) {
        if (pathHasSymlinkInside(destCanon, rel, outError)) {
            return false;
        }
        fs::path target = (destCanon / rel).lexically_normal();
        if (!isPathStrictlyInside(target, destCanon)) {
            outError = "Refusing extraction outside target directory: '" + rel + "'.";
            return false;
        }
        if (target.has_parent_path()) {
            fs::create_directories(target.parent_path(), ec);
            if (ec) {
                outError = "Failed to create destination subdirectory for '" + rel + "': " + ec.message();
                return false;
            }
            fs::path parentCanon = fs::canonical(target.parent_path(), ec);
            if (ec || !isPathEqualOrInside(parentCanon, destCanon)) {
                outError = "Refusing extraction through escaped parent directory: '" + rel + "'.";
                return false;
            }
        }
        auto targetStat = fs::symlink_status(target, ec);
        if (!ec && targetStat.type() == fs::file_type::symlink) {
            outError = "Refusing to overwrite symlink at extraction target: '" + rel + "'.";
            return false;
        }
        if (!writeBinaryFile(target, data, outError)) return false;
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__) && !defined(__wasi__)
        if (rel.rfind("bin/", 0) == 0) {
            fs::permissions(target,
                            fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec |
                            fs::perms::others_read | fs::perms::others_exec,
                            fs::perm_options::replace, ec);
        }
#endif
    }
    return true;
}

std::string appBuildResultToJson(const AppBuildResult& res) {
    auto d = std::make_shared<DictData>();
    setBool(d, "ok", res.ok);
    setStr(d, "projectName", res.projectName);
    setStr(d, "version", res.version);
    setStr(d, "targetId", res.targetId);
    setStr(d, "mode", res.mode);
    setStr(d, "buildProfile", res.buildProfile);
    setStr(d, "environment", res.environment);
    setStr(d, "entryFile", res.entryFile);
    setStr(d, "bytecodePath", res.bytecodePath);
    setStr(d, "launcherPath", res.launcherPath);
    setStr(d, "wasmPath", res.wasmPath);
    setStr(d, "manifestPath", res.manifestPath);
    setStr(d, "packagePath", res.packagePath);
    setStr(d, "bytecodeSha256", res.bytecodeSha256);
    setStr(d, "launcherSha256", res.launcherSha256);
    setStr(d, "wasmSha256", res.wasmSha256);
    setInt(d, "bytecodeBytes", static_cast<std::int64_t>(res.bytecodeBytes));
    setInt(d, "launcherBytes", static_cast<std::int64_t>(res.launcherBytes));
    setInt(d, "wasmBytes", static_cast<std::int64_t>(res.wasmBytes));
    setBool(d, "usesWasi", res.usesWasi);
    setInt(d, "functionCount", static_cast<std::int64_t>(res.functionCount));
    setInt(d, "globalCount", static_cast<std::int64_t>(res.globalCount));
    setInt(d, "moduleCount", static_cast<std::int64_t>(res.moduleCount));
    setVal(d, "durationMs", Value::makeFloat(res.durationMs));
    auto wArr = std::make_shared<ArrayData>();
    for (const auto& w : res.warnings) wArr->push_back(Value::makeString(w));
    setVal(d, "warnings", Value::makeArray(wArr));
    setStr(d, "error", res.error);
    return toJsonStr(Value::makeDict(d));
}

std::string appPackageManifestToJson(const AppPackageManifest& m) {
    return toJsonStr(Value::makeDict(manifestToDict(m)));
}

std::string appPackageResultToJson(const AppPackageResult& res) {
    auto d = std::make_shared<DictData>();
    setBool(d, "ok", res.ok);
    setStr(d, "packagePath", res.packagePath);
    setStr(d, "sha256", res.sha256);
    setInt(d, "sizeBytes", static_cast<std::int64_t>(res.sizeBytes));
    setInt(d, "fileCount", static_cast<std::int64_t>(res.fileCount));
    setVal(d, "durationMs", Value::makeFloat(res.durationMs));
    setVal(d, "manifest", Value::makeDict(manifestToDict(res.manifest)));
    setStr(d, "error", res.error);
    return toJsonStr(Value::makeDict(d));
}

std::string appPackageInspectionToJson(const AppPackageInspection& insp) {
    auto d = std::make_shared<DictData>();
    setBool(d, "ok", insp.ok);
    setStr(d, "packagePath", insp.packagePath);
    setStr(d, "formatKind", insp.formatKind);
    setInt(d, "formatVersion", static_cast<std::int64_t>(insp.formatVersion));
    setInt(d, "sizeBytes", static_cast<std::int64_t>(insp.sizeBytes));
    setStr(d, "sha256", insp.sha256);
    setInt(d, "fileCount", static_cast<std::int64_t>(insp.fileCount));
    auto fArr = std::make_shared<ArrayData>();
    for (const auto& f : insp.files) fArr->push_back(Value::makeString(f));
    setVal(d, "files", Value::makeArray(fArr));
    setVal(d, "manifest", Value::makeDict(manifestToDict(insp.manifest)));
    setStr(d, "error", insp.error);
    return toJsonStr(Value::makeDict(d));
}

std::string generateEmbeddingExample(const std::string& lang) {
    if (lang == "c") {
        return R"(/* MUZ 0.9.4 — Minimal C Embedding Example (links against libmuz.so / libmuz.dll / libmuz.dylib) */
#include "muz/muz_c_api.h"
#include <stdio.h>

int main(void) {
    muz_runtime_t* rt = muz_runtime_create();
    if (!rt) return 1;
    muz_runtime_set_limits(rt, 16 * 1024 * 1024, 1000000, 128);
    muz_runtime_set_allow_env(rt, 0);

    const char* code =
        "fn add(a: int, b: int) -> int { return a + b }\n"
        "say(\"embedded:\", add(19, 23))\n";

    if (muz_runtime_eval_source(rt, code, "embed.muz") != MUZ_OK) {
        fprintf(stderr, "Error: %s\n", muz_runtime_last_error(rt));
        muz_runtime_destroy(rt);
        return 2;
    }
    printf("%s", muz_runtime_last_stdout(rt));

    muz_value_t* a = muz_value_int(100);
    muz_value_t* b = muz_value_int(23);
    const muz_value_t* args[2] = { a, b };
    muz_value_t* res = NULL;
    if (muz_runtime_call_function(rt, "add", 2, args, &res) == MUZ_OK && res) {
        printf("add(100, 23) = %lld\n", (long long)muz_value_as_int(res));
        muz_value_destroy(res);
    }
    muz_value_destroy(a);
    muz_value_destroy(b);
    muz_runtime_destroy(rt);
    return 0;
}
)";
    }
    return R"(// MUZ 0.9.4 — Minimal C++20 Embedding Example (links against libmuz.so / libmuz.dll / libmuz.dylib)
#include "muz/muz_c_api.h"
#include <iostream>

int main() {
    muz_runtime_t* rt = muz_runtime_create();
    if (!rt) return 1;
    muz_runtime_set_limits(rt, 16 * 1024 * 1024, 1000000, 128);
    muz_runtime_set_sandbox_strict(rt, 1);

    const char* src = "fn mul(x: int, y: int) -> int { return x * y }\nsay(mul(6, 7))\n";
    if (muz_runtime_eval_source(rt, src, "embed.muz") != MUZ_OK) {
        std::cerr << "Error: " << muz_runtime_last_error(rt) << "\n";
        muz_runtime_destroy(rt);
        return 2;
    }
    std::cout << muz_runtime_last_stdout(rt);
    muz_runtime_destroy(rt);
    return 0;
}
)";
}

} // namespace muz
