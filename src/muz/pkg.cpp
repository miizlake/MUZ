#include "muz/pkg.hpp"

#include "muz/common.hpp"
#include "muz/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace muz {

namespace fs = std::filesystem;

namespace {

std::string trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string stripTomlComment(const std::string& line) {
    bool inQuotes = false;
    bool escaped = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (inQuotes) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inQuotes = false;
        } else {
            if (c == '"') inQuotes = true;
            else if (c == '#') return line.substr(0, i);
        }
    }
    return line;
}

bool parseTomlString(const std::string& raw, std::string& out, std::string& outError) {
    std::string s = trim(raw);
    if (s.size() < 2 || s.front() != '"' || s.back() != '"') {
        outError = "Expected quoted string, got '" + s + "'.";
        return false;
    }
    out.clear();
    for (std::size_t i = 1; i + 1 < s.size(); ++i) {
        char c = s[i];
        if (c == '\\') {
            if (i + 2 >= s.size()) {
                outError = "Unterminated escape sequence in string.";
                return false;
            }
            char n = s[++i];
            switch (n) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case 'n': out.push_back('\n'); break;
                case 't': out.push_back('\t'); break;
                case 'r': out.push_back('\r'); break;
                default:
                    outError = std::string("Unsupported escape '\\") + n + "' in TOML string.";
                    return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return true;
}

std::string escapeTomlString(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            default: out.push_back(c); break;
        }
    }
    out.push_back('"');
    return out;
}

bool parseTomlStringArray(const std::string& raw, std::vector<std::string>& out, std::string& outError) {
    std::string s = trim(raw);
    if (s.size() < 2 || s.front() != '[' || s.back() != ']') {
        outError = "Expected string array, got '" + s + "'.";
        return false;
    }
    out.clear();
    std::string inner = trim(s.substr(1, s.size() - 2));
    if (inner.empty()) return true;

    bool inQuotes = false;
    bool escaped = false;
    std::string cur;
    for (std::size_t i = 0; i <= inner.size(); ++i) {
        char c = (i < inner.size()) ? inner[i] : ',';
        if (inQuotes) {
            cur.push_back(c);
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inQuotes = false;
        } else {
            if (c == '"') {
                inQuotes = true;
                cur.push_back(c);
            } else if (c == ',') {
                std::string item = trim(cur);
                if (!item.empty()) {
                    std::string parsed;
                    if (!parseTomlString(item, parsed, outError)) return false;
                    out.push_back(std::move(parsed));
                }
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
    }
    if (inQuotes) {
        outError = "Unterminated string in TOML array.";
        return false;
    }
    return true;
}

bool parseInlineTable(const std::string& raw,
                      std::map<std::string, std::string>& out,
                      std::string& outError) {
    std::string s = trim(raw);
    if (s.size() < 2 || s.front() != '{' || s.back() != '}') {
        outError = "Expected inline table, got '" + s + "'.";
        return false;
    }
    out.clear();
    std::string inner = trim(s.substr(1, s.size() - 2));
    if (inner.empty()) return true;

    bool inQuotes = false;
    bool escaped = false;
    std::string cur;
    for (std::size_t i = 0; i <= inner.size(); ++i) {
        char c = (i < inner.size()) ? inner[i] : ',';
        if (inQuotes) {
            cur.push_back(c);
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inQuotes = false;
        } else if (c == '"') {
            inQuotes = true;
            cur.push_back(c);
        } else if (c == ',') {
            std::string pair = trim(cur);
            if (!pair.empty()) {
                std::size_t eq = pair.find('=');
                if (eq == std::string::npos) {
                    outError = "Expected key = value in inline table entry '" + pair + "'.";
                    return false;
                }
                std::string k = trim(pair.substr(0, eq));
                std::string v = trim(pair.substr(eq + 1));
                std::string pv;
                if (!parseTomlString(v, pv, outError)) return false;
                out[k] = pv;
            }
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (inQuotes) {
        outError = "Unterminated string in inline table.";
        return false;
    }
    return true;
}

bool readAllText(const fs::path& path, std::string& out, std::string& outError) {
    std::error_code ec;
    if (!fs::exists(path, ec) || fs::is_directory(path, ec)) {
        outError = "File not found: '" + path.generic_string() + "'.";
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        outError = "Failed to open '" + path.generic_string() + "'.";
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    out = oss.str();
    return true;
}

bool writeAllText(const fs::path& path, const std::string& content, std::string& outError) {
    std::error_code ec;
    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path(), ec);
        if (ec) {
            outError = "Failed to create directory '" + path.parent_path().generic_string() + "': " + ec.message();
            return false;
        }
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        outError = "Failed to write '" + path.generic_string() + "'.";
        return false;
    }
    ofs << content;
    if (!ofs.good()) {
        outError = "I/O error writing '" + path.generic_string() + "'.";
        return false;
    }
    return true;
}

std::string resolveCacheDir(const PackageOptions& opts) {
    return opts.cacheDir.empty() ? defaultCacheDir() : opts.cacheDir;
}

std::string base64Encode(const std::string& input) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((input.size() + 2) / 3) * 4);
    std::uint32_t val = 0;
    int valb = -6;
    for (unsigned char c : input) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) {
            out.push_back(kTable[(val >> valb) & 0x3Fu]);
            valb -= 6;
        }
    }
    if (valb > -6) out.push_back(kTable[((val << 8) >> (valb + 8)) & 0x3Fu]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

bool base64Decode(const std::string& input, std::string& out) {
    static constexpr int kInvalid = -1;
    std::vector<int> T(256, kInvalid);
    const char* alpha = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (int i = 0; i < 64; ++i) T[static_cast<unsigned char>(alpha[i])] = i;

    out.clear();
    out.reserve((input.size() / 4) * 3);
    int val = 0;
    int valb = -8;
    for (unsigned char c : input) {
        if (c == '=') break;
        if (T[c] == kInvalid) return false;
        val = (val << 6) + T[c];
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<char>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return true;
}

std::string makeRegistryIndexPath(const std::string& regDir) {
    return (fs::path(regDir) / "index.json").generic_string();
}

bool readJsonFile(const fs::path& path, Value& out, std::string& outError) {
    std::string text;
    if (!readAllText(path, text, outError)) return false;
    return parseJson(text, out, outError);
}

bool writeJsonFile(const fs::path& path, const Value& v, std::string& outError) {
    std::string text;
    if (!stringifyJson(v, text, outError, true, 2)) return false;
    return writeAllText(path, text + "\n", outError);
}

DictKey makeStrKey(const std::string& k) {
    DictKey dk;
    dk.kind = DictKey::Kind::String;
    dk.strVal = k;
    return dk;
}

bool dictGet(const DictPtr& d, const std::string& key, Value& out) {
    if (!d) return false;
    const Value* found = d->find(makeStrKey(key));
    if (!found) return false;
    out = *found;
    return true;
}

std::string dictGetString(const DictPtr& d, const std::string& key, const std::string& fallback = "") {
    Value v;
    if (dictGet(d, key, v) && v.isString()) return v.asString();
    return fallback;
}

void dictSetString(const DictPtr& d, const std::string& key, const std::string& val) {
    d->set(makeStrKey(key), Value::makeString(key), Value::makeString(val));
}

bool isIgnoredPackEntry(const fs::path& rel) {
    for (const auto& part : rel) {
        std::string s = part.string();
        if (s == ".git" || s == "muz_modules" || s == "build" || s == "build_asan" ||
            s == "node_modules" || s == "dist" || s == ".muz") {
            return true;
        }
    }
    return false;
}

bool copyDirectorySafe(const fs::path& src, const fs::path& dst, std::string& outError) {
    std::error_code ec;
    fs::remove_all(dst, ec);
    fs::create_directories(dst, ec);
    if (ec) {
        outError = "Failed to create directory '" + dst.generic_string() + "': " + ec.message();
        return false;
    }
    fs::path canonicalSrc = fs::weakly_canonical(src, ec);
    for (const auto& entry : fs::recursive_directory_iterator(src, ec)) {
        if (entry.is_symlink(ec)) {
            outError = "Refusing symlink inside package path dependency: '" + entry.path().generic_string() + "'.";
            return false;
        }
        fs::path rel = fs::relative(entry.path(), src, ec);
        if (isIgnoredPackEntry(rel)) continue;
        std::string relStr = rel.generic_string();
        if (!isSafeRelativeArchivePath(relStr)) continue;
        fs::path target = dst / rel;
        if (entry.is_directory(ec)) {
            fs::create_directories(target, ec);
        } else if (entry.is_regular_file(ec)) {
            if (target.has_parent_path()) fs::create_directories(target.parent_path(), ec);
            fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                outError = "Failed copying '" + relStr + "': " + ec.message();
                return false;
            }
        }
    }
    (void)canonicalSrc;
    return true;
}

std::string computeDirectoryDigest(const fs::path& dir, std::string& outError) {
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        fs::path rel = fs::relative(entry.path(), dir, ec);
        if (isIgnoredPackEntry(rel)) continue;
        std::string r = rel.generic_string();
        if (isSafeRelativeArchivePath(r)) files.push_back(r);
    }
    std::sort(files.begin(), files.end());
    std::ostringstream canonical;
    for (const auto& rel : files) {
        std::string data;
        if (!readAllText(dir / rel, data, outError)) return "";
        canonical << rel << '\0' << data.size() << '\0' << data << '\0';
    }
    return sha256Digest(canonical.str());
}

} // namespace

bool isValidPackageName(const std::string& name) noexcept {
    if (name.empty() || name.size() > 64) return false;
    if (!(name[0] >= 'a' && name[0] <= 'z')) return false;
    for (char c : name) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        if (!ok) return false;
    }
    if (name == "std" || name == "muz" || name == "core" || name == "con" || name == "nul") {
        return false;
    }
    return true;
}

bool isSafeRelativeArchivePath(const std::string& relPath) noexcept {
    if (relPath.empty() || relPath.size() > 512) return false;
    if (relPath[0] == '/' || relPath[0] == '\\') return false;
    if (relPath.find('\0') != std::string::npos) return false;
    if (relPath.find('\\') != std::string::npos) return false;
    // Reject Windows drive prefixes like "C:"
    if (relPath.size() >= 2 && std::isalpha(static_cast<unsigned char>(relPath[0])) && relPath[1] == ':') {
        return false;
    }
    std::size_t start = 0;
    while (start <= relPath.size()) {
        std::size_t slash = relPath.find('/', start);
        std::string seg = (slash == std::string::npos) ? relPath.substr(start) : relPath.substr(start, slash - start);
        if (seg.empty() || seg == "." || seg == "..") return false;
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return true;
}

bool parseManifest(const std::string& toml, PackageManifest& out, std::string& outError) {
    out = PackageManifest{};
    std::istringstream iss(toml);
    std::string line;
    std::string section;
    std::size_t lineNo = 0;

    while (std::getline(iss, line)) {
        ++lineNo;
        std::string stripped = trim(stripTomlComment(line));
        if (stripped.empty()) continue;

        if (stripped.front() == '[' && stripped.back() == ']') {
            section = trim(stripped.substr(1, stripped.size() - 2));
            if (section == "scripts" || section == "hooks" || section == "install") {
                outError = "Line " + std::to_string(lineNo) +
                           ": Arbitrary install/hook scripts section '[" + section + "]' is disallowed by MUZ security policy.";
                return false;
            }
            continue;
        }

        std::size_t eq = stripped.find('=');
        if (eq == std::string::npos) {
            outError = "Line " + std::to_string(lineNo) + ": Expected 'key = value'.";
            return false;
        }
        std::string key = trim(stripped.substr(0, eq));
        std::string val = trim(stripped.substr(eq + 1));

        if (section == "package") {
            if (key == "name") {
                if (!parseTomlString(val, out.name, outError)) return false;
            } else if (key == "version") {
                if (!parseTomlString(val, out.version, outError)) return false;
            } else if (key == "description") {
                if (!parseTomlString(val, out.description, outError)) return false;
            } else if (key == "license") {
                if (!parseTomlString(val, out.license, outError)) return false;
            } else if (key == "entry") {
                if (!parseTomlString(val, out.entry, outError)) return false;
            } else if (key == "kind") {
                if (!parseTomlString(val, out.kind, outError)) return false;
            } else if (key == "authors") {
                if (!parseTomlStringArray(val, out.authors, outError)) return false;
            } else if (key == "owners") {
                if (!parseTomlStringArray(val, out.owners, outError)) return false;
            } else if (key == "resources") {
                if (!parseTomlStringArray(val, out.resources, outError)) return false;
                for (const auto& r : out.resources) {
                    if (!isSafeRelativeArchivePath(r)) {
                        outError = "Line " + std::to_string(lineNo) + ": Unsafe resource path '" + r + "' in muz.toml.";
                        return false;
                    }
                }
            } else if (key == "scripts" || key == "postinstall" || key == "preinstall") {
                outError = "Line " + std::to_string(lineNo) + ": Install scripts are not permitted in muz.toml.";
                return false;
            }
        } else if (section == "registry") {
            if (key == "url" || key == "path" || key == "default") {
                if (!parseTomlString(val, out.registry, outError)) return false;
            } else if (key == "token" || key == "api_key" || key == "password") {
                outError = "Line " + std::to_string(lineNo) +
                           ": Store registry credentials in MUZ_REGISTRY_TOKEN environment variable, never in muz.toml.";
                return false;
            }
        } else if (section == "dependencies" || section == "dev-dependencies") {
            bool isDev = (section == "dev-dependencies");
            if (!isValidPackageName(key)) {
                outError = "Line " + std::to_string(lineNo) + ": Invalid dependency name '" + key + "'.";
                return false;
            }
            DependencySpec spec;
            spec.name = key;
            spec.isDev = isDev;
            if (!val.empty() && val.front() == '{') {
                std::map<std::string, std::string> tbl;
                if (!parseInlineTable(val, tbl, outError)) return false;
                if (tbl.count("path")) spec.path = tbl["path"];
                if (tbl.count("version")) spec.versionConstraint = tbl["version"];
                if (spec.path.empty()) {
                    VersionConstraint vc;
                    if (!VersionConstraint::parse(spec.versionConstraint, vc, outError)) return false;
                }
            } else {
                if (!parseTomlString(val, spec.versionConstraint, outError)) return false;
                VersionConstraint vc;
                if (!VersionConstraint::parse(spec.versionConstraint, vc, outError)) return false;
            }
            if (isDev) out.devDependencies[key] = std::move(spec);
            else out.dependencies[key] = std::move(spec);
        } else if (section == "lint") {
            if (key == "deny_warnings") {
                if (val == "true") out.lint.denyWarnings = true;
                else if (val == "false") out.lint.denyWarnings = false;
                else {
                    outError = "Line " + std::to_string(lineNo) + ": Expected boolean for deny_warnings.";
                    return false;
                }
            } else if (key == "disable") {
                if (!parseTomlStringArray(val, out.lint.disabledRules, outError)) return false;
            }
        }
    }

    if (out.name.empty() || !isValidPackageName(out.name)) {
        outError = "Manifest [package].name '" + out.name + "' is missing or invalid (use lowercase [a-z][a-z0-9_-]*).";
        return false;
    }
    SemVer ver;
    if (!parseSemVer(out.version, ver, outError)) {
        outError = "Manifest [package].version invalid: " + outError;
        return false;
    }
    if (!isSafeRelativeArchivePath(out.entry)) {
        outError = "Manifest [package].entry '" + out.entry + "' must be a safe relative path.";
        return false;
    }
    return true;
}

std::string serializeManifest(const PackageManifest& m) {
    std::ostringstream oss;
    oss << "[package]\n";
    oss << "name = " << escapeTomlString(m.name) << "\n";
    oss << "version = " << escapeTomlString(m.version) << "\n";
    if (!m.description.empty()) oss << "description = " << escapeTomlString(m.description) << "\n";
    if (!m.license.empty()) oss << "license = " << escapeTomlString(m.license) << "\n";
    oss << "kind = " << escapeTomlString(m.kind.empty() ? "app" : m.kind) << "\n";
    oss << "entry = " << escapeTomlString(m.entry.empty() ? "src/main.muz" : m.entry) << "\n";
    if (!m.authors.empty()) {
        oss << "authors = [";
        for (std::size_t i = 0; i < m.authors.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << escapeTomlString(m.authors[i]);
        }
        oss << "]\n";
    }
    if (!m.owners.empty()) {
        oss << "owners = [";
        for (std::size_t i = 0; i < m.owners.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << escapeTomlString(m.owners[i]);
        }
        oss << "]\n";
    }
    if (!m.resources.empty()) {
        oss << "resources = [";
        for (std::size_t i = 0; i < m.resources.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << escapeTomlString(m.resources[i]);
        }
        oss << "]\n";
    }
    if (!m.registry.empty()) {
        oss << "\n[registry]\n";
        oss << "path = " << escapeTomlString(m.registry) << "\n";
    }
    oss << "\n[dependencies]\n";
    for (const auto& [k, dep] : m.dependencies) {
        if (!dep.path.empty()) {
            oss << k << " = { path = " << escapeTomlString(dep.path) << " }\n";
        } else {
            oss << k << " = " << escapeTomlString(dep.versionConstraint) << "\n";
        }
    }
    if (!m.devDependencies.empty()) {
        oss << "\n[dev-dependencies]\n";
        for (const auto& [k, dep] : m.devDependencies) {
            if (!dep.path.empty()) {
                oss << k << " = { path = " << escapeTomlString(dep.path) << " }\n";
            } else {
                oss << k << " = " << escapeTomlString(dep.versionConstraint) << "\n";
            }
        }
    }
    if (m.lint.denyWarnings || !m.lint.disabledRules.empty()) {
        oss << "\n[lint]\n";
        oss << "deny_warnings = " << (m.lint.denyWarnings ? "true" : "false") << "\n";
        if (!m.lint.disabledRules.empty()) {
            oss << "disable = [";
            for (std::size_t i = 0; i < m.lint.disabledRules.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << escapeTomlString(m.lint.disabledRules[i]);
            }
            oss << "]\n";
        }
    }
    return oss.str();
}

bool loadManifestFile(const std::string& path, PackageManifest& out, std::string& outError) {
    std::string content;
    if (!readAllText(path, content, outError)) return false;
    return parseManifest(content, out, outError);
}

bool saveManifestFile(const std::string& path, const PackageManifest& manifest, std::string& outError) {
    return writeAllText(path, serializeManifest(manifest), outError);
}

bool parseLockfile(const std::string& content, Lockfile& out, std::string& outError) {
    Value root;
    if (!parseJson(content, root, outError)) {
        outError = "Invalid muz.lock JSON: " + outError;
        return false;
    }
    if (!root.isDict() || !root.asDict()) {
        outError = "muz.lock root must be a JSON object.";
        return false;
    }
    out = Lockfile{};
    out.lockVersion = dictGetString(root.asDict(), "lock_version", "1");
    Value pkgsVal;
    if (dictGet(root.asDict(), "packages", pkgsVal) && pkgsVal.isDict() && pkgsVal.asDict()) {
        for (const auto& entry : pkgsVal.asDict()->entries) {
            if (!entry.first.isString() || !entry.second.isDict() || !entry.second.asDict()) continue;
            LockedPackage lp;
            lp.name = entry.first.asString();
            if (!isValidPackageName(lp.name)) {
                outError = "Invalid package name in muz.lock: '" + lp.name + "'.";
                return false;
            }
            lp.version = dictGetString(entry.second.asDict(), "version");
            lp.source = dictGetString(entry.second.asDict(), "source");
            lp.integrity = dictGetString(entry.second.asDict(), "integrity");
            Value devVal;
            if (dictGet(entry.second.asDict(), "dev", devVal) && devVal.isBool()) {
                lp.isDev = devVal.asBool();
            }
            Value depsVal;
            if (dictGet(entry.second.asDict(), "dependencies", depsVal) &&
                depsVal.isArray() && depsVal.asArray()) {
                for (const auto& dv : *depsVal.asArray()) {
                    if (dv.isString()) lp.dependencies.push_back(dv.asString());
                }
            }
            out.packages[lp.name] = std::move(lp);
        }
    }
    return true;
}

std::string serializeLockfile(const Lockfile& lock) {
    auto root = std::make_shared<DictData>();
    dictSetString(root, "lock_version", lock.lockVersion.empty() ? "1" : lock.lockVersion);
    auto pkgs = std::make_shared<DictData>();
    for (const auto& [name, lp] : lock.packages) {
        auto pd = std::make_shared<DictData>();
        dictSetString(pd, "version", lp.version);
        dictSetString(pd, "source", lp.source);
        dictSetString(pd, "integrity", lp.integrity);
        pd->set(makeStrKey("dev"), Value::makeString("dev"), Value::makeBool(lp.isDev));
        auto deps = std::make_shared<ArrayData>();
        for (const auto& d : lp.dependencies) deps->push_back(Value::makeString(d));
        pd->set(makeStrKey("dependencies"), Value::makeString("dependencies"), Value::makeArray(deps));
        pkgs->set(makeStrKey(name), Value::makeString(name), Value::makeDict(pd));
    }
    root->set(makeStrKey("packages"), Value::makeString("packages"), Value::makeDict(pkgs));
    std::string out;
    std::string err;
    stringifyJson(Value::makeDict(root), out, err, true, 2);
    return out + "\n";
}

bool loadLockfile(const std::string& path, Lockfile& out, std::string& outError) {
    std::string content;
    if (!readAllText(path, content, outError)) return false;
    return parseLockfile(content, out, outError);
}

bool saveLockfile(const std::string& path, const Lockfile& lock, std::string& outError) {
    return writeAllText(path, serializeLockfile(lock), outError);
}

bool packPackageDirectory(const std::string& dir,
                          std::string& outArchive,
                          std::string& outIntegrity,
                          std::string& outError,
                          const PackageOptions& opts) {
    fs::path root(dir);
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        outError = "Package directory does not exist: '" + dir + "'.";
        return false;
    }

    PackageManifest manifest;
    if (!loadManifestFile((root / "muz.toml").generic_string(), manifest, outError)) {
        return false;
    }

    std::vector<std::string> relPaths;
    for (const auto& entry : fs::recursive_directory_iterator(root, ec)) {
        if (entry.is_symlink(ec)) {
            outError = "Symlinks are forbidden inside MUZ packages: '" + entry.path().generic_string() + "'.";
            return false;
        }
        if (!entry.is_regular_file(ec)) continue;
        fs::path rel = fs::relative(entry.path(), root, ec);
        if (isIgnoredPackEntry(rel)) continue;
        std::string r = rel.generic_string();
        if (!isSafeRelativeArchivePath(r)) {
            outError = "Unsafe file path in package: '" + r + "'.";
            return false;
        }
        relPaths.push_back(r);
        if (relPaths.size() > opts.maxArchiveFiles) {
            outError = "Package exceeds maximum file count limit (" + std::to_string(opts.maxArchiveFiles) + ").";
            return false;
        }
    }
    std::sort(relPaths.begin(), relPaths.end());

    auto env = std::make_shared<DictData>();
    dictSetString(env, "format", "muzpkg-v1");
    dictSetString(env, "name", manifest.name);
    dictSetString(env, "version", manifest.version);

    auto filesArr = std::make_shared<ArrayData>();
    std::size_t totalBytes = 0;
    for (const auto& rel : relPaths) {
        std::string data;
        if (!readAllText(root / rel, data, outError)) return false;
        totalBytes += data.size();
        if (totalBytes > opts.maxArchiveBytes) {
            outError = "Package exceeds maximum unpacked size limit (" + std::to_string(opts.maxArchiveBytes) + " bytes).";
            return false;
        }
        auto f = std::make_shared<DictData>();
        dictSetString(f, "path", rel);
        dictSetString(f, "sha256", sha256Hex(data));
        dictSetString(f, "content_b64", base64Encode(data));
        filesArr->push_back(Value::makeDict(f));
    }
    env->set(makeStrKey("files"), Value::makeString("files"), Value::makeArray(filesArr));

    if (!stringifyJson(Value::makeDict(env), outArchive, outError, false, 2)) {
        return false;
    }
    outIntegrity = sha256Digest(outArchive);
    return true;
}

bool unpackPackageArchive(const std::string& archive,
                          const std::string& destDir,
                          const std::string& expectedIntegrity,
                          std::string& outError,
                          const PackageOptions& opts) {
    std::string actualIntegrity = sha256Digest(archive);
    if (!expectedIntegrity.empty() && actualIntegrity != expectedIntegrity) {
        outError = "Package integrity mismatch: expected " + expectedIntegrity + ", got " + actualIntegrity + ".";
        return false;
    }

    Value root;
    if (!parseJson(archive, root, outError, JsonLimits{16, opts.maxArchiveBytes * 2})) {
        outError = "Malformed package archive: " + outError;
        return false;
    }
    if (!root.isDict() || !root.asDict()) {
        outError = "Malformed package archive: root must be an object.";
        return false;
    }
    if (dictGetString(root.asDict(), "format") != "muzpkg-v1") {
        outError = "Unsupported package archive format.";
        return false;
    }
    Value filesVal;
    if (!dictGet(root.asDict(), "files", filesVal) || !filesVal.isArray() || !filesVal.asArray()) {
        outError = "Malformed package archive: missing files array.";
        return false;
    }
    const auto& files = *filesVal.asArray();
    if (files.size() > opts.maxArchiveFiles) {
        outError = "Package archive exceeds maximum file count limit.";
        return false;
    }

    std::error_code ec;
    fs::path canonicalBase = fs::weakly_canonical(fs::path(destDir), ec);
    fs::create_directories(canonicalBase, ec);
    if (ec) {
        outError = "Cannot create destination directory '" + destDir + "': " + ec.message();
        return false;
    }

    std::size_t totalBytes = 0;
    std::set<std::string> seenPaths;
    for (const auto& entry : files) {
        if (!entry.isDict() || !entry.asDict()) {
            outError = "Malformed file entry in package archive.";
            return false;
        }
        std::string rel = dictGetString(entry.asDict(), "path");
        std::string hash = dictGetString(entry.asDict(), "sha256");
        std::string b64 = dictGetString(entry.asDict(), "content_b64");
        if (!isSafeRelativeArchivePath(rel)) {
            outError = "Blocked unsafe path in package archive: '" + rel + "'.";
            return false;
        }
        if (!seenPaths.insert(rel).second) {
            outError = "Duplicate file path in package archive: '" + rel + "'.";
            return false;
        }
        std::string decoded;
        if (!base64Decode(b64, decoded)) {
            outError = "Invalid base64 payload for '" + rel + "'.";
            return false;
        }
        totalBytes += decoded.size();
        if (totalBytes > opts.maxArchiveBytes) {
            outError = "Package archive exceeds maximum unpacked size limit.";
            return false;
        }
        if (!hash.empty() && sha256Hex(decoded) != hash) {
            outError = "Per-file SHA-256 mismatch for '" + rel + "'.";
            return false;
        }
        fs::path target = fs::weakly_canonical(canonicalBase / rel, ec);
        std::string baseStr = canonicalBase.generic_string();
        if (!baseStr.empty() && baseStr.back() != '/') baseStr.push_back('/');
        if (target.generic_string().rfind(baseStr, 0) != 0) {
            outError = "Blocked path traversal outside package target directory: '" + rel + "'.";
            return false;
        }
        if (!writeAllText(target, decoded, outError)) return false;
    }
    return true;
}

bool initLocalRegistry(const std::string& registryDir, std::string& outError) {
    std::error_code ec;
    fs::create_directories(fs::path(registryDir) / "packages", ec);
    if (ec) {
        outError = "Failed to initialize registry directory: " + ec.message();
        return false;
    }
    fs::path idx = makeRegistryIndexPath(registryDir);
    if (!fs::exists(idx, ec)) {
        auto root = std::make_shared<DictData>();
        dictSetString(root, "protocol", "muz-registry-v1");
        root->set(makeStrKey("packages"), Value::makeString("packages"), Value::makeDict(std::make_shared<DictData>()));
        return writeJsonFile(idx, Value::makeDict(root), outError);
    }
    return true;
}

bool registryPublish(const std::string& projectDir,
                     const PackageOptions& opts,
                     std::string& outIntegrity,
                     std::string& outError) {
    if (opts.registryDir.empty()) {
        outError = "No package registry configured. Pass --registry <dir> or set [registry].path in muz.toml. (MUZ does not assume a public registry.)";
        return false;
    }
    PackageManifest manifest;
    if (!loadManifestFile((fs::path(projectDir) / "muz.toml").generic_string(), manifest, outError)) {
        return false;
    }
    // Validate dependencies and index BEFORE writing any registry artifacts
    for (const auto& [k, d] : manifest.dependencies) {
        if (!d.path.empty()) {
            outError = "Cannot publish package with local path dependency '" + k + "'.";
            return false;
        }
    }

    if (!initLocalRegistry(opts.registryDir, outError)) return false;

    Value indexVal;
    if (!readJsonFile(makeRegistryIndexPath(opts.registryDir), indexVal, outError)) return false;
    if (!indexVal.isDict() || !indexVal.asDict()) {
        outError = "Corrupted registry index.json.";
        return false;
    }
    std::string proto = dictGetString(indexVal.asDict(), "protocol", "");
    if (!proto.empty() && proto != "muz-registry-v1") {
        outError = "Unsupported registry protocol '" + proto + "' (expected 'muz-registry-v1').";
        return false;
    }
    if (proto.empty()) {
        dictSetString(indexVal.asDict(), "protocol", "muz-registry-v1");
    }

    std::string archive;
    if (!packPackageDirectory(projectDir, archive, outIntegrity, outError, opts)) return false;

    fs::path pkgDir = fs::path(opts.registryDir) / "packages" / manifest.name;
    std::error_code ec;
    fs::create_directories(pkgDir, ec);
    fs::path metaPath = pkgDir / (manifest.version + ".json");
    if (fs::exists(metaPath, ec)) {
        outError = "Package " + manifest.name + "@" + manifest.version + " is already published (versions are immutable).";
        return false;
    }
    std::string archiveFile = manifest.name + "-" + manifest.version + ".muzpkg";
    fs::path archivePath = pkgDir / archiveFile;
    if (!writeAllText(archivePath, archive, outError)) return false;

    auto meta = std::make_shared<DictData>();
    dictSetString(meta, "name", manifest.name);
    dictSetString(meta, "version", manifest.version);
    dictSetString(meta, "description", manifest.description);
    dictSetString(meta, "license", manifest.license);
    dictSetString(meta, "integrity", outIntegrity);
    dictSetString(meta, "archive", archiveFile);
    auto ownersArr = std::make_shared<ArrayData>();
    for (const auto& o : manifest.owners) ownersArr->push_back(Value::makeString(o));
    meta->set(makeStrKey("owners"), Value::makeString("owners"), Value::makeArray(ownersArr));
    auto depsDict = std::make_shared<DictData>();
    for (const auto& [k, d] : manifest.dependencies) {
        dictSetString(depsDict, k, d.versionConstraint);
    }
    meta->set(makeStrKey("dependencies"), Value::makeString("dependencies"), Value::makeDict(depsDict));
    if (!writeJsonFile(metaPath, Value::makeDict(meta), outError)) {
        fs::remove(archivePath, ec);
        return false;
    }

    // Update index.json
    Value pkgsVal;
    DictPtr pkgsDict;
    if (dictGet(indexVal.asDict(), "packages", pkgsVal) && pkgsVal.isDict() && pkgsVal.asDict()) {
        pkgsDict = pkgsVal.asDict();
    } else {
        pkgsDict = std::make_shared<DictData>();
        indexVal.asDict()->set(makeStrKey("packages"), Value::makeString("packages"), Value::makeDict(pkgsDict));
    }
    Value versVal;
    ArrayPtr versArr;
    if (dictGet(pkgsDict, manifest.name, versVal) && versVal.isArray() && versVal.asArray()) {
        versArr = versVal.asArray();
    } else {
        versArr = std::make_shared<ArrayData>();
        pkgsDict->set(makeStrKey(manifest.name), Value::makeString(manifest.name), Value::makeArray(versArr));
    }
    versArr->push_back(Value::makeString(manifest.version));
    if (!writeJsonFile(makeRegistryIndexPath(opts.registryDir), indexVal, outError)) {
        fs::remove(metaPath, ec);
        fs::remove(archivePath, ec);
        return false;
    }
    return true;
}

bool registryListVersions(const std::string& pkgName,
                          const PackageOptions& opts,
                          std::vector<RegistryPackageMeta>& outVersions,
                          std::string& outError) {
    outVersions.clear();
    if (!isValidPackageName(pkgName)) {
        outError = "Invalid package name '" + pkgName + "'.";
        return false;
    }
    if (opts.registryDir.empty()) {
        outError = "No package registry configured.";
        return false;
    }
    Value indexVal;
    if (!readJsonFile(makeRegistryIndexPath(opts.registryDir), indexVal, outError)) return false;
    if (!indexVal.isDict() || !indexVal.asDict()) {
        outError = "Invalid registry index.json.";
        return false;
    }
    Value pkgsVal;
    if (!dictGet(indexVal.asDict(), "packages", pkgsVal) || !pkgsVal.isDict()) {
        return true;
    }
    Value versVal;
    if (!dictGet(pkgsVal.asDict(), pkgName, versVal) || !versVal.isArray()) {
        return true;
    }
    for (const auto& vv : *versVal.asArray()) {
        if (!vv.isString()) continue;
        RegistryPackageMeta m;
        if (registryGetPackageMeta(pkgName, vv.asString(), opts, m, outError)) {
            outVersions.push_back(std::move(m));
        }
    }
    std::sort(outVersions.begin(), outVersions.end(), [](const auto& a, const auto& b) {
        SemVer sa, sb;
        std::string err;
        if (parseSemVer(a.version, sa, err) && parseSemVer(b.version, sb, err)) {
            return sa > sb; // newest first
        }
        return a.version > b.version;
    });
    return true;
}

bool registryGetPackageMeta(const std::string& pkgName,
                            const std::string& version,
                            const PackageOptions& opts,
                            RegistryPackageMeta& outMeta,
                            std::string& outError) {
    if (!isValidPackageName(pkgName)) {
        outError = "Invalid package name '" + pkgName + "'.";
        return false;
    }
    if (opts.registryDir.empty()) {
        outError = "No package registry configured.";
        return false;
    }
    SemVer parsedVer;
    std::string verErr;
    if (!parseSemVer(version, parsedVer, verErr) || !isSafeRelativeArchivePath(version + ".json")) {
        outError = "Invalid package version '" + version + "' in registry lookup.";
        return false;
    }
    fs::path metaPath = fs::path(opts.registryDir) / "packages" / pkgName / (version + ".json");
    Value mv;
    if (!readJsonFile(metaPath, mv, outError)) return false;
    if (!mv.isDict() || !mv.asDict()) {
        outError = "Invalid package metadata for " + pkgName + "@" + version + ".";
        return false;
    }
    outMeta = RegistryPackageMeta{};
    outMeta.name = dictGetString(mv.asDict(), "name", pkgName);
    outMeta.version = dictGetString(mv.asDict(), "version", version);
    outMeta.description = dictGetString(mv.asDict(), "description");
    outMeta.license = dictGetString(mv.asDict(), "license");
    outMeta.integrity = dictGetString(mv.asDict(), "integrity");
    outMeta.archiveFile = dictGetString(mv.asDict(), "archive", pkgName + "-" + version + ".muzpkg");
    if (!isSafeRelativeArchivePath(outMeta.archiveFile)) {
        outError = "Unsafe archive filename in registry metadata.";
        return false;
    }
    Value ownersVal;
    if (dictGet(mv.asDict(), "owners", ownersVal) && ownersVal.isArray()) {
        for (const auto& ov : *ownersVal.asArray()) {
            if (ov.isString()) outMeta.owners.push_back(ov.asString());
        }
    }
    Value depsVal;
    if (dictGet(mv.asDict(), "dependencies", depsVal) && depsVal.isDict()) {
        for (const auto& e : depsVal.asDict()->entries) {
            if (e.first.isString() && e.second.isString()) {
                outMeta.dependencies[e.first.asString()] = e.second.asString();
            }
        }
    }
    return true;
}

bool registrySearch(const std::string& query,
                    const PackageOptions& opts,
                    std::vector<RegistryPackageMeta>& outResults,
                    std::string& outError) {
    outResults.clear();
    if (opts.registryDir.empty()) {
        outError = "No package registry configured.";
        return false;
    }
    Value indexVal;
    if (!readJsonFile(makeRegistryIndexPath(opts.registryDir), indexVal, outError)) return false;
    if (!indexVal.isDict() || !indexVal.asDict()) {
        outError = "Invalid registry index.json.";
        return false;
    }
    std::string proto = dictGetString(indexVal.asDict(), "protocol", "");
    if (!proto.empty() && proto != "muz-registry-v1") {
        outError = "Unsupported registry protocol '" + proto + "' (expected 'muz-registry-v1').";
        return false;
    }
    Value pkgsVal;
    if (!dictGet(indexVal.asDict(), "packages", pkgsVal) || !pkgsVal.isDict()) {
        return true;
    }
    std::string q = query;
    std::transform(q.begin(), q.end(), q.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const auto& entry : pkgsVal.asDict()->entries) {
        if (!entry.first.isString()) continue;
        std::string name = entry.first.asString();
        std::vector<RegistryPackageMeta> vers;
        std::string dummyErr;
        if (!registryListVersions(name, opts, vers, dummyErr) || vers.empty()) continue;
        std::string lowName = name;
        std::string lowDesc = vers.front().description;
        std::transform(lowName.begin(), lowName.end(), lowName.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::transform(lowDesc.begin(), lowDesc.end(), lowDesc.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (q.empty() || lowName.find(q) != std::string::npos || lowDesc.find(q) != std::string::npos) {
            outResults.push_back(vers.front());
        }
    }
    return true;
}

namespace {

struct ResolvedState {
    std::map<std::string, LockedPackage> chosen;
    std::map<std::string, std::vector<VersionConstraint>> constraints;
    std::set<std::string> visiting;
};

bool resolveOne(const DependencySpec& dep,
                const fs::path& baseDir,
                const PackageOptions& opts,
                const std::string& effectiveReg,
                ResolvedState& state,
                std::string& outError) {
    if (opts.allowScripts) {
        outError = "Arbitrary package installation scripts are disabled by MUZ security policy.";
        return false;
    }
    if (state.visiting.count(dep.name)) {
        outError = "Circular package dependency detected involving '" + dep.name + "'.";
        return false;
    }

    if (!dep.path.empty()) {
        fs::path target = fs::path(dep.path);
        if (target.is_relative()) target = baseDir / target;
        std::error_code ec;
        if (!fs::is_directory(target, ec)) {
            outError = "Local path dependency '" + dep.name + "' not found at '" + target.generic_string() + "'.";
            return false;
        }
        PackageManifest sub;
        if (!loadManifestFile((target / "muz.toml").generic_string(), sub, outError)) {
            outError = "Invalid manifest in path dependency '" + dep.name + "': " + outError;
            return false;
        }
        if (sub.name != dep.name) {
            outError = "Path dependency name mismatch: expected '" + dep.name + "', manifest says '" + sub.name + "'.";
            return false;
        }
        if (state.chosen.count(dep.name)) {
            return true;
        }
        std::string digest = computeDirectoryDigest(target, outError);
        if (digest.empty()) return false;
        LockedPackage lp;
        lp.name = dep.name;
        lp.version = sub.version;
        lp.source = "path:" + fs::weakly_canonical(target, ec).generic_string();
        lp.integrity = digest;
        lp.isDev = dep.isDev;
        for (const auto& [k, _] : sub.dependencies) lp.dependencies.push_back(k);
        state.chosen[dep.name] = lp;

        state.visiting.insert(dep.name);
        for (const auto& [_, child] : sub.dependencies) {
            if (!resolveOne(child, target, opts, effectiveReg, state, outError)) {
                state.visiting.erase(dep.name);
                return false;
            }
        }
        state.visiting.erase(dep.name);
        return true;
    }

    VersionConstraint vc;
    if (!VersionConstraint::parse(dep.versionConstraint, vc, outError)) return false;
    state.constraints[dep.name].push_back(vc);

    auto satisfiesAll = [&](const std::string& verStr) {
        SemVer sv;
        std::string e;
        if (!parseSemVer(verStr, sv, e)) return false;
        for (const auto& c : state.constraints[dep.name]) {
            if (!c.matches(sv)) return false;
        }
        return true;
    };

    if (auto it = state.chosen.find(dep.name); it != state.chosen.end()) {
        if (!satisfiesAll(it->second.version)) {
            outError = "Version conflict for package '" + dep.name + "': selected " +
                       it->second.version + " does not satisfy '" + dep.versionConstraint + "'.";
            return false;
        }
        return true;
    }

    PackageOptions regOpts = opts;
    regOpts.registryDir = effectiveReg;

    if (opts.offline) {
        // Offline mode: resolve solely from local cache
        fs::path pkgCache = fs::path(resolveCacheDir(opts)) / dep.name;
        std::error_code ec;
        std::vector<std::string> cachedVers;
        if (fs::is_directory(pkgCache, ec)) {
            for (const auto& entry : fs::directory_iterator(pkgCache, ec)) {
                if (entry.is_directory(ec)) cachedVers.push_back(entry.path().filename().string());
            }
        }
        std::sort(cachedVers.begin(), cachedVers.end(), [](const auto& a, const auto& b) {
            SemVer sa, sb;
            std::string e;
            if (parseSemVer(a, sa, e) && parseSemVer(b, sb, e)) return sa > sb;
            return a > b;
        });
        for (const auto& v : cachedVers) {
            if (!satisfiesAll(v)) continue;
            fs::path cacheDir = pkgCache / v;
            PackageManifest sub;
            if (!loadManifestFile((cacheDir / "muz.toml").generic_string(), sub, outError)) continue;
            std::string digest = computeDirectoryDigest(cacheDir, outError);
            LockedPackage lp;
            lp.name = dep.name;
            lp.version = v;
            lp.source = "cache:" + cacheDir.generic_string();
            lp.integrity = digest;
            lp.isDev = dep.isDev;
            for (const auto& [k, _] : sub.dependencies) lp.dependencies.push_back(k);
            state.chosen[dep.name] = lp;
            state.visiting.insert(dep.name);
            for (const auto& [_, child] : sub.dependencies) {
                if (!resolveOne(child, cacheDir, opts, effectiveReg, state, outError)) {
                    state.visiting.erase(dep.name);
                    return false;
                }
            }
            state.visiting.erase(dep.name);
            return true;
        }
        outError = "Offline install failed: no cached version of '" + dep.name + "' satisfies '" + dep.versionConstraint + "'.";
        return false;
    }

    if (effectiveReg.empty()) {
        outError = "Cannot resolve registry dependency '" + dep.name + " " + dep.versionConstraint +
                   "': no registry configured (pass --registry <dir> or use local path dependencies).";
        return false;
    }

    std::vector<RegistryPackageMeta> candidates;
    if (!registryListVersions(dep.name, regOpts, candidates, outError)) return false;
    for (const auto& cand : candidates) {
        if (!satisfiesAll(cand.version)) continue;
        LockedPackage lp;
        lp.name = cand.name;
        lp.version = cand.version;
        lp.source = "registry:" + effectiveReg;
        lp.integrity = cand.integrity;
        lp.isDev = dep.isDev;
        for (const auto& [k, _] : cand.dependencies) lp.dependencies.push_back(k);

        state.chosen[dep.name] = lp;
        state.visiting.insert(dep.name);
        bool subOk = true;
        std::string subErr;
        for (const auto& [childName, childConstraint] : cand.dependencies) {
            DependencySpec childSpec{childName, childConstraint, "", dep.isDev};
            if (!resolveOne(childSpec, baseDir, opts, effectiveReg, state, subErr)) {
                subOk = false;
                break;
            }
        }
        state.visiting.erase(dep.name);
        if (subOk) return true;
        // Backtrack on conflict
        state.chosen.erase(dep.name);
        outError = subErr;
    }

    if (outError.empty()) {
        outError = "No version of '" + dep.name + "' satisfies '" + dep.versionConstraint + "'.";
    }
    return false;
}

} // namespace

bool resolveDependencies(const PackageManifest& manifest,
                         const PackageOptions& opts,
                         Lockfile& outLock,
                         std::string& outError) {
    ResolvedState state;
    std::string effectiveReg = !opts.registryDir.empty() ? opts.registryDir : manifest.registry;
    fs::path baseDir(opts.projectDir);

    for (const auto& [_, dep] : manifest.dependencies) {
        if (!resolveOne(dep, baseDir, opts, effectiveReg, state, outError)) return false;
    }
    if (opts.includeDev) {
        for (const auto& [_, dep] : manifest.devDependencies) {
            if (!resolveOne(dep, baseDir, opts, effectiveReg, state, outError)) return false;
        }
    }

    outLock = Lockfile{};
    outLock.packages = std::move(state.chosen);
    return true;
}

bool installPackages(const PackageOptions& opts,
                     Lockfile& outLock,
                     std::string& outSummary,
                     std::string& outError) {
    fs::path proj(opts.projectDir);
    PackageManifest manifest;
    if (!loadManifestFile((proj / "muz.toml").generic_string(), manifest, outError)) return false;
    std::string effectiveReg = !opts.registryDir.empty() ? opts.registryDir : manifest.registry;

    if (!resolveDependencies(manifest, opts, outLock, outError)) return false;

    fs::path modulesDir(computeInstalledModulesDir(opts.projectDir));
    std::error_code ec;
    fs::create_directories(modulesDir, ec);
    fs::path cacheRoot(resolveCacheDir(opts));

    std::size_t installedCount = 0;
    for (const auto& [name, lp] : outLock.packages) {
        fs::path dst = modulesDir / name;
        if (lp.source.rfind("path:", 0) == 0) {
            fs::path src = lp.source.substr(5);
            if (!copyDirectorySafe(src, dst, outError)) return false;
        } else if (lp.source.rfind("cache:", 0) == 0) {
            fs::path src = lp.source.substr(6);
            if (!copyDirectorySafe(src, dst, outError)) return false;
        } else if (lp.source.rfind("registry:", 0) == 0) {
            std::string reg = lp.source.substr(9);
            if (reg.empty()) reg = effectiveReg;
            PackageOptions regOpts = opts;
            regOpts.registryDir = reg;
            fs::path cachePkgDir = cacheRoot / name / lp.version;
            if (fs::is_directory(cachePkgDir, ec)) {
                if (!copyDirectorySafe(cachePkgDir, dst, outError)) return false;
            } else {
                RegistryPackageMeta meta;
                if (!registryGetPackageMeta(name, lp.version, regOpts, meta, outError)) return false;
                fs::path archivePath = fs::path(reg) / "packages" / name / meta.archiveFile;
                std::string archive;
                if (!readAllText(archivePath, archive, outError)) return false;
                if (!unpackPackageArchive(archive, cachePkgDir.generic_string(), lp.integrity, outError, opts)) {
                    return false;
                }
                if (!copyDirectorySafe(cachePkgDir, dst, outError)) return false;
            }
        }
        ++installedCount;
    }

    if (!saveLockfile((proj / "muz.lock").generic_string(), outLock, outError)) return false;
    std::ostringstream oss;
    oss << "Installed " << installedCount << " package(s) into " << modulesDir.generic_string() << ".";
    outSummary = oss.str();
    return true;
}

bool addDependency(const std::string& name,
                   const std::string& constraintOrPath,
                   bool isPath,
                   bool isDev,
                   const PackageOptions& opts,
                   std::string& outError) {
    if (!isValidPackageName(name)) {
        outError = "Invalid package name '" + name + "'.";
        return false;
    }
    fs::path manifestPath = fs::path(opts.projectDir) / "muz.toml";
    PackageManifest manifest;
    if (!loadManifestFile(manifestPath.generic_string(), manifest, outError)) return false;
    DependencySpec spec;
    spec.name = name;
    spec.isDev = isDev;
    if (isPath) {
        spec.path = constraintOrPath;
    } else {
        VersionConstraint vc;
        if (!VersionConstraint::parse(constraintOrPath, vc, outError)) return false;
        spec.versionConstraint = constraintOrPath;
    }
    if (isDev) manifest.devDependencies[name] = spec;
    else manifest.dependencies[name] = spec;
    if (!saveManifestFile(manifestPath.generic_string(), manifest, outError)) return false;
    Lockfile lock;
    std::string summary;
    return installPackages(opts, lock, summary, outError);
}

bool removeDependency(const std::string& name,
                      const PackageOptions& opts,
                      std::string& outError) {
    fs::path manifestPath = fs::path(opts.projectDir) / "muz.toml";
    PackageManifest manifest;
    if (!loadManifestFile(manifestPath.generic_string(), manifest, outError)) return false;
    std::size_t removed = manifest.dependencies.erase(name) + manifest.devDependencies.erase(name);
    if (removed == 0) {
        outError = "Dependency '" + name + "' is not listed in muz.toml.";
        return false;
    }
    if (!saveManifestFile(manifestPath.generic_string(), manifest, outError)) return false;
    std::error_code ec;
    fs::remove_all(fs::path(computeInstalledModulesDir(opts.projectDir)) / name, ec);
    Lockfile lock;
    std::string summary;
    return installPackages(opts, lock, summary, outError);
}

bool updateDependencies(const PackageOptions& opts,
                        Lockfile& outLock,
                        std::string& outError) {
    std::string summary;
    return installPackages(opts, outLock, summary, outError);
}

bool scaffoldProject(const std::string& targetDir,
                     const std::string& projectName,
                     const std::string& templateKind,
                     bool overwriteManifest,
                     std::string& outError) {
    if (!isValidPackageName(projectName)) {
        outError = "Invalid project name '" + projectName + "' (use lowercase [a-z][a-z0-9_-]*).";
        return false;
    }
    fs::path root(targetDir);
    std::error_code ec;
    fs::create_directories(root, ec);
    if (ec) {
        outError = "Failed to create project directory: " + ec.message();
        return false;
    }

    fs::path manifestPath = root / "muz.toml";
    if (!overwriteManifest && fs::exists(manifestPath, ec)) {
        outError = "Manifest already exists at '" + manifestPath.generic_string() + "'.";
        return false;
    }

    PackageManifest m;
    m.name = projectName;
    m.version = "0.1.0";
    m.description = "A MUZ " + templateKind + " project";
    m.license = "MIT";
    m.kind = (templateKind == "lib") ? "lib" : "app";
    m.entry = (templateKind == "lib") ? "src/index.muz" : "src/main.muz";
    if (!saveManifestFile(manifestPath.generic_string(), m, outError)) return false;

    if (!writeAllText(root / ".gitignore", "muz_modules/\nbuild/\n*.muzpkg\n", outError)) return false;
    if (!writeAllText(root / "README.md",
                      "# " + projectName + "\n\nCreated with `muz new --template " + templateKind + "`.\n\n"
                      "```bash\nmuz run " + m.entry + "\nmuz test\nmuz fmt --check .\nmuz lint .\n```\n",
                      outError)) {
        return false;
    }

    if (templateKind == "lib") {
        if (!writeAllText(root / "src/index.muz",
                          "/// Public library entry point for " + projectName + ".\n"
                          "/// @param name Recipient name\n"
                          "/// @return Greeting message\n"
                          "export fn greet(name: string) -> string {\n"
                          "    return \"Hello, \" + name + \"!\"\n"
                          "}\n",
                          outError)) return false;
    } else if (templateKind == "multi") {
        if (!writeAllText(root / "src/math_helpers.muz",
                          "/// Adds two integers.\n"
                          "export fn add(a: int, b: int) -> int {\n"
                          "    return a + b\n"
                          "}\n",
                          outError)) return false;
        if (!writeAllText(root / "src/main.muz",
                          "import { add } from \"./math_helpers\"\n\n"
                          "/// Program entry point.\n"
                          "fn main() -> void {\n"
                          "    say(\"2 + 3 = \" + to_str(add(2, 3)))\n"
                          "}\n\nmain()\n",
                          outError)) return false;
    } else {
        if (!writeAllText(root / "src/main.muz",
                          "/// Application entry point for " + projectName + ".\n"
                          "fn greet(name: string) -> string {\n"
                          "    return \"Hello from " + projectName + ", \" + name + \"!\"\n"
                          "}\n\n"
                          "say(greet(\"MUZ\"))\n",
                          outError)) return false;
    }

    if (templateKind == "test" || templateKind == "multi" || templateKind == "app" ||
        templateKind == "lib" || templateKind == "bin") {
        std::string testSrc;
        if (templateKind == "lib") {
            testSrc = "import { suite, test, assert_eq } from \"std/test\"\n"
                      "import { greet } from \"../src/index\"\n\n"
                      "suite(\"" + projectName + "\", fn() {\n"
                      "    test(\"greets caller\", fn() {\n"
                      "        assert_eq(greet(\"MUZ\"), \"Hello, MUZ!\")\n"
                      "    })\n"
                      "})\n";
        } else {
            testSrc = "import { suite, test, assert_eq, assert_true } from \"std/test\"\n\n"
                      "suite(\"" + projectName + "\", fn() {\n"
                      "    test(\"basic arithmetic\", fn() {\n"
                      "        assert_eq(2 + 2, 4)\n"
                      "        assert_true(true)\n"
                      "    })\n"
                      "})\n";
        }
        if (!writeAllText(root / "tests/basic_test.muz", testSrc, outError)) return false;
    }

    if (templateKind == "docs" || templateKind == "lib" || templateKind == "multi") {
        if (!writeAllText(root / "docs/OVERVIEW.md",
                          "# " + projectName + " Overview\n\nGenerated documentation template.\n",
                          outError)) return false;
        if (!writeAllText(root / "examples/demo.muz",
                          "say(\"" + projectName + " example running on MUZ " + std::string(MUZ_VERSION) + "\")\n",
                          outError)) return false;
    }
    return true;
}

std::string defaultCacheDir() {
    if (const char* muzHome = std::getenv("MUZ_HOME"); muzHome && *muzHome) {
        return (fs::path(muzHome) / "cache").generic_string();
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return (fs::path(home) / ".muz" / "cache").generic_string();
    }
#if defined(_WIN32)
    if (const char* localApp = std::getenv("LOCALAPPDATA"); localApp && *localApp) {
        return (fs::path(localApp) / "muz" / "cache").generic_string();
    }
    if (const char* profile = std::getenv("USERPROFILE"); profile && *profile) {
        return (fs::path(profile) / ".muz" / "cache").generic_string();
    }
#endif
    return (fs::temp_directory_path() / "muz_cache").generic_string();
}

std::string computeInstalledModulesDir(const std::string& projectDir) {
    return (fs::path(projectDir) / "muz_modules").generic_string();
}

} // namespace muz
