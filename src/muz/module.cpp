#include "muz/module.hpp"

#include "muz/compiler.hpp"
#include "muz/lexer.hpp"
#include "muz/parser.hpp"
#include "muz/stdlib.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <new>
#include <sstream>

namespace muz {

namespace fs = std::filesystem;

namespace {

bool isSubPath(const fs::path& child, const fs::path& root) {
    auto rootIt = root.begin();
    auto childIt = child.begin();
    for (; rootIt != root.end(); ++rootIt, ++childIt) {
        if (childIt == child.end() || *childIt != *rootIt) {
            return false;
        }
    }
    return true;
}

bool hasParentTraversalSegment(const std::string& raw) {
    std::size_t i = 0;
    while (i < raw.size()) {
        std::size_t slash = raw.find_first_of("/\\", i);
        std::string seg = (slash == std::string::npos) ? raw.substr(i) : raw.substr(i, slash - i);
        if (seg == "..") {
            return true;
        }
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    return false;
}

ModuleInterface makeStdInterface(const StdModuleSpec& spec, std::size_t namespaceSlot) {
    ModuleInterface iface;
    iface.moduleId = spec.name;
    iface.displayName = spec.name;
    iface.isStdModule = true;
    iface.namespaceGlobalSlot = namespaceSlot;
    iface.hasRuntimeSlots = true;
    for (const auto& m : spec.members) {
        ExportedSymbolInfo info;
        info.name = m.name;
        info.isConst = true;
        info.isPrivate = false;
        if (m.isConstant) {
            info.kind = SymbolKind::Constant;
            info.isStdConstant = true;
            info.constantValue = m.constantValue;
        } else {
            info.kind = SymbolKind::Builtin;
            info.isBuiltin = true;
            info.builtinIndex = m.builtinIndex;
            info.minArity = m.minArgs;
            info.maxArity = m.maxArgs;
        }
        iface.exports.emplace(m.name, std::move(info));
    }
    return iface;
}

bool isCanonicalRegularFile(const fs::path& p, fs::path& outCanonical) {
    std::error_code ec;
    fs::file_status st = fs::status(p, ec);
    if (ec || !fs::is_regular_file(st)) {
        return false;
    }
    fs::path canon = fs::canonical(p, ec);
    if (ec) {
        return false;
    }
    outCanonical = std::move(canon);
    return true;
}

void pushUniqueRoot(std::vector<std::string>& roots, const std::string& rawDir) {
    if (rawDir.empty()) return;
    std::error_code ec;
    fs::path p(rawDir);
    if (!fs::exists(p, ec) || !fs::is_directory(p, ec)) {
        return;
    }
    fs::path canon = fs::canonical(p, ec);
    if (ec) return;
    std::string s = canon.string();
    if (std::find(roots.begin(), roots.end(), s) == roots.end()) {
        roots.push_back(std::move(s));
    }
}

} // namespace

ModuleLoader::ModuleLoader(const RuntimePolicy& policy,
                           DiagnosticEngine& diagnostics,
                           std::ostream& traceOut)
    : policy_(policy), diagnostics_(diagnostics), traceOut_(traceOut) {
    for (const auto& r : policy_.moduleRoots) {
        pushUniqueRoot(authorizedRoots_, r);
    }
    for (const auto& sp : policy_.moduleSearchPaths) {
        pushUniqueRoot(authorizedRoots_, sp);
    }
}

bool ModuleLoader::hasInvalidPathChars(const std::string& path) const noexcept {
    if (path.empty()) return true;
    for (unsigned char c : path) {
        if (c == 0 || c < 0x20 || c == 0x7F) {
            return true;
        }
    }
    return false;
}

bool ModuleLoader::isInsideAuthorizedRoots(const std::string& canonicalPath) const {
    if (authorizedRoots_.empty()) {
        return false;
    }
    fs::path child(canonicalPath);
    for (const auto& rootStr : authorizedRoots_) {
        if (isSubPath(child, fs::path(rootStr))) {
            return true;
        }
    }
    return false;
}

bool ModuleLoader::readModuleFile(const std::string& path,
                                  std::string& outSource,
                                  std::string& outError) const {
    std::error_code ec;
    fs::path p(path);
    if (fs::is_directory(p, ec)) {
        outError = "Path is a directory, not a module file: " + path;
        return false;
    }
    std::uintmax_t size = fs::file_size(p, ec);
    if (!ec && policy_.maxModuleBytes > 0 && size > policy_.maxModuleBytes) {
        outError = "Module file exceeds maximum allowed size (" +
                   std::to_string(policy_.maxModuleBytes) + " bytes): " + path;
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs.is_open()) {
        outError = "Unable to open module file: " + path;
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (!ifs.good() && !ifs.eof()) {
        outError = "Failed while reading module file: " + path;
        return false;
    }
    outSource = oss.str();
    if (policy_.maxModuleBytes > 0 && outSource.size() > policy_.maxModuleBytes) {
        outSource.clear();
        outError = "Module file exceeds maximum allowed size (" +
                   std::to_string(policy_.maxModuleBytes) + " bytes): " + path;
        return false;
    }
    return true;
}

std::string ModuleLoader::makeDisplayName(const std::string& canonicalPath) const {
    if (!authorizedRoots_.empty()) {
        std::error_code ec;
        fs::path p(canonicalPath);
        fs::path root(authorizedRoots_.front());
        if (isSubPath(p, root)) {
            fs::path rel = fs::relative(p, root, ec);
            if (!ec && !rel.empty()) {
                return rel.generic_string();
            }
        }
    }
    return fs::path(canonicalPath).filename().generic_string();
}

bool ModuleLoader::resolveFilePath(const std::string& importPath,
                                   const std::string& importingDir,
                                   const SourceLocation& loc,
                                   std::string& outCanonicalPath,
                                   std::string& outError) const {
    (void)loc;
    if (hasInvalidPathChars(importPath)) {
        outError = "Invalid module path.";
        return false;
    }

    fs::path req(importPath);
    bool hasDrivePrefix = importPath.size() >= 2 &&
                          ((importPath[0] >= 'a' && importPath[0] <= 'z') ||
                           (importPath[0] >= 'A' && importPath[0] <= 'Z')) &&
                          importPath[1] == ':';
    bool isAbsoluteOrRooted = req.is_absolute() || req.has_root_directory() ||
                              (!importPath.empty() && (importPath[0] == '/' || importPath[0] == '\\')) ||
                              hasDrivePrefix;
    if (isAbsoluteOrRooted) {
        outError = "Absolute module import paths are not allowed: '" + importPath + "'.";
        return false;
    }

    bool isRelative = (importPath.rfind("./", 0) == 0 ||
                       importPath.rfind("../", 0) == 0 ||
                       importPath.rfind(".\\", 0) == 0 ||
                       importPath.rfind("..\\", 0) == 0);

    if (!isRelative && hasParentTraversalSegment(importPath)) {
        outError = "Invalid module path containing '..' traversal: '" + importPath + "'.";
        return false;
    }

    auto tryCandidate = [&](const fs::path& base, std::string& resolved, bool& outsideRoot) -> bool {
        outsideRoot = false;
        std::vector<fs::path> candidates;
        if (req.extension() == ".muz") {
            candidates.push_back(base / req);
        } else {
            candidates.push_back(base / (importPath + ".muz"));
            candidates.push_back(base / req / "index.muz");
            candidates.push_back(base / req);
        }
        for (const auto& cand : candidates) {
            fs::path canon;
            if (isCanonicalRegularFile(cand, canon)) {
                if (!isInsideAuthorizedRoots(canon.string())) {
                    outsideRoot = true;
                    return false;
                }
                resolved = canon.string();
                return true;
            }
        }
        return false;
    };

    bool sawOutsideRoot = false;
    std::string found;

    if (isRelative) {
        if (importingDir.empty()) {
            outError = "Relative import '" + importPath + "' is not available without a base directory.";
            return false;
        }
        if (tryCandidate(fs::path(importingDir), found, sawOutsideRoot)) {
            outCanonicalPath = std::move(found);
            return true;
        }
        if (sawOutsideRoot) {
            outError = "Module import escapes authorized project roots: '" + importPath + "'.";
            return false;
        }
        outError = "Module not found: '" + importPath + "'.";
        return false;
    }

    // Non-relative import: check importing dir's authorized roots & configured search paths in order.
    for (const auto& rootStr : authorizedRoots_) {
        if (tryCandidate(fs::path(rootStr), found, sawOutsideRoot)) {
            outCanonicalPath = std::move(found);
            return true;
        }
        if (sawOutsideRoot) {
            outError = "Module import escapes authorized project roots: '" + importPath + "'.";
            return false;
        }
    }

    outError = "Module not found: '" + importPath + "'.";
    return false;
}

const ModuleInterface* ModuleLoader::getOrCreateStdInterface(const std::string& stdName) {
    const StdModuleSpec* spec = StdLib::findStdModule(stdName);
    if (!spec) {
        return nullptr;
    }
    auto it = stdInterfaces_.find(spec->name);
    if (it != stdInterfaces_.end()) {
        return &it->second;
    }
    std::size_t nsSlot = nextGlobalSlot_++;
    stdNamespaceSlots_[spec->name] = nsSlot;
    usedStdModules_.push_back(spec->name);

    ModuleInterface iface = makeStdInterface(*spec, nsSlot);
    auto [insertedIt, ok] = stdInterfaces_.emplace(spec->name, std::move(iface));
    (void)ok;
    if (policy_.traceModules) {
        traceOut_ << "[module] resolved std module '" << spec->name << "'\n";
    }
    return &insertedIt->second;
}

LoadedModule* ModuleLoader::analyzeLoadedModule(std::unique_ptr<LoadedModule> mod,
                                                  const std::string& moduleDir,
                                                  std::size_t depth) {
    LoadedModule* modPtr = mod.get();
    moduleById_[modPtr->moduleId] = modPtr;

    if (policy_.traceModules) {
        traceOut_ << "[module] analyzing '" << modPtr->displayName << "' (depth=" << depth << ")\n";
    }

    Lexer lexer(modPtr->source, modPtr->displayName, diagnostics_);
    modPtr->tokens = lexer.tokenize();

    Parser parser(modPtr->tokens, diagnostics_);
    modPtr->ast = parser.parse();

    if (diagnostics_.hasErrors()) {
        orderedModules_.push_back(std::move(mod));
        return modPtr;
    }

    // Reserve runtime slots for non-entry modules BEFORE resolving child imports?
    // Wait: we want child dependencies to get analyzed and assigned slots BEFORE this module's
    // SemanticAnalyzer runs so global slots never overlap!
    // Pre-pass: recursively load and analyze all top-level ImportStmt dependencies first.
    std::unordered_map<std::string, std::string> resolvedMap; // raw import path -> moduleId
    for (const auto& stmtPtr : modPtr->ast.statements) {
        auto* imp = dynamic_cast<ImportStmt*>(stmtPtr.get());
        if (!imp) continue;

        if (const StdModuleSpec* spec = StdLib::findStdModule(imp->modulePath)) {
            getOrCreateStdInterface(spec->name);
            resolvedMap[imp->modulePath] = spec->name;
            continue;
        }

        std::string canonicalDep;
        std::string resolveErr;
        if (!resolveFilePath(imp->modulePath, moduleDir, imp->location, canonicalDep, resolveErr)) {
            diagnostics_.reportSemantic(imp->location, resolveErr);
            continue;
        }

        if (policy_.traceModules) {
            traceOut_ << "[module] '" << modPtr->displayName << "' imports '" << imp->modulePath
                      << "' -> '" << makeDisplayName(canonicalDep) << "'\n";
        }

        if (visitStates_.count(canonicalDep) > 0 && visitStates_[canonicalDep] == VisitState::Visiting) {
            std::ostringstream chain;
            auto it = std::find(activeStack_.begin(), activeStack_.end(), canonicalDep);
            if (it != activeStack_.end()) {
                for (; it != activeStack_.end(); ++it) {
                    chain << makeDisplayName(*it) << " -> ";
                }
            }
            chain << makeDisplayName(canonicalDep);
            diagnostics_.reportSemantic(imp->location,
                "Circular module dependency detected: " + chain.str());
            continue;
        }

        LoadedModule* dep = loadAndAnalyzeRecursive(canonicalDep, false, imp->location, depth + 1);
        if (dep) {
            resolvedMap[imp->modulePath] = dep->moduleId;
        }
    }

    if (diagnostics_.hasErrors()) {
        orderedModules_.push_back(std::move(mod));
        return modPtr;
    }

    SemanticAnalyzer semantic(diagnostics_);
    SemanticModuleOptions opts;
    opts.moduleId = modPtr->moduleId;
    opts.displayName = modPtr->displayName;
    opts.globalSlotOffset = nextGlobalSlot_;
    opts.functionIndexOffset = nextFunctionIndex_;
    opts.nextTypeIdOffset = nextTypeId_;
    opts.isModule = !modPtr->isEntry;
    opts.allocateRuntimeSlots = !modPtr->isEntry;
    opts.resolveModule = [this, &resolvedMap](const std::string& importPath,
                                               const SourceLocation& loc,
                                               std::string& outError) -> const ModuleInterface* {
        (void)loc;
        auto itMap = resolvedMap.find(importPath);
        if (itMap == resolvedMap.end()) {
            if (const StdModuleSpec* spec = StdLib::findStdModule(importPath)) {
                return getOrCreateStdInterface(spec->name);
            }
            outError = "Module '" + importPath + "' could not be resolved.";
            return nullptr;
        }
        const std::string& id = itMap->second;
        auto itStd = stdInterfaces_.find(id);
        if (itStd != stdInterfaces_.end()) {
            return &itStd->second;
        }
        auto itMod = moduleById_.find(id);
        if (itMod != moduleById_.end() && itMod->second->isAnalyzed) {
            return &itMod->second->iface;
        }
        outError = "Module '" + importPath + "' is not initialized (possible circular dependency).";
        return nullptr;
    };

    modPtr->iface = semantic.analyzeModule(modPtr->ast, opts);
    nextGlobalSlot_ = semantic.nextGlobalSlot();
    nextFunctionIndex_ = semantic.nextFunctionIndex();
    nextTypeId_ = semantic.nextTypeId();
    modPtr->isAnalyzed = true;

    orderedModules_.push_back(std::move(mod));
    return modPtr;
}

LoadedModule* ModuleLoader::loadAndAnalyzeRecursive(const std::string& canonicalPath,
                                                    bool isEntry,
                                                    const SourceLocation& importLoc,
                                                    std::size_t depth) {
    auto existingState = visitStates_.find(canonicalPath);
    if (existingState != visitStates_.end()) {
        if (existingState->second == VisitState::Visited) {
            if (policy_.traceModules) {
                traceOut_ << "[module] cache hit '" << makeDisplayName(canonicalPath) << "'\n";
            }
            auto itMod = moduleById_.find(canonicalPath);
            return (itMod != moduleById_.end()) ? itMod->second : nullptr;
        }
        std::ostringstream chain;
        auto it = std::find(activeStack_.begin(), activeStack_.end(), canonicalPath);
        if (it != activeStack_.end()) {
            for (; it != activeStack_.end(); ++it) {
                chain << makeDisplayName(*it) << " -> ";
            }
        }
        chain << makeDisplayName(canonicalPath);
        diagnostics_.reportSemantic(importLoc,
            "Circular module dependency detected: " + chain.str());
        return nullptr;
    }

    if (policy_.maxImportDepth > 0 && depth > policy_.maxImportDepth) {
        diagnostics_.reportSemantic(importLoc,
            "Maximum module import depth exceeded (limit: " +
            std::to_string(policy_.maxImportDepth) + ").");
        return nullptr;
    }

    if (policy_.maxModules > 0 && orderedModules_.size() + activeStack_.size() >= policy_.maxModules) {
        diagnostics_.reportSemantic(importLoc,
            "Maximum module count exceeded (limit: " +
            std::to_string(policy_.maxModules) + ").");
        return nullptr;
    }

    std::string source;
    std::string readErr;
    if (!readModuleFile(canonicalPath, source, readErr)) {
        diagnostics_.reportSemantic(importLoc, readErr);
        return nullptr;
    }

    visitStates_[canonicalPath] = VisitState::Visiting;
    activeStack_.push_back(canonicalPath);

    auto mod = std::make_unique<LoadedModule>();
    mod->moduleId = canonicalPath;
    mod->displayName = makeDisplayName(canonicalPath);
    mod->source = std::move(source);
    mod->isEntry = isEntry;

    std::string dir = fs::path(canonicalPath).parent_path().string();
    LoadedModule* result = analyzeLoadedModule(std::move(mod), dir, depth);

    activeStack_.pop_back();
    visitStates_[canonicalPath] = VisitState::Visited;
    return result;
}

void ModuleLoader::compileLinkedResult(ModuleProjectResult& result) {
    LinkedCompilationInput input;
    input.totalGlobalCount = nextGlobalSlot_;
    input.stdModuleNamespaceSlots = stdNamespaceSlots_;
    input.usedStdModules = usedStdModules_;
    input.modules.reserve(orderedModules_.size());
    for (const auto& modPtr : orderedModules_) {
        LinkedModuleUnit unit;
        unit.ast = &modPtr->ast;
        unit.iface = modPtr->iface;
        unit.moduleId = modPtr->moduleId;
        unit.displayName = modPtr->displayName;
        unit.isEntry = modPtr->isEntry;
        input.modules.push_back(std::move(unit));
    }

    BytecodeCompiler compiler(diagnostics_);
    result.bytecode = compiler.compileLinked(input);
    result.ok = !diagnostics_.hasErrors();
}

ModuleProjectResult ModuleLoader::loadAndCheck(const std::string& entryPath) {
    ModuleProjectResult result;
    try {
        if (hasInvalidPathChars(entryPath)) {
            diagnostics_.reportSemantic(SourceLocation{entryPath, 1, 1}, "Invalid entry module path.");
            return result;
        }
        std::error_code ec;
        fs::path p(entryPath);
        if (fs::is_directory(p, ec)) {
            diagnostics_.reportSemantic(SourceLocation{entryPath, 1, 1},
                "Entry path is a directory, not a source file: " + entryPath);
            return result;
        }
        fs::path canonicalEntry;
        if (!isCanonicalRegularFile(p, canonicalEntry)) {
            diagnostics_.reportSemantic(SourceLocation{entryPath, 1, 1},
                "Entry module file not found: " + entryPath);
            return result;
        }

        // Default project root is the entry file's directory if none explicitly configured.
        if (policy_.moduleRoots.empty()) {
            pushUniqueRoot(authorizedRoots_, canonicalEntry.parent_path().string());
        } else {
            // Ensure entry file itself is reachable when user explicitly supplies roots.
            if (!isInsideAuthorizedRoots(canonicalEntry.string())) {
                pushUniqueRoot(authorizedRoots_, canonicalEntry.parent_path().string());
            }
        }

        LoadedModule* entry = loadAndAnalyzeRecursive(
            canonicalEntry.string(),
            true,
            SourceLocation{entryPath, 1, 1},
            0);

        result.totalGlobalCount = nextGlobalSlot_;
        result.totalFunctionCount = nextFunctionIndex_;
        if (entry) {
            result.entryModuleId = entry->moduleId;
        }
        result.modules = std::move(orderedModules_);
        result.ok = !diagnostics_.hasErrors() && entry != nullptr;
    } catch (const std::bad_alloc&) {
        diagnostics_.reportSemantic(SourceLocation{entryPath, 1, 1},
            "Out of memory (allocation failed).");
        result.ok = false;
    }
    return result;
}

ModuleProjectResult ModuleLoader::loadAndCompile(const std::string& entryPath) {
    ModuleProjectResult result = loadAndCheck(entryPath);
    if (!result.ok) {
        return result;
    }
    try {
        orderedModules_ = std::move(result.modules);
        compileLinkedResult(result);
        result.modules = std::move(orderedModules_);
    } catch (const std::bad_alloc&) {
        diagnostics_.reportSemantic(SourceLocation{entryPath, 1, 1},
            "Out of memory (allocation failed).");
        result.ok = false;
    }
    return result;
}

ModuleProjectResult ModuleLoader::loadSourceAndCheck(const std::string& source,
                                                     const std::string& displayName,
                                                     const std::string& baseDir) {
    ModuleProjectResult result;
    try {
        std::string effectiveBase = baseDir;
        if (!effectiveBase.empty()) {
            pushUniqueRoot(authorizedRoots_, effectiveBase);
        }

        auto mod = std::make_unique<LoadedModule>();
        mod->moduleId = displayName;
        mod->displayName = displayName;
        mod->source = source;
        mod->isEntry = true;

        LoadedModule* entry = analyzeLoadedModule(std::move(mod), effectiveBase, 0);
        result.totalGlobalCount = nextGlobalSlot_;
        result.totalFunctionCount = nextFunctionIndex_;
        if (entry) {
            result.entryModuleId = entry->moduleId;
        }
        result.modules = std::move(orderedModules_);
        result.ok = !diagnostics_.hasErrors() && entry != nullptr;
    } catch (const std::bad_alloc&) {
        diagnostics_.reportSemantic(SourceLocation{displayName, 1, 1},
            "Out of memory (allocation failed).");
        result.ok = false;
    }
    return result;
}

ModuleProjectResult ModuleLoader::loadSourceAndCompile(const std::string& source,
                                                       const std::string& displayName,
                                                       const std::string& baseDir) {
    ModuleProjectResult result = loadSourceAndCheck(source, displayName, baseDir);
    if (!result.ok) {
        return result;
    }
    try {
        orderedModules_ = std::move(result.modules);
        compileLinkedResult(result);
        result.modules = std::move(orderedModules_);
    } catch (const std::bad_alloc&) {
        diagnostics_.reportSemantic(SourceLocation{displayName, 1, 1},
            "Out of memory (allocation failed).");
        result.ok = false;
    }
    return result;
}

} // namespace muz
