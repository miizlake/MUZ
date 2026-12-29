#include "muz/env_manager.hpp"

#include "muz/bytecode.hpp"
#include "muz/common.hpp"
#include "muz/engine.hpp"
#include "muz/json.hpp"
#include "muz/pkg.hpp"
#include "muz/semver.hpp"
#include "muz/stdlib.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace muz {

namespace {

bool isSubPath(const fs::path& child, const fs::path& root) {
    auto rIt = root.begin();
    auto cIt = child.begin();
    for (; rIt != root.end(); ++rIt, ++cIt) {
        if (cIt == child.end() || *cIt != *rIt) return false;
    }
    return true;
}

bool hasParentEscapeSegment(const std::string& raw) {
    std::size_t i = 0;
    while (i < raw.size()) {
        std::size_t slash = raw.find_first_of("/\\", i);
        std::string seg = (slash == std::string::npos) ? raw.substr(i) : raw.substr(i, slash - i);
        if (seg == "..") return true;
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    return false;
}

bool isValidEnvName(const std::string& name) {
    if (name.empty() || name.size() > 64) return false;
    for (unsigned char c : name) {
        if (!(std::isalnum(c) || c == '_' || c == '-')) return false;
    }
    return true;
}

DictKey strKey(const std::string& k) {
    DictKey dk;
    dk.kind = DictKey::Kind::String;
    dk.strVal = k;
    return dk;
}

void setStr(const DictPtr& d, const std::string& k, const std::string& v) {
    d->set(strKey(k), Value::makeString(k), Value::makeString(v));
}

void setBool(const DictPtr& d, const std::string& k, bool v) {
    d->set(strKey(k), Value::makeString(k), Value::makeBool(v));
}

void setInt(const DictPtr& d, const std::string& k, std::int64_t v) {
    d->set(strKey(k), Value::makeString(k), Value::makeInt(v));
}

void setArr(const DictPtr& d, const std::string& k, const ArrayPtr& arr) {
    d->set(strKey(k), Value::makeString(k), Value::makeArray(arr));
}

void setObj(const DictPtr& d, const std::string& k, const DictPtr& obj) {
    d->set(strKey(k), Value::makeString(k), Value::makeDict(obj));
}

bool getField(const DictPtr& d, const std::string& k, Value& out) {
    if (!d) return false;
    const Value* v = d->find(strKey(k));
    if (!v) return false;
    out = *v;
    return true;
}

std::string getStr(const DictPtr& d, const std::string& k, const std::string& fb = "") {
    Value v;
    if (getField(d, k, v) && v.isString()) return v.asString();
    return fb;
}

bool getBool(const DictPtr& d, const std::string& k, bool fb) {
    Value v;
    if (getField(d, k, v) && v.isBool()) return v.asBool();
    return fb;
}

std::size_t getSize(const DictPtr& d, const std::string& k, std::size_t fb) {
    Value v;
    if (getField(d, k, v) && v.isInt() && v.asInt() >= 0) {
        return static_cast<std::size_t>(v.asInt());
    }
    return fb;
}

std::vector<std::string> getStrArr(const DictPtr& d, const std::string& k) {
    std::vector<std::string> out;
    Value v;
    if (getField(d, k, v) && v.isArray() && v.asArray()) {
        for (const auto& elem : *v.asArray()) {
            if (elem.isString()) out.push_back(elem.asString());
        }
    }
    return out;
}

DictPtr envToDict(const ExecutionEnvironment& env) {
    auto d = std::make_shared<DictData>();
    setStr(d, "name", env.name);
    setStr(d, "profile", executionProfileName(env.profile));
    setStr(d, "description", env.description);
    setStr(d, "workingDir", env.workingDir);
    setStr(d, "entryFile", env.entryFile);

    auto modArr = std::make_shared<ArrayData>();
    for (const auto& m : env.modulePaths) modArr->push_back(Value::makeString(m));
    setArr(d, "modulePaths", modArr);

    auto fsArr = std::make_shared<ArrayData>();
    for (const auto& f : env.fsRoots) fsArr->push_back(Value::makeString(f));
    setArr(d, "fsRoots", fsArr);

    auto argsArr = std::make_shared<ArrayData>();
    for (const auto& a : env.scriptArgs) argsArr->push_back(Value::makeString(a));
    setArr(d, "scriptArgs", argsArr);

    setBool(d, "allowEnv", env.allowEnv);
    setBool(d, "allowChdir", env.allowChdir);

    auto keysArr = std::make_shared<ArrayData>();
    for (const auto& k : env.allowedEnvKeys) keysArr->push_back(Value::makeString(k));
    setArr(d, "allowedEnvKeys", keysArr);

    auto envDict = std::make_shared<DictData>();
    for (const auto& [k, v] : env.envVars) {
        setStr(envDict, k, v);
    }
    setObj(d, "envVars", envDict);

    setInt(d, "maxMemoryBytes", static_cast<std::int64_t>(env.maxMemoryBytes));
    setInt(d, "maxSteps", static_cast<std::int64_t>(env.maxSteps));
    setInt(d, "maxCallDepth", static_cast<std::int64_t>(env.maxCallDepth));
    setInt(d, "maxFileBytes", static_cast<std::int64_t>(env.maxFileBytes));
    setInt(d, "maxJsonDepth", static_cast<std::int64_t>(env.maxJsonDepth));
    setInt(d, "maxJsonBytes", static_cast<std::int64_t>(env.maxJsonBytes));
    setInt(d, "maxRegexPatternLen", static_cast<std::int64_t>(env.maxRegexPatternLen));
    setInt(d, "maxRegexInputLen", static_cast<std::int64_t>(env.maxRegexInputLen));
    setInt(d, "maxTasks", static_cast<std::int64_t>(env.maxTasks));
    setInt(d, "maxGeneratorDepth", static_cast<std::int64_t>(env.maxGeneratorDepth));
    setBool(d, "sandboxStrict", env.sandboxStrict);
    setBool(d, "traceModules", env.traceModules);
    setBool(d, "isPreset", env.isPreset);
    return d;
}

bool dictToEnv(const DictPtr& d, ExecutionEnvironment& out, std::string& outError) {
    if (!d) {
        outError = "Environment configuration must be a JSON object.";
        return false;
    }
    std::string name = getStr(d, "name");
    if (!isValidEnvName(name)) {
        outError = "Invalid environment name (allowed: letters, digits, '_', '-').";
        return false;
    }
    std::string profStr = getStr(d, "profile", "development");
    ExecutionProfileKind profKind = ExecutionProfileKind::Development;
    if (!parseExecutionProfileKind(profStr, profKind)) {
        outError = "Unknown execution profile '" + profStr + "'.";
        return false;
    }

    ExecutionEnvironment env = makePresetEnvironment(profKind);
    env.name = name;
    env.profile = profKind;
    env.description = getStr(d, "description", env.description);
    env.workingDir = getStr(d, "workingDir", env.workingDir);
    env.entryFile = getStr(d, "entryFile", env.entryFile);

    Value v;
    if (getField(d, "modulePaths", v)) env.modulePaths = getStrArr(d, "modulePaths");
    if (getField(d, "fsRoots", v)) env.fsRoots = getStrArr(d, "fsRoots");
    if (getField(d, "scriptArgs", v)) env.scriptArgs = getStrArr(d, "scriptArgs");
    if (getField(d, "allowedEnvKeys", v)) env.allowedEnvKeys = getStrArr(d, "allowedEnvKeys");

    env.allowEnv = getBool(d, "allowEnv", env.allowEnv);
    env.allowChdir = getBool(d, "allowChdir", env.allowChdir);

    if (getField(d, "envVars", v) && v.isDict() && v.asDict()) {
        env.envVars.clear();
        for (const auto& [ek, ev] : v.asDict()->entries) {
            if (ek.isString() && ev.isString()) {
                env.envVars[ek.asString()] = ev.asString();
            }
        }
    }

    env.maxMemoryBytes = getSize(d, "maxMemoryBytes", env.maxMemoryBytes);
    env.maxSteps = getSize(d, "maxSteps", env.maxSteps);
    env.maxCallDepth = getSize(d, "maxCallDepth", env.maxCallDepth);
    env.maxFileBytes = getSize(d, "maxFileBytes", env.maxFileBytes);
    env.maxJsonDepth = getSize(d, "maxJsonDepth", env.maxJsonDepth);
    env.maxJsonBytes = getSize(d, "maxJsonBytes", env.maxJsonBytes);
    env.maxRegexPatternLen = getSize(d, "maxRegexPatternLen", env.maxRegexPatternLen);
    env.maxRegexInputLen = getSize(d, "maxRegexInputLen", env.maxRegexInputLen);
    env.maxTasks = getSize(d, "maxTasks", env.maxTasks);
    env.maxGeneratorDepth = getSize(d, "maxGeneratorDepth", env.maxGeneratorDepth);

    env.sandboxStrict = getBool(d, "sandboxStrict", env.sandboxStrict);
    env.traceModules = getBool(d, "traceModules", env.traceModules);
    env.isPreset = getBool(d, "isPreset", false);

    out = std::move(env);
    return true;
}

fs::path resolveProjectSubPath(const fs::path& projCanon, const std::string& raw, bool& outEscapes) {
    outEscapes = false;
    if (raw.empty()) return projCanon;
    if (hasParentEscapeSegment(raw)) {
        outEscapes = true;
    }
    fs::path p(raw);
    fs::path combined = p.is_absolute() ? p : (projCanon / p);
    std::error_code ec;
    fs::path norm = fs::weakly_canonical(combined, ec);
    if (ec) norm = combined.lexically_normal();
    if (!isSubPath(norm, projCanon)) {
        outEscapes = true;
    }
    return norm;
}

} // namespace

std::string executionProfileName(ExecutionProfileKind kind) {
    switch (kind) {
        case ExecutionProfileKind::Development: return "development";
        case ExecutionProfileKind::Testing: return "testing";
        case ExecutionProfileKind::Debugging: return "debugging";
        case ExecutionProfileKind::Production: return "production";
        case ExecutionProfileKind::Sandboxed: return "sandboxed";
        case ExecutionProfileKind::SelfhostDev: return "selfhost-dev";
    }
    return "development";
}

bool parseExecutionProfileKind(const std::string& name, ExecutionProfileKind& outKind) {
    if (name == "development") { outKind = ExecutionProfileKind::Development; return true; }
    if (name == "testing") { outKind = ExecutionProfileKind::Testing; return true; }
    if (name == "debugging") { outKind = ExecutionProfileKind::Debugging; return true; }
    if (name == "production") { outKind = ExecutionProfileKind::Production; return true; }
    if (name == "sandboxed") { outKind = ExecutionProfileKind::Sandboxed; return true; }
    if (name == "selfhost-dev") { outKind = ExecutionProfileKind::SelfhostDev; return true; }
    return false;
}

ExecutionEnvironment makePresetEnvironment(ExecutionProfileKind kind) {
    ExecutionEnvironment env;
    env.profile = kind;
    env.name = executionProfileName(kind);
    env.isPreset = true;
    env.workingDir = ".";
    env.entryFile = "src/main.muz";

    switch (kind) {
        case ExecutionProfileKind::Development:
            env.description = "Interactive project development with project-scoped filesystem access and explicit env allowlist.";
            env.fsRoots = {"."};
            env.modulePaths = {"src", "muz_modules"};
            env.allowEnv = true;
            env.allowedEnvKeys = {"MUZ_PROFILE", "LANG", "TERM"};
            env.allowChdir = false;
            env.maxMemoryBytes = 64ULL * 1024ULL * 1024ULL;
            env.maxSteps = 20000000ULL;
            env.maxCallDepth = 256;
            break;
        case ExecutionProfileKind::Testing:
            env.description = "Deterministic test runner isolation without host environment secret exposure.";
            env.fsRoots = {"."};
            env.modulePaths = {"src", "tests", "muz_modules"};
            env.allowEnv = true;
            env.allowedEnvKeys = {"MUZ_TEST_FILTER"};
            env.envVars["MUZ_PROFILE"] = "testing";
            env.allowChdir = false;
            env.maxMemoryBytes = 64ULL * 1024ULL * 1024ULL;
            env.maxSteps = 10000000ULL;
            env.maxCallDepth = 256;
            env.maxTasks = 512;
            break;
        case ExecutionProfileKind::Debugging:
            env.description = "Source-mapped VM stepping, module resolution tracing, and generous inspection headroom.";
            env.fsRoots = {"."};
            env.modulePaths = {"src", "muz_modules"};
            env.allowEnv = true;
            env.allowedEnvKeys = {"MUZ_PROFILE"};
            env.envVars["MUZ_PROFILE"] = "debugging";
            env.traceModules = true;
            env.maxMemoryBytes = 64ULL * 1024ULL * 1024ULL;
            env.maxSteps = 0;
            env.maxCallDepth = 256;
            break;
        case ExecutionProfileKind::Production:
            env.description = "Hardened release execution with strict resource caps, no host env inheritance, and read-only policy.";
            env.fsRoots = {};
            env.modulePaths = {"src", "muz_modules"};
            env.allowEnv = false;
            env.allowedEnvKeys = {};
            env.envVars = {{"MUZ_PROFILE", "production"}};
            env.allowChdir = false;
            env.sandboxStrict = true;
            env.maxMemoryBytes = 32ULL * 1024ULL * 1024ULL;
            env.maxSteps = 10000000ULL;
            env.maxCallDepth = 256;
            env.maxFileBytes = 4ULL * 1024ULL * 1024ULL;
            env.maxTasks = 256;
            break;
        case ExecutionProfileKind::Sandboxed:
            env.description = "Zero-trust isolated sandbox: no filesystem roots, no host env vars, tight memory/step/task bounds.";
            env.fsRoots = {};
            env.modulePaths = {};
            env.allowEnv = false;
            env.allowedEnvKeys = {};
            env.allowChdir = false;
            env.sandboxStrict = true;
            env.maxMemoryBytes = 16ULL * 1024ULL * 1024ULL;
            env.maxSteps = 2000000ULL;
            env.maxCallDepth = 128;
            env.maxFileBytes = 1024ULL * 1024ULL;
            env.maxJsonDepth = 32;
            env.maxJsonBytes = 512ULL * 1024ULL;
            env.maxRegexPatternLen = 256;
            env.maxRegexInputLen = 32768;
            env.maxTasks = 64;
            env.maxGeneratorDepth = 32;
            break;
        case ExecutionProfileKind::SelfhostDev:
            env.description = "High-headroom compiler workspace for Stage 0 -> Stage 1 -> Stage 2 -> Stage 3 self-hosting builds.";
            env.fsRoots = {"."};
            env.modulePaths = {"selfhost/muzc", "src"};
            env.entryFile = "selfhost/muzc/main.muz";
            env.allowEnv = true;
            env.allowedEnvKeys = {"MUZ_SELFHOST_STAGE"};
            env.envVars["MUZ_PROFILE"] = "selfhost-dev";
            env.allowChdir = false;
            env.maxMemoryBytes = 256ULL * 1024ULL * 1024ULL;
            env.maxSteps = 0;
            env.maxCallDepth = 512;
            env.maxFileBytes = 32ULL * 1024ULL * 1024ULL;
            break;
    }
    return env;
}

EnvironmentStore makeDefaultEnvironmentStore() {
    EnvironmentStore store;
    store.activeEnvironment = "development";
    store.environments = {
        makePresetEnvironment(ExecutionProfileKind::Development),
        makePresetEnvironment(ExecutionProfileKind::Testing),
        makePresetEnvironment(ExecutionProfileKind::Debugging),
        makePresetEnvironment(ExecutionProfileKind::Production),
        makePresetEnvironment(ExecutionProfileKind::Sandboxed),
        makePresetEnvironment(ExecutionProfileKind::SelfhostDev)
    };
    return store;
}

bool loadEnvironmentStore(const std::string& projectDir,
                          EnvironmentStore& outStore,
                          std::string& outError) {
    outError.clear();
    fs::path file = fs::path(projectDir) / "muz.envs.json";
    std::error_code ec;
    if (!fs::exists(file, ec)) {
        outStore = makeDefaultEnvironmentStore();
        return true;
    }
    std::ifstream ifs(file, std::ios::binary);
    if (!ifs) {
        outError = "Unable to open '" + file.generic_string() + "'.";
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();

    Value root;
    std::string jsonErr;
    if (!parseJson(oss.str(), root, jsonErr, JsonLimits{32, 2ULL * 1024ULL * 1024ULL})) {
        outError = "Failed to parse muz.envs.json: " + jsonErr;
        return false;
    }
    if (!root.isDict() || !root.asDict()) {
        outError = "muz.envs.json root must be a JSON object.";
        return false;
    }
    const auto& rd = root.asDict();
    EnvironmentStore loaded;
    loaded.activeEnvironment = getStr(rd, "activeEnvironment", "development");

    Value envsVal;
    if (getField(rd, "environments", envsVal) && envsVal.isArray() && envsVal.asArray()) {
        std::set<std::string> seen;
        for (const auto& item : *envsVal.asArray()) {
            if (!item.isDict() || !item.asDict()) continue;
            ExecutionEnvironment env;
            std::string eErr;
            if (!dictToEnv(item.asDict(), env, eErr)) {
                outError = eErr;
                return false;
            }
            if (!seen.insert(env.name).second) {
                outError = "Duplicate environment name '" + env.name + "' in muz.envs.json.";
                return false;
            }
            loaded.environments.push_back(std::move(env));
        }
    }
    if (loaded.environments.empty()) {
        loaded = makeDefaultEnvironmentStore();
    } else if (!findEnvironment(loaded, loaded.activeEnvironment)) {
        loaded.activeEnvironment = loaded.environments.front().name;
    }
    outStore = std::move(loaded);
    return true;
}

bool saveEnvironmentStore(const std::string& projectDir,
                          const EnvironmentStore& store,
                          std::string& outError) {
    outError.clear();
    auto root = std::make_shared<DictData>();
    setStr(root, "activeEnvironment", store.activeEnvironment);
    auto arr = std::make_shared<ArrayData>();
    for (const auto& env : store.environments) {
        arr->push_back(Value::makeDict(envToDict(env)));
    }
    setArr(root, "environments", arr);

    std::string text, jsonErr;
    if (!stringifyJson(Value::makeDict(root), text, jsonErr, true, 64)) {
        outError = "Failed to serialize muz.envs.json: " + jsonErr;
        return false;
    }
    fs::path dir(projectDir);
    std::error_code ec;
    fs::create_directories(dir, ec);
    fs::path target = dir / "muz.envs.json";
    fs::path tmp = dir / ".muz.envs.json.tmp";
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            outError = "Failed to write temporary environment file.";
            return false;
        }
        ofs << text << "\n";
        if (!ofs.good()) {
            outError = "Failed while flushing environment configuration.";
            return false;
        }
    }
    fs::rename(tmp, target, ec);
    if (ec) {
        outError = "Failed to atomically commit muz.envs.json: " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

const ExecutionEnvironment* findEnvironment(const EnvironmentStore& store, const std::string& name) {
    for (const auto& e : store.environments) {
        if (e.name == name) return &e;
    }
    return nullptr;
}

bool upsertEnvironment(EnvironmentStore& store,
                       const ExecutionEnvironment& env,
                       std::string& outError) {
    outError.clear();
    if (!isValidEnvName(env.name)) {
        outError = "Invalid environment name '" + env.name + "'.";
        return false;
    }
    for (auto& existing : store.environments) {
        if (existing.name == env.name) {
            existing = env;
            return true;
        }
    }
    store.environments.push_back(env);
    return true;
}

bool deleteEnvironment(EnvironmentStore& store,
                       const std::string& name,
                       std::string& outError) {
    outError.clear();
    if (store.environments.size() <= 1) {
        outError = "Cannot delete the last remaining execution environment.";
        return false;
    }
    auto it = std::find_if(store.environments.begin(), store.environments.end(),
                           [&](const ExecutionEnvironment& e) { return e.name == name; });
    if (it == store.environments.end()) {
        outError = "Execution environment '" + name + "' not found.";
        return false;
    }
    if (it->isPreset) {
        outError = "Cannot delete built-in preset execution environment '" + name + "'.";
        return false;
    }
    store.environments.erase(it);
    if (store.activeEnvironment == name) {
        store.activeEnvironment = store.environments.front().name;
    }
    return true;
}

bool selectActiveEnvironment(EnvironmentStore& store,
                             const std::string& name,
                             std::string& outError) {
    outError.clear();
    if (!findEnvironment(store, name)) {
        outError = "Execution environment '" + name + "' not found.";
        return false;
    }
    store.activeEnvironment = name;
    return true;
}

std::vector<EnvironmentDiagnostic> validateEnvironment(const ExecutionEnvironment& env,
                                                       const std::string& projectDir) {
    std::vector<EnvironmentDiagnostic> diags;
    std::error_code ec;
    fs::path projCanon = fs::weakly_canonical(fs::path(projectDir), ec);
    if (ec) projCanon = fs::absolute(fs::path(projectDir), ec).lexically_normal();

    if (!isValidEnvName(env.name)) {
        diags.push_back({"error", "name", "Environment name must be non-empty alphanumeric/'-'/'_'."});
    }
    if (env.maxCallDepth == 0 || env.maxCallDepth > 4096) {
        diags.push_back({"error", "maxCallDepth", "Call depth limit must be between 1 and 4096."});
    }
    if (env.maxJsonDepth == 0 || env.maxJsonDepth > 1024) {
        diags.push_back({"error", "maxJsonDepth", "JSON depth limit must be between 1 and 1024."});
    }
    if (env.maxMemoryBytes > 0 && env.maxMemoryBytes < 65536ULL) {
        diags.push_back({"warning", "maxMemoryBytes", "Memory cap below 64 KiB may prevent VM initialization."});
    }

    bool workEscapes = false;
    fs::path workResolved = resolveProjectSubPath(projCanon, env.workingDir, workEscapes);
    if (workEscapes) {
        diags.push_back({"error", "workingDir", "Working directory escapes project containment root."});
    } else if (!fs::exists(workResolved, ec) || !fs::is_directory(workResolved, ec)) {
        diags.push_back({"warning", "workingDir", "Working directory does not exist yet: " + env.workingDir});
    }

    for (const auto& mp : env.modulePaths) {
        bool esc = false;
        fs::path resolved = resolveProjectSubPath(projCanon, mp, esc);
        if (esc) {
            diags.push_back({"error", "modulePaths", "Module path '" + mp + "' escapes project root."});
        } else if (!fs::exists(resolved, ec)) {
            diags.push_back({"warning", "modulePaths", "Module path does not exist: " + mp});
        }
    }

    for (const auto& root : env.fsRoots) {
        bool esc = false;
        fs::path resolved = resolveProjectSubPath(projCanon, root, esc);
        if (esc) {
            diags.push_back({"error", "fsRoots", "Filesystem root '" + root + "' escapes project root."});
        } else if (!fs::exists(resolved, ec)) {
            diags.push_back({"warning", "fsRoots", "Filesystem root does not exist yet: " + root});
        }
    }

    if (env.sandboxStrict) {
        if (!env.fsRoots.empty()) {
            diags.push_back({"warning", "fsRoots", "Strict sandbox profile usually runs with zero filesystem roots."});
        }
        if (env.allowEnv) {
            diags.push_back({"error", "allowEnv", "Strict sandbox profile cannot enable host environment inheritance."});
        }
        if (env.allowChdir) {
            diags.push_back({"error", "allowChdir", "Strict sandbox profile forbids directory changes."});
        }
        if (env.maxSteps == 0) {
            diags.push_back({"warning", "maxSteps", "Strict sandbox should specify a non-zero VM step limit."});
        }
    }

    if (env.allowEnv && env.allowedEnvKeys.empty()) {
        diags.push_back({"warning", "allowedEnvKeys", "Host env access enabled with empty allowlist; specify allowedEnvKeys to block host secret leakage."});
    }

    if (env.profile == ExecutionProfileKind::Production && env.allowEnv && env.allowedEnvKeys.empty()) {
        diags.push_back({"error", "allowEnv", "Production profile must not expose unrestricted host environment variables."});
    }

    return diags;
}

EffectivePermissions inspectEffectivePermissions(const ExecutionEnvironment& env,
                                                 const std::string& projectDir) {
    EffectivePermissions p;
    p.envName = env.name;
    p.profile = executionProfileName(env.profile);

    std::error_code ec;
    fs::path projCanon = fs::weakly_canonical(fs::path(projectDir), ec);
    if (ec) projCanon = fs::absolute(fs::path(projectDir), ec).lexically_normal();

    bool workEsc = false;
    fs::path wdir = resolveProjectSubPath(projCanon, env.workingDir, workEsc);
    p.resolvedWorkingDir = workEsc ? projCanon.generic_string() : wdir.generic_string();

    for (const auto& r : env.fsRoots) {
        bool esc = false;
        fs::path resolved = resolveProjectSubPath(projCanon, r, esc);
        if (!esc) p.effectiveFsRoots.push_back(resolved.generic_string());
    }
    for (const auto& m : env.modulePaths) {
        bool esc = false;
        fs::path resolved = resolveProjectSubPath(projCanon, m, esc);
        if (!esc) p.effectiveModulePaths.push_back(resolved.generic_string());
    }

    if (!env.allowEnv) {
        p.envAccessMode = "disabled";
    } else if (!env.allowedEnvKeys.empty() || !env.envVars.empty()) {
        p.envAccessMode = env.allowedEnvKeys.empty() ? "host-unrestricted" : "allowlist+overrides";
    } else {
        p.envAccessMode = "host-unrestricted";
    }

    std::set<std::string> keys(env.allowedEnvKeys.begin(), env.allowedEnvKeys.end());
    for (const auto& [k, _] : env.envVars) keys.insert(k);
    p.exposedEnvKeys.assign(keys.begin(), keys.end());

    p.allowChdir = env.allowChdir && !env.sandboxStrict;
    p.sandboxStrict = env.sandboxStrict;
    p.maxMemoryBytes = env.maxMemoryBytes;
    p.maxSteps = env.maxSteps;
    p.maxCallDepth = env.maxCallDepth;
    p.maxFileBytes = env.maxFileBytes;
    p.maxJsonDepth = env.maxJsonDepth;
    p.maxJsonBytes = env.maxJsonBytes;
    p.maxRegexPatternLen = env.maxRegexPatternLen;
    p.maxRegexInputLen = env.maxRegexInputLen;
    p.maxTasks = env.maxTasks;
    p.maxGeneratorDepth = env.maxGeneratorDepth;
    return p;
}

bool toRuntimePolicy(const ExecutionEnvironment& env,
                     const std::string& projectDir,
                     RuntimePolicy& outPolicy,
                     std::string& outError) {
    outError.clear();
    auto diags = validateEnvironment(env, projectDir);
    for (const auto& d : diags) {
        if (d.severity == "error") {
            outError = "Environment validation error (" + d.field + "): " + d.message;
            return false;
        }
    }

    std::error_code ec;
    fs::path projCanon = fs::weakly_canonical(fs::path(projectDir), ec);
    if (ec) projCanon = fs::absolute(fs::path(projectDir), ec).lexically_normal();

    RuntimePolicy policy;
    policy.executableName = "muz";
    policy.traceModules = env.traceModules;
    policy.scriptArgs = env.scriptArgs;
    policy.allowChdir = env.allowChdir && !env.sandboxStrict;
    policy.maxFileBytes = env.maxFileBytes;
    policy.maxJsonDepth = env.maxJsonDepth;
    policy.maxJsonBytes = env.maxJsonBytes;
    policy.maxRegexPatternLen = env.maxRegexPatternLen;
    policy.maxRegexInputLen = env.maxRegexInputLen;
    policy.maxTasks = env.maxTasks;
    policy.maxGeneratorDepth = env.maxGeneratorDepth;

    for (const auto& f : env.fsRoots) {
        bool esc = false;
        fs::path resolved = resolveProjectSubPath(projCanon, f, esc);
        if (esc) {
            outError = "Filesystem root '" + f + "' escapes project root.";
            return false;
        }
        if (fs::exists(resolved, ec) && fs::is_directory(resolved, ec)) {
            policy.addFsRoot(resolved.generic_string());
        }
    }

    for (const auto& mp : env.modulePaths) {
        bool esc = false;
        fs::path resolved = resolveProjectSubPath(projCanon, mp, esc);
        if (esc) {
            outError = "Module path '" + mp + "' escapes project root.";
            return false;
        }
        if (fs::exists(resolved, ec) && fs::is_directory(resolved, ec)) {
            policy.addModuleSearchPath(resolved.generic_string());
        }
    }
    policy.addModuleRoot(projCanon.generic_string());

    policy.sandboxStrict = env.sandboxStrict;
    policy.allowFfi = false; // Execution environments keep FFI default-deny unless host embeds with explicit allowlist
    if (env.sandboxStrict) {
        policy.fsRoots.clear();
        policy.allowEnv = false;
        policy.allowChdir = false;
    } else {
        policy.allowEnv = env.allowEnv;
        policy.allowedEnvKeys = env.allowedEnvKeys;
        for (const auto& [k, v] : env.envVars) {
            policy.setEnvOverride(k, v);
        }
    }

    outPolicy = std::move(policy);
    return true;
}

std::string environmentStoreToJson(const EnvironmentStore& store, const std::string& projectDir) {
    auto root = std::make_shared<DictData>();
    setStr(root, "activeEnvironment", store.activeEnvironment);
    auto arr = std::make_shared<ArrayData>();
    for (const auto& env : store.environments) {
        auto item = envToDict(env);
        auto diags = validateEnvironment(env, projectDir);
        auto perms = inspectEffectivePermissions(env, projectDir);

        Value diagVal, permVal;
        std::string err;
        if (parseJson(environmentDiagnosticsToJson(diags), diagVal, err)) {
            item->set(strKey("diagnostics"), Value::makeString("diagnostics"), diagVal);
        }
        if (parseJson(effectivePermissionsToJson(perms), permVal, err)) {
            item->set(strKey("effectivePermissions"), Value::makeString("effectivePermissions"), permVal);
        }
        arr->push_back(Value::makeDict(item));
    }
    setArr(root, "environments", arr);
    std::string out, err;
    stringifyJson(Value::makeDict(root), out, err, true, 64);
    return out;
}

bool parseEnvironmentFromJsonString(const std::string& jsonText,
                                    ExecutionEnvironment& outEnv,
                                    std::string& outError) {
    Value root;
    if (!parseJson(jsonText, root, outError, JsonLimits{32, 1024ULL * 1024ULL})) {
        return false;
    }
    if (!root.isDict() || !root.asDict()) {
        outError = "Expected JSON object describing execution environment.";
        return false;
    }
    return dictToEnv(root.asDict(), outEnv, outError);
}

std::string effectivePermissionsToJson(const EffectivePermissions& perms) {
    auto d = std::make_shared<DictData>();
    setStr(d, "envName", perms.envName);
    setStr(d, "profile", perms.profile);
    setStr(d, "resolvedWorkingDir", perms.resolvedWorkingDir);
    auto fsArr = std::make_shared<ArrayData>();
    for (const auto& r : perms.effectiveFsRoots) fsArr->push_back(Value::makeString(r));
    setArr(d, "effectiveFsRoots", fsArr);
    auto modArr = std::make_shared<ArrayData>();
    for (const auto& m : perms.effectiveModulePaths) modArr->push_back(Value::makeString(m));
    setArr(d, "effectiveModulePaths", modArr);
    setStr(d, "envAccessMode", perms.envAccessMode);
    auto keysArr = std::make_shared<ArrayData>();
    for (const auto& k : perms.exposedEnvKeys) keysArr->push_back(Value::makeString(k));
    setArr(d, "exposedEnvKeys", keysArr);
    setBool(d, "allowChdir", perms.allowChdir);
    setBool(d, "sandboxStrict", perms.sandboxStrict);
    setInt(d, "maxMemoryBytes", static_cast<std::int64_t>(perms.maxMemoryBytes));
    setInt(d, "maxSteps", static_cast<std::int64_t>(perms.maxSteps));
    setInt(d, "maxCallDepth", static_cast<std::int64_t>(perms.maxCallDepth));
    setInt(d, "maxFileBytes", static_cast<std::int64_t>(perms.maxFileBytes));
    setInt(d, "maxJsonDepth", static_cast<std::int64_t>(perms.maxJsonDepth));
    setInt(d, "maxJsonBytes", static_cast<std::int64_t>(perms.maxJsonBytes));
    setInt(d, "maxRegexPatternLen", static_cast<std::int64_t>(perms.maxRegexPatternLen));
    setInt(d, "maxRegexInputLen", static_cast<std::int64_t>(perms.maxRegexInputLen));
    setInt(d, "maxTasks", static_cast<std::int64_t>(perms.maxTasks));
    setInt(d, "maxGeneratorDepth", static_cast<std::int64_t>(perms.maxGeneratorDepth));
    std::string out, err;
    stringifyJson(Value::makeDict(d), out, err, false, 64);
    return out;
}

std::string environmentDiagnosticsToJson(const std::vector<EnvironmentDiagnostic>& diags) {
    auto arr = std::make_shared<ArrayData>();
    for (const auto& dg : diags) {
        auto o = std::make_shared<DictData>();
        setStr(o, "severity", dg.severity);
        setStr(o, "field", dg.field);
        setStr(o, "message", dg.message);
        arr->push_back(Value::makeDict(o));
    }
    std::string out, err;
    stringifyJson(Value::makeArray(arr), out, err, false, 64);
    return out;
}

std::string detectHostPlatformId() {
#if defined(__wasi__)
    return "wasm32-wasi";
#elif defined(__EMSCRIPTEN__)
    return "wasm32";
#else
    const char* osName =
#if defined(__ANDROID__)
        "android";
#elif defined(_WIN32)
        "windows";
#elif defined(__APPLE__)
        "macos";
#elif defined(__linux__)
        "linux";
#else
        "unknown";
#endif
    const char* archName =
#if defined(__wasm32__)
        "wasm32";
#elif defined(__aarch64__) || defined(_M_ARM64)
        "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
        "x86_64";
#elif defined(__arm__) || defined(_M_ARM)
        "arm";
#elif defined(__i386__) || defined(_M_IX86)
        "x86";
#else
        "unknown";
#endif
    return std::string(osName) + "-" + std::string(archName);
#endif
}

BuildReport buildProject(const std::string& projectDir,
                         const std::string& envName,
                         const std::string& outDir,
                         bool includePackage) {
    BuildReport rep;
    rep.environment = envName;
    rep.hostPlatform = detectHostPlatformId();

    std::error_code ec;
    fs::path projCanon = fs::weakly_canonical(fs::path(projectDir), ec);
    if (ec || !fs::exists(projCanon, ec) || !fs::is_directory(projCanon, ec)) {
        rep.error = "Project directory not found: " + projectDir;
        return rep;
    }

    PackageManifest manifest;
    std::string err;
    fs::path tomlPath = projCanon / "muz.toml";
    if (fs::exists(tomlPath, ec)) {
        if (!loadManifestFile(tomlPath.generic_string(), manifest, err)) {
            rep.error = "Invalid muz.toml: " + err;
            return rep;
        }
        rep.projectName = manifest.name;
        rep.version = manifest.version;
        rep.entryFile = manifest.entry.empty() ? "src/main.muz" : manifest.entry;
    } else {
        rep.projectName = projCanon.filename().string();
        rep.version = "0.1.0";
        if (fs::exists(projCanon / "src/main.muz", ec)) rep.entryFile = "src/main.muz";
        else if (fs::exists(projCanon / "main.muz", ec)) rep.entryFile = "main.muz";
        else {
            rep.error = "No muz.toml or entry .muz file found in project.";
            return rep;
        }
        rep.warnings.push_back("No muz.toml found; building inferred entry file '" + rep.entryFile + "'.");
    }

    fs::path lockPath = projCanon / "muz.lock";
    if (fs::exists(lockPath, ec)) {
        Lockfile lock;
        if (!loadLockfile(lockPath.generic_string(), lock, err)) {
            rep.error = "Corrupt or invalid muz.lock: " + err;
            return rep;
        }
        for (const auto& [depName, locked] : lock.packages) {
            if (locked.integrity.rfind("sha256:", 0) != 0) {
                rep.warnings.push_back("Dependency '" + depName + "' in muz.lock lacks sha256 integrity digest.");
            }
        }
    }

    EnvironmentStore envStore;
    if (!loadEnvironmentStore(projCanon.generic_string(), envStore, err)) {
        rep.error = err;
        return rep;
    }
    const ExecutionEnvironment* env = findEnvironment(envStore, envName);
    ExecutionEnvironment fallbackEnv = makePresetEnvironment(ExecutionProfileKind::Production);
    if (!env) {
        rep.warnings.push_back("Environment '" + envName + "' not defined; falling back to production preset.");
        env = &fallbackEnv;
    }

    bool entryEscapes = false;
    std::string chosenEntry = !manifest.entry.empty() ? manifest.entry : env->entryFile;
    if (chosenEntry.empty()) chosenEntry = rep.entryFile;
    fs::path entryResolved = resolveProjectSubPath(projCanon, chosenEntry, entryEscapes);
    if (entryEscapes || !fs::exists(entryResolved, ec) || !fs::is_regular_file(entryResolved, ec)) {
        rep.error = "Build entry file not found inside project: " + chosenEntry;
        return rep;
    }
    rep.entryFile = fs::relative(entryResolved, projCanon, ec).generic_string();

    RuntimePolicy policy;
    if (!toRuntimePolicy(*env, projCanon.generic_string(), policy, err)) {
        rep.error = err;
        return rep;
    }
    fs::path installedMods = projCanon / "muz_modules";
    if (fs::exists(installedMods, ec) && fs::is_directory(installedMods, ec)) {
        policy.addModuleSearchPath(installedMods.generic_string());
    }

    MuzEngine engine;
    engine.setPolicy(policy);
    DiagnosticEngine diagnostics;
    CompilationArtifacts art = engine.compileFile(entryResolved.generic_string(), diagnostics);
    if (!art.ok || diagnostics.hasErrors()) {
        std::ostringstream oss;
        diagnostics.printAll(oss);
        rep.error = oss.str().empty() ? "Compilation failed." : oss.str();
        return rep;
    }

    bool outEscapes = false;
    fs::path outAbs = resolveProjectSubPath(projCanon, outDir, outEscapes);
    if (outEscapes) {
        rep.error = "Build output directory escapes project root: " + outDir;
        return rep;
    }
    fs::create_directories(outAbs, ec);
    if (ec) {
        rep.error = "Failed to create build output directory: " + ec.message();
        return rep;
    }

    std::vector<std::uint8_t> bcBytes;
    if (!serializeBytecode(art.bytecode, bcBytes, err)) {
        rep.error = "Bytecode serialization failed: " + err;
        return rep;
    }
    BytecodeProgram verified;
    if (!deserializeBytecode(bcBytes, StdLib::builtins().size(), verified, err)) {
        rep.error = "Bytecode self-verification failed: " + err;
        return rep;
    }

    std::string safeName = rep.projectName.empty() ? "app" : rep.projectName;
    fs::path mbcPath = outAbs / (safeName + ".mbc");
    {
        std::ofstream ofs(mbcPath, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            rep.error = "Failed to write bytecode artifact: " + mbcPath.generic_string();
            return rep;
        }
        ofs.write(reinterpret_cast<const char*>(bcBytes.data()), static_cast<std::streamsize>(bcBytes.size()));
        if (!ofs.good()) {
            rep.error = "Failed flushing bytecode artifact.";
            return rep;
        }
    }

    std::string bcStr(reinterpret_cast<const char*>(bcBytes.data()), bcBytes.size());
    rep.bytecodeSha256 = "sha256:" + sha256Hex(bcStr);
    rep.bytecodeBytes = bcBytes.size();
    rep.functionCount = art.bytecode.functions.size();
    rep.globalCount = art.bytecode.globalCount;
    rep.moduleCount = art.bytecode.modules.size();
    rep.artifactBytecodePath = fs::relative(mbcPath, projCanon, ec).generic_string();

    if (includePackage && fs::exists(tomlPath, ec)) {
        std::string archiveText, archiveIntegrity;
        if (!packPackageDirectory(projCanon.generic_string(), archiveText, archiveIntegrity, err)) {
            rep.warnings.push_back("Package archive skipped: " + err);
        } else {
            fs::path pkgPath = outAbs / (safeName + "-" + rep.version + ".muzpkg");
            std::ofstream ofs(pkgPath, std::ios::binary | std::ios::trunc);
            if (ofs) {
                ofs << archiveText;
                rep.packageSha256 = archiveIntegrity;
                rep.artifactPackagePath = fs::relative(pkgPath, projCanon, ec).generic_string();
            }
        }
    }

    // Write build-manifest.json recording verified platform and artifact hashes
    auto man = std::make_shared<DictData>();
    setStr(man, "format", "muz-build-manifest-v1");
    setStr(man, "muzVersion", MUZ_VERSION);
    setStr(man, "bytecodeFormatVersion", std::to_string(MUZ_BYTECODE_FORMAT_VERSION));
    setStr(man, "projectName", rep.projectName);
    setStr(man, "version", rep.version);
    setStr(man, "environment", rep.environment);
    setStr(man, "hostPlatform", rep.hostPlatform);
    setStr(man, "entryFile", rep.entryFile);
    setStr(man, "bytecodeArtifact", rep.artifactBytecodePath);
    setStr(man, "bytecodeSha256", rep.bytecodeSha256);
    setInt(man, "bytecodeBytes", static_cast<std::int64_t>(rep.bytecodeBytes));
    setInt(man, "functionCount", static_cast<std::int64_t>(rep.functionCount));
    setInt(man, "globalCount", static_cast<std::int64_t>(rep.globalCount));
    setInt(man, "moduleCount", static_cast<std::int64_t>(rep.moduleCount));
    if (!rep.artifactPackagePath.empty()) {
        setStr(man, "packageArtifact", rep.artifactPackagePath);
        setStr(man, "packageSha256", rep.packageSha256);
    }
    setStr(man, "portabilityNote", "Portable MUZ bytecode (.mbc) executed on C++20 MUZ VM; verified on " + rep.hostPlatform + ".");

    std::string manText, jsonErr;
    stringifyJson(Value::makeDict(man), manText, jsonErr, true, 64);
    fs::path manPath = outAbs / "build-manifest.json";
    {
        std::ofstream ofs(manPath, std::ios::binary | std::ios::trunc);
        if (ofs) ofs << manText << "\n";
    }
    rep.buildManifestPath = fs::relative(manPath, projCanon, ec).generic_string();
    rep.ok = true;
    return rep;
}

std::string buildReportToJson(const BuildReport& report) {
    auto d = std::make_shared<DictData>();
    setBool(d, "ok", report.ok);
    setStr(d, "projectName", report.projectName);
    setStr(d, "version", report.version);
    setStr(d, "environment", report.environment);
    setStr(d, "entryFile", report.entryFile);
    setStr(d, "artifactBytecodePath", report.artifactBytecodePath);
    setStr(d, "artifactPackagePath", report.artifactPackagePath);
    setStr(d, "buildManifestPath", report.buildManifestPath);
    setStr(d, "bytecodeSha256", report.bytecodeSha256);
    setStr(d, "packageSha256", report.packageSha256);
    setStr(d, "hostPlatform", report.hostPlatform);
    setInt(d, "functionCount", static_cast<std::int64_t>(report.functionCount));
    setInt(d, "globalCount", static_cast<std::int64_t>(report.globalCount));
    setInt(d, "moduleCount", static_cast<std::int64_t>(report.moduleCount));
    setInt(d, "bytecodeBytes", static_cast<std::int64_t>(report.bytecodeBytes));
    auto wArr = std::make_shared<ArrayData>();
    for (const auto& w : report.warnings) wArr->push_back(Value::makeString(w));
    setArr(d, "warnings", wArr);
    setStr(d, "error", report.error);
    std::string out, err;
    stringifyJson(Value::makeDict(d), out, err, true, 64);
    return out;
}

} // namespace muz
