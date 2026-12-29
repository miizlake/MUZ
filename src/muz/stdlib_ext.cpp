#include "muz/stdlib.hpp"

#include "muz/compat.hpp"
#include "muz/ffi.hpp"
#include "muz/json.hpp"
#include "muz/utf8.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <random>
#include <regex>
#include <sstream>
#include <system_error>
#include <unordered_map>

namespace muz {

namespace {

namespace fs = std::filesystem;

constexpr double kPi = 3.14159265358979323846;
constexpr double kE = 2.71828182845904523536;
constexpr double kTau = 6.28318530717958647692;
constexpr double kSqrt2 = 1.41421356237309504880;

// ---------------------------------------------------------------------------
// Common helpers
// ---------------------------------------------------------------------------

bool requireString(const Value& v, const char* fnName, const char* paramName, NativeContext& ctx) {
    if (!v.isString()) {
        ctx.setError(std::string(fnName) + "(): " + paramName + " must be a string (got " +
                     v.typeName() + ").");
        return false;
    }
    return true;
}

bool requireNumber(const Value& v, const char* fnName, const char* paramName, double& out, NativeContext& ctx) {
    if (!v.isNumber()) {
        ctx.setError(std::string(fnName) + "(): " + paramName + " must be a number (got " +
                     v.typeName() + ").");
        return false;
    }
    out = v.asNumber();
    return true;
}

bool requireInt(const Value& v, const char* fnName, const char* paramName, std::int64_t& out, NativeContext& ctx) {
    if (!v.isInt()) {
        ctx.setError(std::string(fnName) + "(): " + paramName + " must be an int (got " +
                     v.typeName() + ").");
        return false;
    }
    out = v.asInt();
    return true;
}

bool requireArray(const Value& v, const char* fnName, const char* paramName, NativeContext& ctx) {
    if (!v.isArray() || !v.asArray()) {
        ctx.setError(std::string(fnName) + "(): " + paramName + " must be an array (got " +
                     v.typeName() + ").");
        return false;
    }
    return true;
}

bool requireDict(const Value& v, const char* fnName, const char* paramName, NativeContext& ctx) {
    if (!v.isDict() || !v.asDict()) {
        ctx.setError(std::string(fnName) + "(): " + paramName + " must be a dict (got " +
                     v.typeName() + ").");
        return false;
    }
    return true;
}

bool setDictString(const DictPtr& dict, const std::string& keyStr, Value val, NativeContext& ctx) {
    DictKey key;
    std::string err;
    Value keyVal = Value::makeString(keyStr);
    if (!DictKey::fromValue(keyVal, key, err)) {
        ctx.setError(std::move(err));
        return false;
    }
    if (!ctx.checkMemory(sizeof(Value) * 2 + keyStr.size() * 2 + 64)) {
        return false;
    }
    dict->set(key, std::move(keyVal), std::move(val));
    return true;
}

const RuntimePolicy& getPolicy(NativeContext& ctx) {
    static const RuntimePolicy kDefaultPolicy;
    return ctx.runtime ? ctx.runtime->policy : kDefaultPolicy;
}

// ---------------------------------------------------------------------------
// Path sandboxing for std/fs and std/env.chdir
// ---------------------------------------------------------------------------

bool isSubPath(const fs::path& candidate, const fs::path& root) {
    auto cIt = candidate.begin();
    auto rIt = root.begin();
    for (; rIt != root.end(); ++rIt, ++cIt) {
        if (cIt == candidate.end() || *cIt != *rIt) {
            return false;
        }
    }
    return true;
}

bool resolveSandboxedPath(const std::string& rawPath,
                          const RuntimePolicy& policy,
                          fs::path& outResolved,
                          bool& outIsRoot,
                          std::string& outError) {
    outIsRoot = false;
    if (rawPath.empty()) {
        outError = "Path must not be empty.";
        return false;
    }
    if (rawPath.find('\0') != std::string::npos) {
        outError = "Path must not contain null bytes.";
        return false;
    }
    if (policy.fsRoots.empty()) {
        outError = "Filesystem access denied: no authorized root configured (use --fs-root <dir>).";
        return false;
    }

    std::error_code ec;
    std::vector<fs::path> canonicalRoots;
    for (const auto& r : policy.fsRoots) {
        fs::path cp = fs::canonical(fs::path(r), ec);
        if (!ec && fs::is_directory(cp, ec)) {
            canonicalRoots.push_back(std::move(cp));
        }
        ec.clear();
    }
    if (canonicalRoots.empty()) {
        outError = "Filesystem access denied: no valid authorized root directory exists.";
        return false;
    }

    fs::path inputPath(rawPath);
    if (inputPath.is_relative()) {
        // Resolve relative paths against the first authorized root for deterministic sandboxing
        inputPath = canonicalRoots.front() / inputPath;
    }

    // Resolve existing prefix via canonical() and append non-existent normalized tail
    // (prevents symlink escapes even when creating new files/directories).
    fs::path resolved;
    if (fs::exists(inputPath, ec)) {
        ec.clear();
        resolved = fs::canonical(inputPath, ec);
        if (ec) {
            outError = "Failed to resolve path '" + rawPath + "': " + ec.message();
            return false;
        }
    } else {
        ec.clear();
        fs::path probe = inputPath.lexically_normal();
        std::vector<fs::path> tail;
        while (!probe.empty() && !fs::exists(probe, ec)) {
            ec.clear();
            fs::path name = probe.filename();
            if (name == "..") {
                outError = "Invalid path traversal in '" + rawPath + "'.";
                return false;
            }
            if (!name.empty() && name != ".") {
                tail.push_back(name);
            }
            fs::path parent = probe.parent_path();
            if (parent == probe) break;
            probe = parent;
        }
        if (probe.empty() || !fs::exists(probe, ec)) {
            outError = "Path ancestor does not exist for '" + rawPath + "'.";
            return false;
        }
        ec.clear();
        resolved = fs::canonical(probe, ec);
        if (ec) {
            outError = "Failed to resolve path '" + rawPath + "': " + ec.message();
            return false;
        }
        for (auto it = tail.rbegin(); it != tail.rend(); ++it) {
            resolved /= *it;
        }
    }

    for (const auto& root : canonicalRoots) {
        if (isSubPath(resolved, root)) {
            outResolved = std::move(resolved);
            outIsRoot = (outResolved == root);
            return true;
        }
    }

    outError = "Path '" + rawPath + "' escapes authorized filesystem root.";
    return false;
}

// ---------------------------------------------------------------------------
// std/fs implementations
// ---------------------------------------------------------------------------

Value fsReadText(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.read_text", "path", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), policy, p, isRoot, err)) {
        ctx.setError("fs.read_text(): " + err);
        return Value::makeNull();
    }
    std::error_code ec;
    if (!fs::exists(p, ec) || fs::is_directory(p, ec)) {
        ctx.setError("fs.read_text(): File not found or is a directory: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    auto fileSize = fs::file_size(p, ec);
    if (ec) {
        ctx.setError("fs.read_text(): Could not stat file: " + ec.message());
        return Value::makeNull();
    }
    if (policy.maxFileBytes > 0 && fileSize > policy.maxFileBytes) {
        ctx.setError("fs.read_text(): File exceeds maximum allowed size (" +
                     std::to_string(policy.maxFileBytes) + " bytes).");
        return Value::makeNull();
    }
    if (!ctx.checkMemory(static_cast<std::size_t>(fileSize))) return Value::makeNull();

    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) {
        ctx.setError("fs.read_text(): Could not open file '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    std::string content;
    content.reserve(static_cast<std::size_t>(fileSize));
    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (ifs.bad()) {
        ctx.setError("fs.read_text(): Read error on '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    content = oss.str();
    if (!utf8IsValid(content)) {
        ctx.setError("fs.read_text(): File is not valid UTF-8: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    return Value::makeString(std::move(content));
}

Value fsWriteTextImpl(const std::vector<Value>& args, NativeContext& ctx, bool append, const char* fnName) {
    if (!requireString(args[0], fnName, "path", ctx)) return Value::makeNull();
    if (!requireString(args[1], fnName, "content", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    const std::string& content = args[1].asString();
    if (!utf8IsValid(content)) {
        ctx.setError(std::string(fnName) + "(): Content is not valid UTF-8.");
        return Value::makeNull();
    }
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), policy, p, isRoot, err)) {
        ctx.setError(std::string(fnName) + "(): " + err);
        return Value::makeNull();
    }
    if (isRoot) {
        ctx.setError(std::string(fnName) + "(): Cannot write to authorized root directory.");
        return Value::makeNull();
    }
    std::error_code ec;
    if (fs::is_directory(p, ec)) {
        ctx.setError(std::string(fnName) + "(): Target path is a directory: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    std::size_t existingSize = 0;
    if (append && fs::exists(p, ec)) {
        auto sz = fs::file_size(p, ec);
        if (!ec) existingSize = static_cast<std::size_t>(sz);
        ec.clear();
    }
    if (policy.maxFileBytes > 0 &&
        (content.size() > policy.maxFileBytes || existingSize > policy.maxFileBytes - content.size())) {
        ctx.setError(std::string(fnName) + "(): Resulting file exceeds maximum allowed size (" +
                     std::to_string(policy.maxFileBytes) + " bytes).");
        return Value::makeNull();
    }

    auto mode = std::ios::binary | std::ios::out | (append ? std::ios::app : std::ios::trunc);
    std::ofstream ofs(p, mode);
    if (!ofs) {
        ctx.setError(std::string(fnName) + "(): Could not open file for writing: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.flush();
    if (!ofs) {
        ctx.setError(std::string(fnName) + "(): Write failed for '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    return Value::makeInt(static_cast<std::int64_t>(content.size()));
}

Value fsWriteText(const std::vector<Value>& args, NativeContext& ctx) {
    return fsWriteTextImpl(args, ctx, false, "fs.write_text");
}

Value fsAppendText(const std::vector<Value>& args, NativeContext& ctx) {
    return fsWriteTextImpl(args, ctx, true, "fs.append_text");
}

Value fsReadBytes(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.read_bytes", "path", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), policy, p, isRoot, err)) {
        ctx.setError("fs.read_bytes(): " + err);
        return Value::makeNull();
    }
    std::error_code ec;
    if (!fs::exists(p, ec) || fs::is_directory(p, ec)) {
        ctx.setError("fs.read_bytes(): File not found or is a directory: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    auto fileSize = fs::file_size(p, ec);
    if (ec) {
        ctx.setError("fs.read_bytes(): Could not stat file: " + ec.message());
        return Value::makeNull();
    }
    if (policy.maxFileBytes > 0 && fileSize > policy.maxFileBytes) {
        ctx.setError("fs.read_bytes(): File exceeds maximum allowed size (" +
                     std::to_string(policy.maxFileBytes) + " bytes).");
        return Value::makeNull();
    }
    std::size_t nBytes = static_cast<std::size_t>(fileSize);
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) {
        ctx.setError("fs.read_bytes(): Could not open file '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    std::string raw(nBytes, '\0');
    if (nBytes > 0) {
        ifs.read(raw.data(), static_cast<std::streamsize>(nBytes));
        if (ifs.bad()) {
            ctx.setError("fs.read_bytes(): Read error on '" + args[0].asString() + "'.");
            return Value::makeNull();
        }
        raw.resize(static_cast<std::size_t>(ifs.gcount()));
    }
    ArrayPtr arr = ctx.makeArray(raw.size());
    if (!arr) return Value::makeNull();
    for (unsigned char b : raw) {
        arr->push_back(Value::makeInt(static_cast<std::int64_t>(b)));
    }
    return Value::makeArray(std::move(arr));
}

Value fsWriteBytes(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.write_bytes", "path", ctx)) return Value::makeNull();
    if (!requireArray(args[1], "fs.write_bytes", "bytes", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    const auto& arr = *args[1].asArray();
    if (policy.maxFileBytes > 0 && arr.size() > policy.maxFileBytes) {
        ctx.setError("fs.write_bytes(): Byte array exceeds maximum allowed size (" +
                     std::to_string(policy.maxFileBytes) + " bytes).");
        return Value::makeNull();
    }
    std::string raw;
    raw.reserve(arr.size());
    for (std::size_t i = 0; i < arr.size(); ++i) {
        if (!arr[i].isInt() || arr[i].asInt() < 0 || arr[i].asInt() > 255) {
            ctx.setError("fs.write_bytes(): Byte at index " + std::to_string(i) +
                         " must be an integer in range 0..255.");
            return Value::makeNull();
        }
        raw.push_back(static_cast<char>(static_cast<unsigned char>(arr[i].asInt())));
    }
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), policy, p, isRoot, err)) {
        ctx.setError("fs.write_bytes(): " + err);
        return Value::makeNull();
    }
    if (isRoot) {
        ctx.setError("fs.write_bytes(): Cannot write to authorized root directory.");
        return Value::makeNull();
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::out | std::ios::trunc);
    if (!ofs) {
        ctx.setError("fs.write_bytes(): Could not open file for writing: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    if (!raw.empty()) {
        ofs.write(raw.data(), static_cast<std::streamsize>(raw.size()));
    }
    ofs.flush();
    if (!ofs) {
        ctx.setError("fs.write_bytes(): Write failed for '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    return Value::makeInt(static_cast<std::int64_t>(raw.size()));
}

Value fsExists(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.exists", "path", ctx)) return Value::makeNull();
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), getPolicy(ctx), p, isRoot, err)) {
        ctx.setError("fs.exists(): " + err);
        return Value::makeNull();
    }
    std::error_code ec;
    return Value::makeBool(fs::exists(p, ec) && !ec);
}

Value fsRemove(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.remove", "path", ctx)) return Value::makeNull();
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), getPolicy(ctx), p, isRoot, err)) {
        ctx.setError("fs.remove(): " + err);
        return Value::makeNull();
    }
    if (isRoot) {
        ctx.setError("fs.remove(): Cannot delete an authorized root directory.");
        return Value::makeNull();
    }
    std::error_code ec;
    if (!fs::exists(p, ec)) {
        ctx.setError("fs.remove(): File does not exist: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    if (fs::is_directory(p, ec)) {
        ctx.setError("fs.remove(): Path is a directory (use fs.rmdir): '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    bool removed = fs::remove(p, ec);
    if (ec) {
        ctx.setError("fs.remove(): " + ec.message());
        return Value::makeNull();
    }
    return Value::makeBool(removed);
}

Value fsCopy(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.copy", "src", ctx)) return Value::makeNull();
    if (!requireString(args[1], "fs.copy", "dst", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    fs::path src, dst;
    bool srcRoot = false, dstRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), policy, src, srcRoot, err)) {
        ctx.setError("fs.copy(): " + err);
        return Value::makeNull();
    }
    if (!resolveSandboxedPath(args[1].asString(), policy, dst, dstRoot, err)) {
        ctx.setError("fs.copy(): " + err);
        return Value::makeNull();
    }
    if (dstRoot) {
        ctx.setError("fs.copy(): Cannot overwrite authorized root directory.");
        return Value::makeNull();
    }
    std::error_code ec;
    if (!fs::exists(src, ec) || fs::is_directory(src, ec)) {
        ctx.setError("fs.copy(): Source file does not exist or is a directory: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    auto sz = fs::file_size(src, ec);
    if (!ec && policy.maxFileBytes > 0 && sz > policy.maxFileBytes) {
        ctx.setError("fs.copy(): Source file exceeds maximum allowed size.");
        return Value::makeNull();
    }
    ec.clear();
    fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        ctx.setError("fs.copy(): " + ec.message());
        return Value::makeNull();
    }
    return Value::makeBool(true);
}

Value fsMove(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.move", "src", ctx)) return Value::makeNull();
    if (!requireString(args[1], "fs.move", "dst", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    fs::path src, dst;
    bool srcRoot = false, dstRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), policy, src, srcRoot, err)) {
        ctx.setError("fs.move(): " + err);
        return Value::makeNull();
    }
    if (!resolveSandboxedPath(args[1].asString(), policy, dst, dstRoot, err)) {
        ctx.setError("fs.move(): " + err);
        return Value::makeNull();
    }
    if (srcRoot || dstRoot) {
        ctx.setError("fs.move(): Cannot move or overwrite an authorized root directory.");
        return Value::makeNull();
    }
    std::error_code ec;
    if (!fs::exists(src, ec)) {
        ctx.setError("fs.move(): Source path does not exist: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    fs::rename(src, dst, ec);
    if (ec) {
        ctx.setError("fs.move(): " + ec.message());
        return Value::makeNull();
    }
    return Value::makeBool(true);
}

Value fsInfo(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.info", "path", ctx)) return Value::makeNull();
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), getPolicy(ctx), p, isRoot, err)) {
        ctx.setError("fs.info(): " + err);
        return Value::makeNull();
    }
    DictPtr dict = ctx.makeDict();
    if (!dict) return Value::makeNull();
    std::error_code ec;
    bool exists = fs::exists(p, ec) && !ec;
    ec.clear();
    bool isFile = exists && fs::is_regular_file(p, ec);
    ec.clear();
    bool isDir = exists && fs::is_directory(p, ec);
    ec.clear();
    std::int64_t size = 0;
    if (isFile) {
        auto sz = fs::file_size(p, ec);
        if (!ec && sz <= static_cast<std::uintmax_t>(std::numeric_limits<std::int64_t>::max())) {
            size = static_cast<std::int64_t>(sz);
        }
    }
    if (!setDictString(dict, "exists", Value::makeBool(exists), ctx) ||
        !setDictString(dict, "is_file", Value::makeBool(isFile), ctx) ||
        !setDictString(dict, "is_dir", Value::makeBool(isDir), ctx) ||
        !setDictString(dict, "size", Value::makeInt(size), ctx) ||
        !setDictString(dict, "name", Value::makeString(p.filename().string()), ctx) ||
        !setDictString(dict, "path", Value::makeString(p.string()), ctx)) {
        return Value::makeNull();
    }
    return Value::makeDict(std::move(dict));
}

Value fsMkdir(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.mkdir", "path", ctx)) return Value::makeNull();
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), getPolicy(ctx), p, isRoot, err)) {
        ctx.setError("fs.mkdir(): " + err);
        return Value::makeNull();
    }
    std::error_code ec;
    if (fs::exists(p, ec)) {
        if (fs::is_directory(p, ec)) {
            return Value::makeBool(false);
        }
        ctx.setError("fs.mkdir(): Path exists and is not a directory: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    bool created = fs::create_directories(p, ec);
    if (ec) {
        ctx.setError("fs.mkdir(): " + ec.message());
        return Value::makeNull();
    }
    return Value::makeBool(created);
}

Value fsListDir(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.list_dir", "path", ctx)) return Value::makeNull();
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), getPolicy(ctx), p, isRoot, err)) {
        ctx.setError("fs.list_dir(): " + err);
        return Value::makeNull();
    }
    std::error_code ec;
    if (!fs::exists(p, ec) || !fs::is_directory(p, ec)) {
        ctx.setError("fs.list_dir(): Directory not found: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(p, ec)) {
        if (ec) break;
        names.push_back(entry.path().filename().string());
    }
    if (ec) {
        ctx.setError("fs.list_dir(): " + ec.message());
        return Value::makeNull();
    }
    std::sort(names.begin(), names.end());
    ArrayPtr arr = ctx.makeArray(names.size());
    if (!arr) return Value::makeNull();
    for (auto& name : names) {
        if (!ctx.checkMemory(name.size())) return Value::makeNull();
        arr->push_back(Value::makeString(std::move(name)));
    }
    return Value::makeArray(std::move(arr));
}

Value fsRmdir(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.rmdir", "path", ctx)) return Value::makeNull();
    bool recursive = false;
    if (args.size() >= 2) {
        if (!args[1].isBool()) {
            ctx.setError("fs.rmdir(): recursive flag must be a bool.");
            return Value::makeNull();
        }
        recursive = args[1].asBool();
    }
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), getPolicy(ctx), p, isRoot, err)) {
        ctx.setError("fs.rmdir(): " + err);
        return Value::makeNull();
    }
    if (isRoot) {
        ctx.setError("fs.rmdir(): Cannot remove an authorized root directory.");
        return Value::makeNull();
    }
    std::error_code ec;
    if (!fs::exists(p, ec) || !fs::is_directory(p, ec)) {
        ctx.setError("fs.rmdir(): Directory not found: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    if (recursive) {
        fs::remove_all(p, ec);
    } else {
        fs::remove(p, ec);
    }
    if (ec) {
        ctx.setError("fs.rmdir(): " + ec.message());
        return Value::makeNull();
    }
    return Value::makeBool(true);
}

Value fsResolve(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "fs.resolve", "path", ctx)) return Value::makeNull();
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), getPolicy(ctx), p, isRoot, err)) {
        ctx.setError("fs.resolve(): " + err);
        return Value::makeNull();
    }
    return Value::makeString(p.string());
}

// ---------------------------------------------------------------------------
// std/json implementations
// ---------------------------------------------------------------------------

Value jsonParseBuiltin(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "json.parse", "text", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    JsonLimits limits{policy.maxJsonDepth, policy.maxJsonBytes};
    JsonAllocators alloc{
        [&ctx](std::size_t n) { return ctx.makeArray(n); },
        [&ctx]() { return ctx.makeDict(); },
        [&ctx](std::size_t b) { return ctx.checkMemory(b); }
    };
    Value out;
    std::string err;
    if (!parseJson(args[0].asString(), out, err, limits, alloc)) {
        ctx.setError("json.parse(): " + err);
        return Value::makeNull();
    }
    return out;
}

Value jsonStringifyBuiltin(const std::vector<Value>& args, NativeContext& ctx) {
    bool pretty = false;
    int indent = 2;
    if (args.size() >= 2) {
        if (!args[1].isBool()) {
            ctx.setError("json.stringify(): pretty flag must be a bool.");
            return Value::makeNull();
        }
        pretty = args[1].asBool();
    }
    if (args.size() >= 3) {
        std::int64_t ind = 2;
        if (!requireInt(args[2], "json.stringify", "indent", ind, ctx)) return Value::makeNull();
        if (ind < 0 || ind > 8) {
            ctx.setError("json.stringify(): indent must be between 0 and 8.");
            return Value::makeNull();
        }
        indent = static_cast<int>(ind);
    }
    const auto& policy = getPolicy(ctx);
    JsonLimits limits{policy.maxJsonDepth, policy.maxJsonBytes};
    std::string out;
    std::string err;
    if (!stringifyJson(args[0], out, err, pretty, indent, limits)) {
        ctx.setError("json.stringify(): " + err);
        return Value::makeNull();
    }
    if (!ctx.checkMemory(out.size())) return Value::makeNull();
    return Value::makeString(std::move(out));
}

Value jsonIsValidBuiltin(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "json.is_valid", "text", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    JsonLimits limits{policy.maxJsonDepth, policy.maxJsonBytes};
    Value dummy;
    std::string err;
    return Value::makeBool(parseJson(args[0].asString(), dummy, err, limits));
}

// ---------------------------------------------------------------------------
// std/env implementations
// ---------------------------------------------------------------------------

Value envGet(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "env.get", "name", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    if (!policy.allowEnv) {
        ctx.setError("env.get(): Environment variable access is disabled by policy.");
        return Value::makeNull();
    }
    const std::string& key = args[0].asString();
    auto ov = policy.envOverrides.find(key);
    if (ov != policy.envOverrides.end()) {
        if (!ctx.checkMemory(ov->second.size())) return Value::makeNull();
        return Value::makeString(ov->second);
    }
    if (!policy.allowedEnvKeys.empty()) {
        bool allowed = false;
        for (const auto& k : policy.allowedEnvKeys) {
            if (k == key) {
                allowed = true;
                break;
            }
        }
        if (!allowed) {
            ctx.setError("env.get(): Environment variable '" + key + "' is not authorized by active environment policy.");
            return Value::makeNull();
        }
    }
    const char* val = std::getenv(key.c_str());
    if (!val) {
        return args.size() >= 2 ? args[1] : Value::makeNull();
    }
    std::string s(val);
    if (!ctx.checkMemory(s.size())) return Value::makeNull();
    return Value::makeString(std::move(s));
}

Value envHas(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "env.has", "name", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    if (!policy.allowEnv) {
        ctx.setError("env.has(): Environment variable access is disabled by policy.");
        return Value::makeNull();
    }
    const std::string& key = args[0].asString();
    if (policy.envOverrides.find(key) != policy.envOverrides.end()) {
        return Value::makeBool(true);
    }
    if (!policy.allowedEnvKeys.empty()) {
        bool allowed = false;
        for (const auto& k : policy.allowedEnvKeys) {
            if (k == key) {
                allowed = true;
                break;
            }
        }
        if (!allowed) {
            return Value::makeBool(false);
        }
    }
    return Value::makeBool(std::getenv(key.c_str()) != nullptr);
}

Value envArgs(const std::vector<Value>&, NativeContext& ctx) {
    const auto& policy = getPolicy(ctx);
    ArrayPtr arr = ctx.makeArray(policy.scriptArgs.size());
    if (!arr) return Value::makeNull();
    for (const auto& a : policy.scriptArgs) {
        if (!ctx.checkMemory(a.size())) return Value::makeNull();
        arr->push_back(Value::makeString(a));
    }
    return Value::makeArray(std::move(arr));
}

Value envExe(const std::vector<Value>&, NativeContext& ctx) {
    return Value::makeString(getPolicy(ctx).executableName);
}

Value envCwd(const std::vector<Value>&, NativeContext& ctx) {
    std::error_code ec;
    fs::path p = fs::current_path(ec);
    if (ec) {
        ctx.setError("env.cwd(): " + ec.message());
        return Value::makeNull();
    }
    return Value::makeString(p.string());
}

Value envChdir(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "env.chdir", "path", ctx)) return Value::makeNull();
    const auto& policy = getPolicy(ctx);
    if (!policy.allowChdir) {
        ctx.setError("env.chdir(): Changing working directory is disabled by policy (use --allow-chdir).");
        return Value::makeNull();
    }
    fs::path p;
    bool isRoot = false;
    std::string err;
    if (!resolveSandboxedPath(args[0].asString(), policy, p, isRoot, err)) {
        ctx.setError("env.chdir(): " + err);
        return Value::makeNull();
    }
    std::error_code ec;
    if (!fs::is_directory(p, ec)) {
        ctx.setError("env.chdir(): Target is not a directory: '" + args[0].asString() + "'.");
        return Value::makeNull();
    }
    fs::current_path(p, ec);
    if (ec) {
        ctx.setError("env.chdir(): " + ec.message());
        return Value::makeNull();
    }
    return Value::makeBool(true);
}

Value envPlatform(const std::vector<Value>&, NativeContext& ctx) {
    DictPtr dict = ctx.makeDict();
    if (!dict) return Value::makeNull();
    const char* osName =
#if defined(__ANDROID__)
        "android";
#elif defined(_WIN32)
        "windows";
#elif defined(__APPLE__)
        "macos";
#elif defined(__wasi__)
        "wasi";
#elif defined(__EMSCRIPTEN__)
        "wasm";
#elif defined(__linux__)
        "linux";
#else
        "unknown";
#endif
    const char* archName =
#if defined(__wasm32__) || defined(__EMSCRIPTEN__) || defined(__wasi__)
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
    if (!setDictString(dict, "os", Value::makeString(osName), ctx) ||
        !setDictString(dict, "arch", Value::makeString(archName), ctx) ||
        !setDictString(dict, "pointer_bits", Value::makeInt(static_cast<std::int64_t>(sizeof(void*) * 8)), ctx)) {
        return Value::makeNull();
    }
    return Value::makeDict(std::move(dict));
}

Value envExit(const std::vector<Value>& args, NativeContext& ctx) {
    std::int64_t code = 0;
    if (!args.empty()) {
        if (!requireInt(args[0], "env.exit", "code", code, ctx)) return Value::makeNull();
        if (code < 0 || code > 255) {
            ctx.setError("env.exit(): Exit code must be between 0 and 255.");
            return Value::makeNull();
        }
    }
    ctx.requestExit(static_cast<int>(code));
    return Value::makeNull();
}

// ---------------------------------------------------------------------------
// std/math implementations
// ---------------------------------------------------------------------------

NativeFn makeMathUnary(const char* name, double (*fn)(double)) {
    std::string fnName = name;
    return [fnName, fn](const std::vector<Value>& args, NativeContext& ctx) -> Value {
        double x = 0.0;
        if (!requireNumber(args[0], fnName.c_str(), "x", x, ctx)) return Value::makeNull();
        return Value::makeFloat(fn(x));
    };
}

Value mathLog(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0;
    if (!requireNumber(args[0], "math.log", "x", x, ctx)) return Value::makeNull();
    if (x <= 0.0) {
        ctx.setError("math.log(): Argument must be positive.");
        return Value::makeNull();
    }
    if (args.size() >= 2) {
        double base = 0.0;
        if (!requireNumber(args[1], "math.log", "base", base, ctx)) return Value::makeNull();
        if (base <= 0.0 || base == 1.0) {
            ctx.setError("math.log(): Base must be positive and not equal to 1.");
            return Value::makeNull();
        }
        return Value::makeFloat(std::log(x) / std::log(base));
    }
    return Value::makeFloat(std::log(x));
}

Value mathLog2(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0;
    if (!requireNumber(args[0], "math.log2", "x", x, ctx)) return Value::makeNull();
    if (x <= 0.0) {
        ctx.setError("math.log2(): Argument must be positive.");
        return Value::makeNull();
    }
    return Value::makeFloat(std::log2(x));
}

Value mathLog10(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0;
    if (!requireNumber(args[0], "math.log10", "x", x, ctx)) return Value::makeNull();
    if (x <= 0.0) {
        ctx.setError("math.log10(): Argument must be positive.");
        return Value::makeNull();
    }
    return Value::makeFloat(std::log10(x));
}

Value mathAtan2(const std::vector<Value>& args, NativeContext& ctx) {
    double y = 0.0, x = 0.0;
    if (!requireNumber(args[0], "math.atan2", "y", y, ctx)) return Value::makeNull();
    if (!requireNumber(args[1], "math.atan2", "x", x, ctx)) return Value::makeNull();
    return Value::makeFloat(std::atan2(y, x));
}

Value mathHypot(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0, y = 0.0;
    if (!requireNumber(args[0], "math.hypot", "x", x, ctx)) return Value::makeNull();
    if (!requireNumber(args[1], "math.hypot", "y", y, ctx)) return Value::makeNull();
    return Value::makeFloat(std::hypot(x, y));
}

Value mathClamp(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0, lo = 0.0, hi = 0.0;
    if (!requireNumber(args[0], "math.clamp", "x", x, ctx)) return Value::makeNull();
    if (!requireNumber(args[1], "math.clamp", "min", lo, ctx)) return Value::makeNull();
    if (!requireNumber(args[2], "math.clamp", "max", hi, ctx)) return Value::makeNull();
    if (lo > hi) {
        ctx.setError("math.clamp(): min must be <= max.");
        return Value::makeNull();
    }
    if (x < lo) return args[1];
    if (x > hi) return args[2];
    return args[0];
}

Value mathIsNan(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0;
    if (!requireNumber(args[0], "math.is_nan", "x", x, ctx)) return Value::makeNull();
    return Value::makeBool(std::isnan(x));
}

Value mathIsInf(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0;
    if (!requireNumber(args[0], "math.is_inf", "x", x, ctx)) return Value::makeNull();
    return Value::makeBool(std::isinf(x));
}

Value mathIsFinite(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0;
    if (!requireNumber(args[0], "math.is_finite", "x", x, ctx)) return Value::makeNull();
    return Value::makeBool(std::isfinite(x));
}

Value mathAsin(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0;
    if (!requireNumber(args[0], "math.asin", "x", x, ctx)) return Value::makeNull();
    if (x < -1.0 || x > 1.0) {
        ctx.setError("math.asin(): Argument must be in [-1, 1].");
        return Value::makeNull();
    }
    return Value::makeFloat(std::asin(x));
}

Value mathAcos(const std::vector<Value>& args, NativeContext& ctx) {
    double x = 0.0;
    if (!requireNumber(args[0], "math.acos", "x", x, ctx)) return Value::makeNull();
    if (x < -1.0 || x > 1.0) {
        ctx.setError("math.acos(): Argument must be in [-1, 1].");
        return Value::makeNull();
    }
    return Value::makeFloat(std::acos(x));
}

// ---------------------------------------------------------------------------
// Deep copy helper (cycle-safe, memory-checked)
// ---------------------------------------------------------------------------

Value deepCopyImpl(const Value& val,
                   std::unordered_map<const void*, Value>& seen,
                   NativeContext& ctx,
                   std::size_t depth) {
    if (depth > 256) {
        ctx.setError("deep_copy(): Maximum nesting depth exceeded (limit: 256).");
        return Value::makeNull();
    }
    if (val.isArray() && val.asArray()) {
        const void* ptr = val.asArray().get();
        auto it = seen.find(ptr);
        if (it != seen.end()) return it->second;
        ArrayPtr copy = ctx.makeArray(val.asArray()->size());
        if (!copy) return Value::makeNull();
        Value copyVal = Value::makeArray(copy);
        seen.emplace(ptr, copyVal);
        for (const auto& elem : *val.asArray()) {
            Value elemCopy = deepCopyImpl(elem, seen, ctx, depth + 1);
            if (ctx.hasError()) return Value::makeNull();
            copy->push_back(std::move(elemCopy));
        }
        return copyVal;
    }
    if (val.isDict() && val.asDict()) {
        const void* ptr = val.asDict().get();
        auto it = seen.find(ptr);
        if (it != seen.end()) return it->second;
        DictPtr copy = ctx.makeDict();
        if (!copy) return Value::makeNull();
        Value copyVal = Value::makeDict(copy);
        seen.emplace(ptr, copyVal);
        for (const auto& entry : val.asDict()->entries) {
            Value vCopy = deepCopyImpl(entry.second, seen, ctx, depth + 1);
            if (ctx.hasError()) return Value::makeNull();
            DictKey key;
            std::string err;
            if (!DictKey::fromValue(entry.first, key, err)) {
                ctx.setError(std::move(err));
                return Value::makeNull();
            }
            if (!ctx.checkMemory(sizeof(Value) * 2 + 64)) return Value::makeNull();
            copy->set(key, entry.first, std::move(vCopy));
        }
        return copyVal;
    }
    return val;
}

Value dataDeepCopy(const std::vector<Value>& args, NativeContext& ctx) {
    std::unordered_map<const void*, Value> seen;
    return deepCopyImpl(args[0], seen, ctx, 0);
}

Value dataInspect(const std::vector<Value>& args, NativeContext&) {
    return Value::makeString(args[0].inspect());
}

Value dataMerge(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireDict(args[0], "data.merge", "a", ctx)) return Value::makeNull();
    if (!requireDict(args[1], "data.merge", "b", ctx)) return Value::makeNull();
    DictPtr out = ctx.makeDict();
    if (!out) return Value::makeNull();
    auto insertAll = [&](const DictPtr& src) -> bool {
        for (const auto& entry : src->entries) {
            DictKey key;
            std::string err;
            if (!DictKey::fromValue(entry.first, key, err)) {
                ctx.setError(std::move(err));
                return false;
            }
            std::size_t kBytes = entry.first.isString() ? entry.first.asString().size() : 0;
            if (!ctx.checkMemory(sizeof(Value) * 2 + kBytes * 2 + 64)) return false;
            out->set(key, entry.first, entry.second);
        }
        return true;
    };
    if (!insertAll(args[0].asDict()) || !insertAll(args[1].asDict())) {
        return Value::makeNull();
    }
    return Value::makeDict(std::move(out));
}

// ---------------------------------------------------------------------------
// std/collections implementations
// ---------------------------------------------------------------------------

int compareDefaultValues(const Value& a, const Value& b, bool& ok, std::string& outErr) {
    ok = true;
    if (a.isNumber() && b.isNumber()) {
        if (a.isInt() && b.isInt()) {
            if (a.asInt() < b.asInt()) return -1;
            if (a.asInt() > b.asInt()) return 1;
            return 0;
        }
        if (a.isInt() && b.isFloat()) {
            int ord = 0;
            if (!exactCompareIntDouble(a.asInt(), b.asFloat(), ord)) {
                ok = false;
                outErr = "sort(): Cannot compare NaN values.";
                return 0;
            }
            return ord;
        }
        if (a.isFloat() && b.isInt()) {
            int ord = 0;
            if (!exactCompareIntDouble(b.asInt(), a.asFloat(), ord)) {
                ok = false;
                outErr = "sort(): Cannot compare NaN values.";
                return 0;
            }
            return -ord;
        }
        double da = a.asFloat(), db = b.asFloat();
        if (std::isnan(da) || std::isnan(db)) {
            ok = false;
            outErr = "sort(): Cannot compare NaN values.";
            return 0;
        }
        if (da < db) return -1;
        if (da > db) return 1;
        return 0;
    }
    if (a.isString() && b.isString()) {
        if (a.asString() < b.asString()) return -1;
        if (a.asString() > b.asString()) return 1;
        return 0;
    }
    if (a.isBool() && b.isBool()) {
        return static_cast<int>(a.asBool()) - static_cast<int>(b.asBool());
    }
    ok = false;
    outErr = "sort(): Cannot compare values of type '" + a.typeName() + "' and '" + b.typeName() + "'.";
    return 0;
}

Value colSort(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "collections.sort", "arr", ctx)) return Value::makeNull();
    std::vector<Value> copy = *args[0].asArray();
    if (copy.size() <= 1) {
        ArrayPtr out = ctx.makeArray(copy.size());
        if (!out) return Value::makeNull();
        *out = std::move(copy);
        return Value::makeArray(std::move(out));
    }

    if (args.size() >= 2) {
        const Value& cmp = args[1];
        if (!cmp.isCallable()) {
            ctx.setError("collections.sort(): comparator must be a function.");
            return Value::makeNull();
        }
        const std::vector<Value>& pinned = ctx.pinValues(std::move(copy));
        if (ctx.hasError()) return Value::makeNull();
        std::vector<Value> items = pinned;
        // Stable merge sort calling comparator safely
        auto less = [&](const Value& lhs, const Value& rhs, bool& outLess) -> bool {
            Value res;
            if (!ctx.callValue(cmp, {lhs, rhs}, res)) return false;
            if (res.isNumber()) {
                outLess = res.asNumber() < 0.0;
                return true;
            }
            if (res.isBool()) {
                outLess = res.asBool();
                return true;
            }
            ctx.setError("collections.sort(): comparator must return a number or bool.");
            return false;
        };
        std::vector<Value> buf(items.size());
        for (std::size_t width = 1; width < items.size(); width *= 2) {
            for (std::size_t left = 0; left < items.size(); left += 2 * width) {
                std::size_t mid = std::min(left + width, items.size());
                std::size_t right = std::min(left + 2 * width, items.size());
                std::size_t i = left, j = mid, k = left;
                while (i < mid && j < right) {
                    bool takeRight = false;
                    if (!less(items[j], items[i], takeRight)) return Value::makeNull();
                    if (takeRight) {
                        buf[k++] = items[j++];
                    } else {
                        buf[k++] = items[i++];
                    }
                }
                while (i < mid) buf[k++] = items[i++];
                while (j < right) buf[k++] = items[j++];
            }
            items.swap(buf);
        }
        ArrayPtr out = ctx.makeArray(items.size());
        if (!out) return Value::makeNull();
        *out = std::move(items);
        return Value::makeArray(std::move(out));
    }

    // Default comparator
    std::string err;
    std::stable_sort(copy.begin(), copy.end(), [&](const Value& a, const Value& b) {
        if (!err.empty()) return false;
        bool ok = true;
        int c = compareDefaultValues(a, b, ok, err);
        return ok && c < 0;
    });
    if (!err.empty()) {
        ctx.setError(std::move(err));
        return Value::makeNull();
    }
    ArrayPtr out = ctx.makeArray(copy.size());
    if (!out) return Value::makeNull();
    *out = std::move(copy);
    return Value::makeArray(std::move(out));
}

Value colFind(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "collections.find", "arr", ctx)) return Value::makeNull();
    const std::vector<Value>& items = ctx.pinValues(*args[0].asArray());
    if (ctx.hasError()) return Value::makeNull();
    if (args[1].isCallable()) {
        for (const auto& item : items) {
            Value res;
            if (!ctx.callValue(args[1], {item}, res)) return Value::makeNull();
            if (res.isTruthy()) return item;
        }
    } else {
        for (const auto& item : items) {
            if (item.equals(args[1])) return item;
        }
    }
    return Value::makeNull();
}

Value colFindIndex(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "collections.find_index", "arr", ctx)) return Value::makeNull();
    const std::vector<Value>& items = ctx.pinValues(*args[0].asArray());
    if (ctx.hasError()) return Value::makeNull();
    if (args[1].isCallable()) {
        for (std::size_t i = 0; i < items.size(); ++i) {
            Value res;
            if (!ctx.callValue(args[1], {items[i]}, res)) return Value::makeNull();
            if (res.isTruthy()) return Value::makeInt(static_cast<std::int64_t>(i));
        }
    } else {
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].equals(args[1])) return Value::makeInt(static_cast<std::int64_t>(i));
        }
    }
    return Value::makeInt(-1);
}

Value colUnique(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "collections.unique", "arr", ctx)) return Value::makeNull();
    ArrayPtr out = ctx.makeArray(0);
    if (!out) return Value::makeNull();
    for (const auto& item : *args[0].asArray()) {
        bool exists = false;
        for (const auto& prev : *out) {
            if (prev.equals(item)) {
                exists = true;
                break;
            }
        }
        if (!exists) {
            if (!ctx.checkMemory(sizeof(Value))) return Value::makeNull();
            out->push_back(item);
        }
    }
    return Value::makeArray(std::move(out));
}

Value colCopy(const std::vector<Value>& args, NativeContext& ctx) {
    if (args[0].isArray() && args[0].asArray()) {
        ArrayPtr out = ctx.makeArray(args[0].asArray()->size());
        if (!out) return Value::makeNull();
        *out = *args[0].asArray();
        return Value::makeArray(std::move(out));
    }
    if (args[0].isDict() && args[0].asDict()) {
        DictPtr out = ctx.makeDict();
        if (!out) return Value::makeNull();
        for (const auto& entry : args[0].asDict()->entries) {
            DictKey key;
            std::string err;
            if (!DictKey::fromValue(entry.first, key, err)) {
                ctx.setError(std::move(err));
                return Value::makeNull();
            }
            if (!ctx.checkMemory(sizeof(Value) * 2 + 64)) return Value::makeNull();
            out->set(key, entry.first, entry.second);
        }
        return Value::makeDict(std::move(out));
    }
    ctx.setError("collections.copy(): Expected an array or dict (got " + args[0].typeName() + ").");
    return Value::makeNull();
}

Value colFlatten(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "collections.flatten", "arr", ctx)) return Value::makeNull();
    ArrayPtr out = ctx.makeArray(0);
    if (!out) return Value::makeNull();
    for (const auto& item : *args[0].asArray()) {
        if (item.isArray() && item.asArray()) {
            for (const auto& inner : *item.asArray()) {
                if (!ctx.checkMemory(sizeof(Value))) return Value::makeNull();
                out->push_back(inner);
            }
        } else {
            if (!ctx.checkMemory(sizeof(Value))) return Value::makeNull();
            out->push_back(item);
        }
    }
    return Value::makeArray(std::move(out));
}

Value colZip(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "collections.zip", "a", ctx)) return Value::makeNull();
    if (!requireArray(args[1], "collections.zip", "b", ctx)) return Value::makeNull();
    const auto& a = *args[0].asArray();
    const auto& b = *args[1].asArray();
    std::size_t n = std::min(a.size(), b.size());
    ArrayPtr out = ctx.makeArray(n);
    if (!out) return Value::makeNull();
    for (std::size_t i = 0; i < n; ++i) {
        ArrayPtr pair = ctx.makeArray(2);
        if (!pair) return Value::makeNull();
        pair->push_back(a[i]);
        pair->push_back(b[i]);
        out->push_back(Value::makeArray(std::move(pair)));
    }
    return Value::makeArray(std::move(out));
}

Value colCount(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "collections.count", "arr", ctx)) return Value::makeNull();
    const std::vector<Value>& items = ctx.pinValues(*args[0].asArray());
    if (ctx.hasError()) return Value::makeNull();
    std::int64_t total = 0;
    if (args[1].isCallable()) {
        for (const auto& item : items) {
            Value res;
            if (!ctx.callValue(args[1], {item}, res)) return Value::makeNull();
            if (res.isTruthy()) ++total;
        }
    } else {
        for (const auto& item : items) {
            if (item.equals(args[1])) ++total;
        }
    }
    return Value::makeInt(total);
}

Value colAny(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "collections.any", "arr", ctx)) return Value::makeNull();
    if (!args[1].isCallable()) {
        ctx.setError("collections.any(): predicate must be a function.");
        return Value::makeNull();
    }
    const std::vector<Value>& items = ctx.pinValues(*args[0].asArray());
    if (ctx.hasError()) return Value::makeNull();
    for (const auto& item : items) {
        Value res;
        if (!ctx.callValue(args[1], {item}, res)) return Value::makeNull();
        if (res.isTruthy()) return Value::makeBool(true);
    }
    return Value::makeBool(false);
}

Value colAll(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "collections.all", "arr", ctx)) return Value::makeNull();
    if (!args[1].isCallable()) {
        ctx.setError("collections.all(): predicate must be a function.");
        return Value::makeNull();
    }
    const std::vector<Value>& items = ctx.pinValues(*args[0].asArray());
    if (ctx.hasError()) return Value::makeNull();
    for (const auto& item : items) {
        Value res;
        if (!ctx.callValue(args[1], {item}, res)) return Value::makeNull();
        if (!res.isTruthy()) return Value::makeBool(false);
    }
    return Value::makeBool(true);
}

// ---------------------------------------------------------------------------
// std/random implementations (per-VM mt19937_64)
// ---------------------------------------------------------------------------

std::mt19937_64& getRng(NativeContext& ctx) {
    static std::mt19937_64 kFallbackRng(0x9E3779B97F4A7C15ULL);
    return ctx.runtime ? ctx.runtime->rng : kFallbackRng;
}

Value randSeed(const std::vector<Value>& args, NativeContext& ctx) {
    std::int64_t s = 0;
    if (!requireInt(args[0], "random.seed", "seed", s, ctx)) return Value::makeNull();
    getRng(ctx).seed(static_cast<std::uint64_t>(s));
    return Value::makeNull();
}

Value randInt(const std::vector<Value>& args, NativeContext& ctx) {
    std::int64_t lo = 0, hi = 0;
    if (!requireInt(args[0], "random.int", "min", lo, ctx)) return Value::makeNull();
    if (!requireInt(args[1], "random.int", "max", hi, ctx)) return Value::makeNull();
    if (lo > hi) {
        ctx.setError("random.int(): min must be <= max.");
        return Value::makeNull();
    }
    std::uniform_int_distribution<std::int64_t> dist(lo, hi);
    return Value::makeInt(dist(getRng(ctx)));
}

Value randFloat(const std::vector<Value>& args, NativeContext& ctx) {
    double lo = 0.0, hi = 1.0;
    if (args.size() == 1) {
        if (!requireNumber(args[0], "random.float", "max", hi, ctx)) return Value::makeNull();
    } else if (args.size() >= 2) {
        if (!requireNumber(args[0], "random.float", "min", lo, ctx)) return Value::makeNull();
        if (!requireNumber(args[1], "random.float", "max", hi, ctx)) return Value::makeNull();
    }
    if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi) {
        ctx.setError("random.float(): Bounds must be finite and min <= max.");
        return Value::makeNull();
    }
    if (lo == hi) return Value::makeFloat(lo);
    std::uniform_real_distribution<double> dist(lo, hi);
    return Value::makeFloat(dist(getRng(ctx)));
}

Value randChoice(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "random.choice", "arr", ctx)) return Value::makeNull();
    const auto& arr = *args[0].asArray();
    if (arr.empty()) {
        ctx.setError("random.choice(): Cannot choose from an empty array.");
        return Value::makeNull();
    }
    std::uniform_int_distribution<std::size_t> dist(0, arr.size() - 1);
    return arr[dist(getRng(ctx))];
}

Value randShuffle(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireArray(args[0], "random.shuffle", "arr", ctx)) return Value::makeNull();
    ArrayPtr out = ctx.makeArray(args[0].asArray()->size());
    if (!out) return Value::makeNull();
    *out = *args[0].asArray();
    std::shuffle(out->begin(), out->end(), getRng(ctx));
    return Value::makeArray(std::move(out));
}

// ---------------------------------------------------------------------------
// std/time implementations (portable UTC)
// ---------------------------------------------------------------------------

bool isLeapYear(std::int64_t y) noexcept {
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int daysInMonth(std::int64_t y, int m) noexcept {
    static constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && isLeapYear(y)) return 29;
    return kDays[m - 1];
}

// Howard Hinnant's days_from_civil (proleptic Gregorian calendar, UTC)
std::int64_t daysFromCivil(std::int64_t y, unsigned m, unsigned d) noexcept {
    y -= (m <= 2) ? 1 : 0;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const std::uint64_t yoe = static_cast<std::uint64_t>(y - era * 400);
    const std::uint64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const std::uint64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

bool toUtcTm(double ts, std::tm& outTm) {
    if (!std::isfinite(ts)) return false;
    std::time_t secs = static_cast<std::time_t>(std::floor(ts));
#if defined(_WIN32)
    return gmtime_s(&outTm, &secs) == 0;
#else
    return gmtime_r(&secs, &outTm) != nullptr;
#endif
}

Value timeNow(const std::vector<Value>&, NativeContext&) {
    using namespace std::chrono;
    double secs = duration<double>(system_clock::now().time_since_epoch()).count();
    return Value::makeFloat(secs);
}

Value timeNowMs(const std::vector<Value>&, NativeContext&) {
    using namespace std::chrono;
    auto ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    return Value::makeInt(static_cast<std::int64_t>(ms));
}

Value timeDate(const std::vector<Value>& args, NativeContext& ctx) {
    double ts = args.empty() ? timeNow({}, ctx).asFloat() : 0.0;
    if (!args.empty() && !requireNumber(args[0], "time.date", "timestamp", ts, ctx)) return Value::makeNull();
    std::tm tm{};
    if (!toUtcTm(ts, tm)) {
        ctx.setError("time.date(): Invalid timestamp.");
        return Value::makeNull();
    }
    DictPtr dict = ctx.makeDict();
    if (!dict) return Value::makeNull();
    if (!setDictString(dict, "year", Value::makeInt(tm.tm_year + 1900), ctx) ||
        !setDictString(dict, "month", Value::makeInt(tm.tm_mon + 1), ctx) ||
        !setDictString(dict, "day", Value::makeInt(tm.tm_mday), ctx) ||
        !setDictString(dict, "weekday", Value::makeInt(tm.tm_wday), ctx) ||
        !setDictString(dict, "yearday", Value::makeInt(tm.tm_yday + 1), ctx)) {
        return Value::makeNull();
    }
    return Value::makeDict(std::move(dict));
}

Value timeClockParts(const std::vector<Value>& args, NativeContext& ctx) {
    double ts = args.empty() ? timeNow({}, ctx).asFloat() : 0.0;
    if (!args.empty() && !requireNumber(args[0], "time.clock_parts", "timestamp", ts, ctx)) return Value::makeNull();
    std::tm tm{};
    if (!toUtcTm(ts, tm)) {
        ctx.setError("time.clock_parts(): Invalid timestamp.");
        return Value::makeNull();
    }
    DictPtr dict = ctx.makeDict();
    if (!dict) return Value::makeNull();
    if (!setDictString(dict, "hour", Value::makeInt(tm.tm_hour), ctx) ||
        !setDictString(dict, "minute", Value::makeInt(tm.tm_min), ctx) ||
        !setDictString(dict, "second", Value::makeInt(tm.tm_sec), ctx)) {
        return Value::makeNull();
    }
    return Value::makeDict(std::move(dict));
}

Value timeParts(const std::vector<Value>& args, NativeContext& ctx) {
    double ts = args.empty() ? timeNow({}, ctx).asFloat() : 0.0;
    if (!args.empty() && !requireNumber(args[0], "time.parts", "timestamp", ts, ctx)) return Value::makeNull();
    std::tm tm{};
    if (!toUtcTm(ts, tm)) {
        ctx.setError("time.parts(): Invalid timestamp.");
        return Value::makeNull();
    }
    DictPtr dict = ctx.makeDict();
    if (!dict) return Value::makeNull();
    if (!setDictString(dict, "year", Value::makeInt(tm.tm_year + 1900), ctx) ||
        !setDictString(dict, "month", Value::makeInt(tm.tm_mon + 1), ctx) ||
        !setDictString(dict, "day", Value::makeInt(tm.tm_mday), ctx) ||
        !setDictString(dict, "hour", Value::makeInt(tm.tm_hour), ctx) ||
        !setDictString(dict, "minute", Value::makeInt(tm.tm_min), ctx) ||
        !setDictString(dict, "second", Value::makeInt(tm.tm_sec), ctx) ||
        !setDictString(dict, "weekday", Value::makeInt(tm.tm_wday), ctx) ||
        !setDictString(dict, "yearday", Value::makeInt(tm.tm_yday + 1), ctx)) {
        return Value::makeNull();
    }
    return Value::makeDict(std::move(dict));
}

Value timeFromParts(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireDict(args[0], "time.from_parts", "parts", ctx)) return Value::makeNull();
    const auto& dict = args[0].asDict();
    auto readField = [&](const char* name, std::int64_t defVal, bool& ok) -> std::int64_t {
        DictKey k;
        std::string err;
        DictKey::fromValue(Value::makeString(name), k, err);
        const Value* found = dict->find(k);
        if (!found) {
            ok = true;
            return defVal;
        }
        if (!found->isInt()) {
            ctx.setError(std::string("time.from_parts(): Field '") + name + "' must be an int.");
            ok = false;
            return 0;
        }
        ok = true;
        return found->asInt();
    };
    bool ok = true;
    std::int64_t y = readField("year", 1970, ok); if (!ok) return Value::makeNull();
    std::int64_t m = readField("month", 1, ok); if (!ok) return Value::makeNull();
    std::int64_t d = readField("day", 1, ok); if (!ok) return Value::makeNull();
    std::int64_t hh = readField("hour", 0, ok); if (!ok) return Value::makeNull();
    std::int64_t mm = readField("minute", 0, ok); if (!ok) return Value::makeNull();
    std::int64_t ss = readField("second", 0, ok); if (!ok) return Value::makeNull();

    if (m < 1 || m > 12 || d < 1 || d > daysInMonth(y, static_cast<int>(m)) ||
        hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 59) {
        ctx.setError("time.from_parts(): Invalid calendar date or time value.");
        return Value::makeNull();
    }
    std::int64_t days = daysFromCivil(y, static_cast<unsigned>(m), static_cast<unsigned>(d));
    double total = static_cast<double>(days) * 86400.0 +
                   static_cast<double>(hh) * 3600.0 +
                   static_cast<double>(mm) * 60.0 +
                   static_cast<double>(ss);
    return Value::makeFloat(total);
}

Value timeFormat(const std::vector<Value>& args, NativeContext& ctx) {
    double ts = 0.0;
    if (!requireNumber(args[0], "time.format", "timestamp", ts, ctx)) return Value::makeNull();
    if (!requireString(args[1], "time.format", "format", ctx)) return Value::makeNull();
    std::tm tm{};
    if (!toUtcTm(ts, tm)) {
        ctx.setError("time.format(): Invalid timestamp.");
        return Value::makeNull();
    }
    const std::string& fmt = args[1].asString();
    if (fmt.empty()) return Value::makeString("");
    if (fmt.size() > 256) {
        ctx.setError("time.format(): Format string too long.");
        return Value::makeNull();
    }
    char buf[512];
    std::size_t n = std::strftime(buf, sizeof(buf), fmt.c_str(), &tm);
    if (n == 0) {
        ctx.setError("time.format(): Formatted output exceeded buffer limit or format was invalid.");
        return Value::makeNull();
    }
    return Value::makeString(std::string(buf, n));
}

Value timeParse(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "time.parse", "text", ctx)) return Value::makeNull();
    if (!requireString(args[1], "time.parse", "format", ctx)) return Value::makeNull();
    const std::string& text = args[0].asString();
    const std::string& fmt = args[1].asString();

    std::int64_t year = 1970, month = 1, day = 1, hour = 0, minute = 0, second = 0;
    std::size_t ti = 0, fi = 0;

    auto readDigits = [&](std::size_t count, std::int64_t& out) -> bool {
        if (ti + count > text.size()) return false;
        std::int64_t val = 0;
        for (std::size_t k = 0; k < count; ++k) {
            char c = text[ti + k];
            if (c < '0' || c > '9') return false;
            val = val * 10 + (c - '0');
        }
        ti += count;
        out = val;
        return true;
    };

    while (fi < fmt.size()) {
        if (fmt[fi] == '%') {
            if (fi + 1 >= fmt.size()) {
                ctx.setError("time.parse(): Trailing '%' in format string.");
                return Value::makeNull();
            }
            char spec = fmt[fi + 1];
            fi += 2;
            bool ok = false;
            switch (spec) {
                case 'Y': ok = readDigits(4, year); break;
                case 'm': ok = readDigits(2, month); break;
                case 'd': ok = readDigits(2, day); break;
                case 'H': ok = readDigits(2, hour); break;
                case 'M': ok = readDigits(2, minute); break;
                case 'S': ok = readDigits(2, second); break;
                case '%':
                    ok = (ti < text.size() && text[ti] == '%');
                    if (ok) ++ti;
                    break;
                default:
                    ctx.setError(std::string("time.parse(): Unsupported format specifier '%") + spec + "'.");
                    return Value::makeNull();
            }
            if (!ok) {
                ctx.setError("time.parse(): Input '" + text + "' does not match format '" + fmt + "'.");
                return Value::makeNull();
            }
        } else {
            if (ti >= text.size() || text[ti] != fmt[fi]) {
                ctx.setError("time.parse(): Input '" + text + "' does not match format '" + fmt + "'.");
                return Value::makeNull();
            }
            ++ti;
            ++fi;
        }
    }
    if (ti != text.size()) {
        ctx.setError("time.parse(): Unexpected trailing characters in '" + text + "'.");
        return Value::makeNull();
    }
    if (month < 1 || month > 12 || day < 1 || day > daysInMonth(year, static_cast<int>(month)) ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        ctx.setError("time.parse(): Invalid calendar date or time in '" + text + "'.");
        return Value::makeNull();
    }
    std::int64_t days = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    double ts = static_cast<double>(days) * 86400.0 +
                static_cast<double>(hour) * 3600.0 +
                static_cast<double>(minute) * 60.0 +
                static_cast<double>(second);
    return Value::makeFloat(ts);
}

Value timeDiff(const std::vector<Value>& args, NativeContext& ctx) {
    double a = 0.0, b = 0.0;
    if (!requireNumber(args[0], "time.diff", "a", a, ctx)) return Value::makeNull();
    if (!requireNumber(args[1], "time.diff", "b", b, ctx)) return Value::makeNull();
    return Value::makeFloat(a - b);
}

// ---------------------------------------------------------------------------
// std/str implementations
// ---------------------------------------------------------------------------

Value strStartsWith(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "str.starts_with", "text", ctx)) return Value::makeNull();
    if (!requireString(args[1], "str.starts_with", "prefix", ctx)) return Value::makeNull();
    const auto& s = args[0].asString();
    const auto& p = args[1].asString();
    return Value::makeBool(s.size() >= p.size() && s.compare(0, p.size(), p) == 0);
}

Value strEndsWith(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "str.ends_with", "text", ctx)) return Value::makeNull();
    if (!requireString(args[1], "str.ends_with", "suffix", ctx)) return Value::makeNull();
    const auto& s = args[0].asString();
    const auto& suf = args[1].asString();
    return Value::makeBool(s.size() >= suf.size() && s.compare(s.size() - suf.size(), suf.size(), suf) == 0);
}

Value strTrimLeft(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "str.trim_left", "text", ctx)) return Value::makeNull();
    const auto& s = args[0].asString();
    std::size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return Value::makeString(s.substr(i));
}

Value strTrimRight(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "str.trim_right", "text", ctx)) return Value::makeNull();
    const auto& s = args[0].asString();
    std::size_t end = s.size();
    while (end > 0 && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return Value::makeString(s.substr(0, end));
}

Value strIndexOf(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "str.index_of", "text", ctx)) return Value::makeNull();
    if (!requireString(args[1], "str.index_of", "needle", ctx)) return Value::makeNull();
    const auto& hay = args[0].asString();
    const auto& needle = args[1].asString();
    if (needle.empty()) return Value::makeInt(0);
    std::size_t bytePos = hay.find(needle);
    if (bytePos == std::string::npos) return Value::makeInt(-1);
    // Return UTF-8 codepoint index
    std::size_t cpIdx = utf8CodepointLength(hay.substr(0, bytePos));
    return Value::makeInt(static_cast<std::int64_t>(cpIdx));
}

Value strLastIndexOf(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "str.last_index_of", "text", ctx)) return Value::makeNull();
    if (!requireString(args[1], "str.last_index_of", "needle", ctx)) return Value::makeNull();
    const auto& hay = args[0].asString();
    const auto& needle = args[1].asString();
    if (needle.empty()) return Value::makeInt(static_cast<std::int64_t>(utf8CodepointLength(hay)));
    std::size_t bytePos = hay.rfind(needle);
    if (bytePos == std::string::npos) return Value::makeInt(-1);
    std::size_t cpIdx = utf8CodepointLength(hay.substr(0, bytePos));
    return Value::makeInt(static_cast<std::int64_t>(cpIdx));
}

Value strRepeat(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "str.repeat", "text", ctx)) return Value::makeNull();
    std::int64_t count = 0;
    if (!requireInt(args[1], "str.repeat", "count", count, ctx)) return Value::makeNull();
    if (count < 0) {
        ctx.setError("str.repeat(): count must be >= 0.");
        return Value::makeNull();
    }
    const auto& s = args[0].asString();
    if (s.empty() || count == 0) return Value::makeString("");
    std::size_t uCount = static_cast<std::size_t>(count);
    if (uCount > (64ULL * 1024ULL * 1024ULL) / s.size()) {
        ctx.setError("str.repeat(): Resulting string exceeds memory limit.");
        return Value::makeNull();
    }
    std::size_t total = s.size() * uCount;
    if (!ctx.checkMemory(total)) return Value::makeNull();
    std::string out;
    out.reserve(total);
    for (std::size_t i = 0; i < uCount; ++i) out += s;
    return Value::makeString(std::move(out));
}

Value strPadImpl(const std::vector<Value>& args, NativeContext& ctx, bool left, const char* fnName) {
    if (!requireString(args[0], fnName, "text", ctx)) return Value::makeNull();
    std::int64_t width = 0;
    if (!requireInt(args[1], fnName, "width", width, ctx)) return Value::makeNull();
    std::string pad = " ";
    if (args.size() >= 3) {
        if (!requireString(args[2], fnName, "fill", ctx)) return Value::makeNull();
        pad = args[2].asString();
    }
    if (pad.empty()) {
        ctx.setError(std::string(fnName) + "(): fill string must not be empty.");
        return Value::makeNull();
    }
    const auto& s = args[0].asString();
    std::size_t curLen = utf8CodepointLength(s);
    if (width <= 0 || static_cast<std::size_t>(width) <= curLen) {
        return Value::makeString(s);
    }
    std::size_t need = static_cast<std::size_t>(width) - curLen;
    if (need > 1024ULL * 1024ULL) {
        ctx.setError(std::string(fnName) + "(): Padding width exceeds maximum limit.");
        return Value::makeNull();
    }
    auto padChars = utf8SplitChars(pad);
    std::string padding;
    for (std::size_t i = 0; i < need; ++i) {
        padding += padChars[i % padChars.size()];
    }
    if (!ctx.checkMemory(s.size() + padding.size())) return Value::makeNull();
    return Value::makeString(left ? (padding + s) : (s + padding));
}

Value strPadLeft(const std::vector<Value>& args, NativeContext& ctx) {
    return strPadImpl(args, ctx, true, "str.pad_left");
}

Value strPadRight(const std::vector<Value>& args, NativeContext& ctx) {
    return strPadImpl(args, ctx, false, "str.pad_right");
}

Value strFormat(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "str.format", "template", ctx)) return Value::makeNull();
    const std::string& tmpl = args[0].asString();
    std::string out;
    std::size_t nextAuto = 1;
    std::size_t i = 0;
    while (i < tmpl.size()) {
        char c = tmpl[i];
        if (c == '{') {
            if (i + 1 < tmpl.size() && tmpl[i + 1] == '{') {
                out.push_back('{');
                i += 2;
                continue;
            }
            std::size_t close = tmpl.find('}', i + 1);
            if (close == std::string::npos) {
                ctx.setError("str.format(): Unmatched '{' in format template.");
                return Value::makeNull();
            }
            std::string spec = tmpl.substr(i + 1, close - (i + 1));
            std::size_t argIdx = 0;
            if (spec.empty()) {
                argIdx = nextAuto++;
            } else {
                for (char sc : spec) {
                    if (sc < '0' || sc > '9') {
                        ctx.setError("str.format(): Invalid placeholder '{" + spec + "}'.");
                        return Value::makeNull();
                    }
                    argIdx = argIdx * 10 + static_cast<std::size_t>(sc - '0');
                }
                argIdx += 1; // 1-based into args[]
            }
            if (argIdx >= args.size()) {
                ctx.setError("str.format(): Placeholder index out of range.");
                return Value::makeNull();
            }
            std::string formatted = args[argIdx].toString();
            if (!ctx.checkMemory(formatted.size())) return Value::makeNull();
            out += formatted;
            i = close + 1;
        } else if (c == '}') {
            if (i + 1 < tmpl.size() && tmpl[i + 1] == '}') {
                out.push_back('}');
                i += 2;
                continue;
            }
            ctx.setError("str.format(): Unmatched '}' in format template.");
            return Value::makeNull();
        } else {
            out.push_back(c);
            ++i;
        }
    }
    return Value::makeString(std::move(out));
}

// ---------------------------------------------------------------------------
// std/regex implementations with safety limits & ReDoS guard
// ---------------------------------------------------------------------------

bool hasNestedUnboundedQuantifier(const std::string& pattern) noexcept {
    // Reject obvious catastrophic backtracking shapes like (a+)+, (.*)*, (a|aa)+, (a{2,})+
    struct GroupInfo {
        bool hasQuantifier = false;
    };
    std::vector<GroupInfo> stack;
    bool inClass = false;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        char c = pattern[i];
        if (c == '\\') {
            ++i;
            continue;
        }
        if (inClass) {
            if (c == ']') inClass = false;
            continue;
        }
        if (c == '[') {
            inClass = true;
            continue;
        }
        if (c == '(') {
            stack.push_back(GroupInfo{false});
            continue;
        }
        if (c == ')') {
            if (stack.empty()) continue;
            GroupInfo closed = stack.back();
            stack.pop_back();
            bool quantified = false;
            if (i + 1 < pattern.size()) {
                char next = pattern[i + 1];
                if (next == '+' || next == '*') {
                    quantified = true;
                } else if (next == '{') {
                    std::size_t closeBrace = pattern.find('}', i + 2);
                    if (closeBrace != std::string::npos) {
                        std::string inside = pattern.substr(i + 2, closeBrace - (i + 2));
                        std::size_t comma = inside.find(',');
                        if (comma != std::string::npos) {
                            std::string hiStr = inside.substr(comma + 1);
                            if (hiStr.empty() || hiStr.size() > 1 || (hiStr[0] >= '2' && hiStr[0] <= '9')) {
                                quantified = true;
                            }
                        }
                    }
                }
            }
            if (closed.hasQuantifier && quantified) {
                return true;
            }
            if (!stack.empty() && (closed.hasQuantifier || quantified)) {
                stack.back().hasQuantifier = true;
            }
            continue;
        }
        if ((c == '+' || c == '*') && !stack.empty()) {
            stack.back().hasQuantifier = true;
        }
    }
    return false;
}

bool compileSafeRegex(const std::string& pattern,
                      const std::string& input,
                      const char* fnName,
                      std::regex& outRegex,
                      NativeContext& ctx) {
    const auto& policy = getPolicy(ctx);
    if (policy.maxRegexPatternLen > 0 && pattern.size() > policy.maxRegexPatternLen) {
        ctx.setError(std::string(fnName) + "(): Regex pattern exceeds maximum length (" +
                     std::to_string(policy.maxRegexPatternLen) + ").");
        return false;
    }
    if (policy.maxRegexInputLen > 0 && input.size() > policy.maxRegexInputLen) {
        ctx.setError(std::string(fnName) + "(): Regex input exceeds maximum length (" +
                     std::to_string(policy.maxRegexInputLen) + ").");
        return false;
    }
    if (hasNestedUnboundedQuantifier(pattern)) {
        ctx.setError(std::string(fnName) +
                     "(): Pattern rejected to prevent excessive backtracking (nested quantifier).");
        return false;
    }
    try {
        outRegex = std::regex(pattern, std::regex_constants::ECMAScript);
        return true;
    } catch (const std::regex_error& e) {
        ctx.setError(std::string(fnName) + "(): Invalid regex pattern: " + e.what());
        return false;
    }
}

Value buildMatchDict(const std::smatch& m, const std::string& fullInput, std::size_t baseByteOffset, NativeContext& ctx) {
    DictPtr dict = ctx.makeDict();
    if (!dict) return Value::makeNull();
    ArrayPtr groups = ctx.makeArray(m.size());
    if (!groups) return Value::makeNull();
    for (std::size_t i = 0; i < m.size(); ++i) {
        if (m[i].matched) {
            groups->push_back(Value::makeString(m[i].str()));
        } else {
            groups->push_back(Value::makeNull());
        }
    }
    std::size_t bytePos = baseByteOffset + static_cast<std::size_t>(m.position(0));
    std::int64_t cpIndex = static_cast<std::int64_t>(utf8CodepointLength(fullInput.substr(0, bytePos)));
    if (!setDictString(dict, "matched", Value::makeBool(true), ctx) ||
        !setDictString(dict, "index", Value::makeInt(cpIndex), ctx) ||
        !setDictString(dict, "text", Value::makeString(m.str(0)), ctx) ||
        !setDictString(dict, "groups", Value::makeArray(std::move(groups)), ctx)) {
        return Value::makeNull();
    }
    return Value::makeDict(std::move(dict));
}

Value regexMatch(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "regex.match", "pattern", ctx)) return Value::makeNull();
    if (!requireString(args[1], "regex.match", "text", ctx)) return Value::makeNull();
    std::regex re;
    if (!compileSafeRegex(args[0].asString(), args[1].asString(), "regex.match", re, ctx)) {
        return Value::makeNull();
    }
    try {
        return Value::makeBool(std::regex_match(args[1].asString(), re));
    } catch (const std::regex_error& e) {
        ctx.setError(std::string("regex.match(): Regex execution error: ") + e.what());
        return Value::makeNull();
    }
}

Value regexTest(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "regex.test", "pattern", ctx)) return Value::makeNull();
    if (!requireString(args[1], "regex.test", "text", ctx)) return Value::makeNull();
    std::regex re;
    if (!compileSafeRegex(args[0].asString(), args[1].asString(), "regex.test", re, ctx)) {
        return Value::makeNull();
    }
    try {
        return Value::makeBool(std::regex_search(args[1].asString(), re));
    } catch (const std::regex_error& e) {
        ctx.setError(std::string("regex.test(): Regex execution error: ") + e.what());
        return Value::makeNull();
    }
}

Value regexSearch(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "regex.search", "pattern", ctx)) return Value::makeNull();
    if (!requireString(args[1], "regex.search", "text", ctx)) return Value::makeNull();
    std::regex re;
    if (!compileSafeRegex(args[0].asString(), args[1].asString(), "regex.search", re, ctx)) {
        return Value::makeNull();
    }
    try {
        std::smatch m;
        if (!std::regex_search(args[1].asString(), m, re)) {
            return Value::makeNull();
        }
        return buildMatchDict(m, args[1].asString(), 0, ctx);
    } catch (const std::regex_error& e) {
        ctx.setError(std::string("regex.search(): Regex execution error: ") + e.what());
        return Value::makeNull();
    }
}

Value regexFindAll(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "regex.find_all", "pattern", ctx)) return Value::makeNull();
    if (!requireString(args[1], "regex.find_all", "text", ctx)) return Value::makeNull();
    std::regex re;
    const std::string& input = args[1].asString();
    if (!compileSafeRegex(args[0].asString(), input, "regex.find_all", re, ctx)) {
        return Value::makeNull();
    }
    ArrayPtr out = ctx.makeArray(0);
    if (!out) return Value::makeNull();
    try {
        std::size_t pos = 0;
        std::size_t matches = 0;
        constexpr std::size_t kMaxMatches = 10000;
        while (pos <= input.size()) {
            std::smatch m;
            std::string slice = input.substr(pos);
            if (!std::regex_search(slice, m, re)) break;
            if (++matches > kMaxMatches) {
                ctx.setError("regex.find_all(): Exceeded maximum match limit (10000).");
                return Value::makeNull();
            }
            Value entry = buildMatchDict(m, input, pos, ctx);
            if (ctx.hasError()) return Value::makeNull();
            out->push_back(std::move(entry));
            std::size_t adv = static_cast<std::size_t>(m.position(0)) + static_cast<std::size_t>(m.length(0));
            if (m.length(0) == 0) {
                pos += static_cast<std::size_t>(m.position(0)) + 1;
            } else {
                pos += adv;
            }
        }
    } catch (const std::regex_error& e) {
        ctx.setError(std::string("regex.find_all(): Regex execution error: ") + e.what());
        return Value::makeNull();
    }
    return Value::makeArray(std::move(out));
}

Value regexReplace(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "regex.replace", "pattern", ctx)) return Value::makeNull();
    if (!requireString(args[1], "regex.replace", "text", ctx)) return Value::makeNull();
    if (!requireString(args[2], "regex.replace", "replacement", ctx)) return Value::makeNull();
    std::regex re;
    if (!compileSafeRegex(args[0].asString(), args[1].asString(), "regex.replace", re, ctx)) {
        return Value::makeNull();
    }
    try {
        std::string res = std::regex_replace(args[1].asString(), re, args[2].asString());
        if (!ctx.checkMemory(res.size())) return Value::makeNull();
        return Value::makeString(std::move(res));
    } catch (const std::regex_error& e) {
        ctx.setError(std::string("regex.replace(): Regex execution error: ") + e.what());
        return Value::makeNull();
    }
}

Value regexSplit(const std::vector<Value>& args, NativeContext& ctx) {
    if (!requireString(args[0], "regex.split", "pattern", ctx)) return Value::makeNull();
    if (!requireString(args[1], "regex.split", "text", ctx)) return Value::makeNull();
    std::regex re;
    const std::string& input = args[1].asString();
    if (!compileSafeRegex(args[0].asString(), input, "regex.split", re, ctx)) {
        return Value::makeNull();
    }
    ArrayPtr out = ctx.makeArray(0);
    if (!out) return Value::makeNull();
    try {
        std::sregex_token_iterator it(input.begin(), input.end(), re, -1);
        std::sregex_token_iterator end;
        std::size_t count = 0;
        for (; it != end; ++it) {
            if (++count > 100000) {
                ctx.setError("regex.split(): Exceeded maximum split limit (100000).");
                return Value::makeNull();
            }
            std::string part = it->str();
            if (!ctx.checkMemory(part.size() + sizeof(Value))) return Value::makeNull();
            out->push_back(Value::makeString(std::move(part)));
        }
    } catch (const std::regex_error& e) {
        ctx.setError(std::string("regex.split(): Regex execution error: ") + e.what());
        return Value::makeNull();
    }
    return Value::makeArray(std::move(out));
}

// ---------------------------------------------------------------------------
// Registration helpers
// ---------------------------------------------------------------------------

std::size_t registerNative(std::vector<BuiltinSpec>& outBuiltins,
                           const std::string& qualName,
                           std::size_t minArgs,
                           std::size_t maxArgs,
                           NativeFn fn) {
    std::size_t idx = outBuiltins.size();
    outBuiltins.push_back(BuiltinSpec{qualName, minArgs, maxArgs, std::move(fn)});
    return idx;
}

StdModuleMember makeModFn(std::vector<BuiltinSpec>& outBuiltins,
                          const std::string& modName,
                          const std::string& memberName,
                          std::size_t minArgs,
                          std::size_t maxArgs,
                          NativeFn fn) {
    std::size_t idx = registerNative(outBuiltins, modName + "." + memberName, minArgs, maxArgs, std::move(fn));
    StdModuleMember m;
    m.name = memberName;
    m.isConstant = false;
    m.builtinIndex = idx;
    m.minArgs = minArgs;
    m.maxArgs = maxArgs;
    return m;
}

StdModuleMember makeModAlias(const std::vector<BuiltinSpec>& outBuiltins,
                             std::size_t globalCount,
                             const std::string& memberName,
                             const std::string& existingGlobalName) {
    for (std::size_t i = 0; i < globalCount; ++i) {
        if (outBuiltins[i].name == existingGlobalName) {
            StdModuleMember m;
            m.name = memberName;
            m.isConstant = false;
            m.builtinIndex = i;
            m.minArgs = outBuiltins[i].minArgs;
            m.maxArgs = outBuiltins[i].maxArgs;
            return m;
        }
    }
    StdModuleMember empty;
    empty.name = memberName;
    return empty;
}

StdModuleMember makeModConst(const std::string& memberName, Value value) {
    StdModuleMember m;
    m.name = memberName;
    m.isConstant = true;
    m.constantValue = std::move(value);
    return m;
}

} // namespace

void appendExtendedStdLib(std::vector<BuiltinSpec>& outBuiltins,
                          std::vector<StdModuleSpec>& outModules,
                          std::size_t globalCount) {
    // 1. std/fs
    {
        StdModuleSpec mod{"std/fs", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "read_text", 1, 1, fsReadText));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "write_text", 2, 2, fsWriteText));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "append_text", 2, 2, fsAppendText));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "read_bytes", 1, 1, fsReadBytes));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "write_bytes", 2, 2, fsWriteBytes));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "exists", 1, 1, fsExists));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "remove", 1, 1, fsRemove));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "copy", 2, 2, fsCopy));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "move", 2, 2, fsMove));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "info", 1, 1, fsInfo));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "mkdir", 1, 1, fsMkdir));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "list_dir", 1, 1, fsListDir));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "rmdir", 1, 2, fsRmdir));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "resolve", 1, 1, fsResolve));
        outModules.push_back(std::move(mod));
    }

    // 2. std/json
    {
        StdModuleSpec mod{"std/json", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "parse", 1, 1, jsonParseBuiltin));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "stringify", 1, 3, jsonStringifyBuiltin));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_valid", 1, 1, jsonIsValidBuiltin));
        outModules.push_back(std::move(mod));
    }

    // 3. std/env
    {
        StdModuleSpec mod{"std/env", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "get", 1, 2, envGet));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "has", 1, 1, envHas));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "args", 0, 0, envArgs));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "exe", 0, 0, envExe));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "cwd", 0, 0, envCwd));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "chdir", 1, 1, envChdir));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "platform", 0, 0, envPlatform));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "exit", 0, 1, envExit));
        outModules.push_back(std::move(mod));
    }

    // 4. std/math
    {
        StdModuleSpec mod{"std/math", {}};
        mod.members.push_back(makeModConst("PI", Value::makeFloat(kPi)));
        mod.members.push_back(makeModConst("E", Value::makeFloat(kE)));
        mod.members.push_back(makeModConst("TAU", Value::makeFloat(kTau)));
        mod.members.push_back(makeModConst("SQRT2", Value::makeFloat(kSqrt2)));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "abs", "abs"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "min", "min"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "max", "max"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "floor", "floor"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "ceil", "ceil"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "round", "round"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "sqrt", "sqrt"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "pow", "pow"));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "trunc", 1, 1, makeMathUnary("math.trunc", std::trunc)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "cbrt", 1, 1, makeMathUnary("math.cbrt", std::cbrt)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "exp", 1, 1, makeMathUnary("math.exp", std::exp)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "log", 1, 2, mathLog));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "log2", 1, 1, mathLog2));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "log10", 1, 1, mathLog10));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "sin", 1, 1, makeMathUnary("math.sin", std::sin)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "cos", 1, 1, makeMathUnary("math.cos", std::cos)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "tan", 1, 1, makeMathUnary("math.tan", std::tan)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "asin", 1, 1, mathAsin));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "acos", 1, 1, mathAcos));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "atan", 1, 1, makeMathUnary("math.atan", std::atan)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "atan2", 2, 2, mathAtan2));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "sinh", 1, 1, makeMathUnary("math.sinh", std::sinh)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "cosh", 1, 1, makeMathUnary("math.cosh", std::cosh)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "tanh", 1, 1, makeMathUnary("math.tanh", std::tanh)));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "hypot", 2, 2, mathHypot));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "clamp", 3, 3, mathClamp));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_nan", 1, 1, mathIsNan));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_inf", 1, 1, mathIsInf));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_finite", 1, 1, mathIsFinite));
        outModules.push_back(std::move(mod));
    }

    // 5. std/collections
    {
        StdModuleSpec mod{"std/collections", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "sort", 1, 2, colSort));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "reverse", "reverse"));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "find", 2, 2, colFind));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "find_index", 2, 2, colFindIndex));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "contains", "contains"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "filter", "filter"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "map", "map"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "reduce", "reduce"));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "unique", 1, 1, colUnique));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "slice", "slice"));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "copy", 1, 1, colCopy));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "deep_copy", 1, 1, dataDeepCopy));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "flatten", 1, 1, colFlatten));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "zip", 2, 2, colZip));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "count", 2, 2, colCount));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "any", 2, 2, colAny));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "all", 2, 2, colAll));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "range", "range"));
        outModules.push_back(std::move(mod));
    }

    // 6. std/random
    {
        StdModuleSpec mod{"std/random", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "seed", 1, 1, randSeed));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "int", 2, 2, randInt));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "float", 0, 2, randFloat));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "choice", 1, 1, randChoice));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "shuffle", 1, 1, randShuffle));
        outModules.push_back(std::move(mod));
    }

    // 7. std/time
    {
        StdModuleSpec mod{"std/time", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "now", 0, 0, timeNow));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "now_ms", 0, 0, timeNowMs));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "date", 0, 1, timeDate));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "clock_parts", 0, 1, timeClockParts));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "parts", 0, 1, timeParts));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "from_parts", 1, 1, timeFromParts));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "format", 2, 2, timeFormat));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "parse", 2, 2, timeParse));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "diff", 2, 2, timeDiff));
        outModules.push_back(std::move(mod));
    }

    // 8. std/str
    {
        StdModuleSpec mod{"std/str", {}};
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "len", "len"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "byte_len", "byte_len"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "ord", "ord"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "chr", "chr"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "is_valid_utf8", "is_valid_utf8"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "upper", "upper"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "lower", "lower"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "trim", "trim"));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "trim_left", 1, 1, strTrimLeft));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "trim_right", 1, 1, strTrimRight));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "starts_with", 2, 2, strStartsWith));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "ends_with", 2, 2, strEndsWith));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "contains", "contains"));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "index_of", 2, 2, strIndexOf));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "last_index_of", 2, 2, strLastIndexOf));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "replace", "replace"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "split", "split"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "join", "join"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "slice", "slice"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "reverse", "reverse"));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "repeat", 2, 2, strRepeat));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "pad_left", 2, 3, strPadLeft));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "pad_right", 2, 3, strPadRight));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "format", 1, StdLib::kVariadic, strFormat));
        outModules.push_back(std::move(mod));
    }

    // 9. std/regex
    {
        StdModuleSpec mod{"std/regex", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "match", 2, 2, regexMatch));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "test", 2, 2, regexTest));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "search", 2, 2, regexSearch));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "find_all", 2, 2, regexFindAll));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "replace", 3, 3, regexReplace));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "split", 2, 2, regexSplit));
        outModules.push_back(std::move(mod));
    }

    // 10. std/data
    {
        StdModuleSpec mod{"std/data", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "deep_copy", 1, 1, dataDeepCopy));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "to_json", 1, 3, jsonStringifyBuiltin));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "from_json", 1, 1, jsonParseBuiltin));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "inspect", 1, 1, dataInspect));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "merge", 2, 2, dataMerge));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "to_int", "to_int"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "to_float", "to_float"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "to_str", "to_str"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "to_bool", "to_bool"));
        mod.members.push_back(makeModAlias(outBuiltins, globalCount, "type", "type"));
        outModules.push_back(std::move(mod));
    }

    // 11. std/types (MUZ 0.4.0)
    {
        auto typesTypeOf = [](const std::vector<Value>& args, NativeContext&) -> Value {
            return Value::makeString(args[0].typeName());
        };
        auto typesStructName = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isStruct() || !args[0].asStruct() || !args[0].asStruct()->info) {
                ctx.setError("struct_name(): expected a struct value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            return Value::makeString(args[0].asStruct()->info->name);
        };
        auto typesStructFields = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isStruct() || !args[0].asStruct() || !args[0].asStruct()->info) {
                ctx.setError("struct_fields(): expected a struct value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            const auto& names = args[0].asStruct()->info->fieldNames;
            ArrayPtr arr = ctx.makeArray(names.size());
            if (!arr) return Value::makeNull();
            for (const auto& name : names) {
                arr->push_back(Value::makeString(name));
            }
            return Value::makeArray(std::move(arr));
        };
        auto typesEnumName = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isEnum()) {
                ctx.setError("enum_name(): expected an enum value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            return Value::makeString(args[0].asEnum().typeName);
        };
        auto typesEnumVariant = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isEnum()) {
                ctx.setError("enum_variant(): expected an enum value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            return Value::makeString(args[0].asEnum().variantName);
        };
        auto typesTupleLen = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isTuple() || !args[0].asTuple()) {
                ctx.setError("tuple_len(): expected a tuple value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            return Value::makeInt(static_cast<std::int64_t>(args[0].asTuple()->size()));
        };

        StdModuleSpec mod{"std/types", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "type_of", 1, 1, typesTypeOf));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_null", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isNull()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_bool", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isBool()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_int", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isInt()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_float", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isFloat()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_number", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isNumber()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_string", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isString()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_array", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isArray()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_dict", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isDict()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_tuple", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isTuple()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_struct", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isStruct()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_enum", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isEnum()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_range", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isRange()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_generator", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isGenerator()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_task", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isTask()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_callable", 1, 1, [](const std::vector<Value>& a, NativeContext&) { return Value::makeBool(a[0].isCallable()); }));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "struct_name", 1, 1, typesStructName));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "struct_fields", 1, 1, typesStructFields));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "enum_name", 1, 1, typesEnumName));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "enum_variant", 1, 1, typesEnumVariant));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "tuple_len", 1, 1, typesTupleLen));
        outModules.push_back(std::move(mod));
    }

    // 12. std/iter (MUZ 0.4.0)
    {
        auto iterNext = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isGenerator() || !args[0].asGenerator()) {
                ctx.setError("next(): expected a generator (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            if (!ctx.stepGeneratorFn) {
                ctx.setError("next(): generator stepping is not supported in this context.");
                return Value::makeNull();
            }
            Value val;
            std::string err;
            bool fatal = false;
            int rc = ctx.stepGeneratorFn(args[0].asGenerator(), val, err, fatal);
            if (rc < 0) {
                ctx.setError(std::move(err), fatal);
                return Value::makeNull();
            }
            DictPtr res = ctx.makeDict();
            if (!res) return Value::makeNull();
            if (!setDictString(res, "done", Value::makeBool(rc == 0), ctx)) return Value::makeNull();
            if (!setDictString(res, "value", rc == 1 ? std::move(val) : Value::makeNull(), ctx)) return Value::makeNull();
            return Value::makeDict(std::move(res));
        };

        auto collectImpl = [](const Value& iterable, bool hasLimit, std::int64_t limit, NativeContext& ctx, const char* fnName) -> Value {
            if (hasLimit && limit < 0) {
                ctx.setError(std::string(fnName) + "(): count must be non-negative.");
                return Value::makeNull();
            }
            ArrayPtr out = ctx.makeArray(0);
            if (!out) return Value::makeNull();
            std::int64_t taken = 0;
            auto canTakeMore = [&]() { return !hasLimit || taken < limit; };
            auto pushElem = [&](Value v) -> bool {
                if (!ctx.checkMemory(sizeof(Value) + (v.isString() ? v.asString().size() : 0))) {
                    return false;
                }
                out->push_back(std::move(v));
                ++taken;
                return true;
            };

            if (iterable.isArray() && iterable.asArray()) {
                for (const auto& elem : *iterable.asArray()) {
                    if (!canTakeMore()) break;
                    if (!pushElem(elem)) return Value::makeNull();
                }
            } else if (iterable.isTuple() && iterable.asTuple()) {
                for (const auto& elem : *iterable.asTuple()) {
                    if (!canTakeMore()) break;
                    if (!pushElem(elem)) return Value::makeNull();
                }
            } else if (iterable.isDict() && iterable.asDict()) {
                for (const auto& [k, _] : iterable.asDict()->entries) {
                    if (!canTakeMore()) break;
                    if (!pushElem(k)) return Value::makeNull();
                }
            } else if (iterable.isString()) {
                const auto& s = iterable.asString();
                std::size_t cpLen = utf8CodepointLength(s);
                for (std::size_t i = 0; i < cpLen && canTakeMore(); ++i) {
                    std::size_t byteStart = 0, byteLen = 0;
                    if (!utf8CodepointSpanAt(s, i, byteStart, byteLen)) break;
                    if (!pushElem(Value::makeString(s.substr(byteStart, byteLen)))) return Value::makeNull();
                }
            } else if (iterable.isRange()) {
                const auto r = iterable.asRange();
                std::int64_t cur = r.start;
                while (cur < r.end && canTakeMore()) {
                    if (!pushElem(Value::makeInt(cur))) return Value::makeNull();
                    if (cur == std::numeric_limits<std::int64_t>::max()) break;
                    ++cur;
                }
            } else if (iterable.isGenerator() && iterable.asGenerator()) {
                if (!ctx.stepGeneratorFn) {
                    ctx.setError(std::string(fnName) + "(): generator stepping is not supported in this context.");
                    return Value::makeNull();
                }
                while (canTakeMore()) {
                    Value val;
                    std::string err;
                    bool fatal = false;
                    int rc = ctx.stepGeneratorFn(iterable.asGenerator(), val, err, fatal);
                    if (rc < 0) {
                        ctx.setError(std::move(err), fatal);
                        return Value::makeNull();
                    }
                    if (rc == 0) break;
                    if (!pushElem(std::move(val))) return Value::makeNull();
                }
            } else {
                ctx.setError(std::string(fnName) + "(): expected an iterable (got " + iterable.typeName() + ").");
                return Value::makeNull();
            }
            return Value::makeArray(std::move(out));
        };

        auto iterCollect = [collectImpl](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            return collectImpl(args[0], false, 0, ctx, "collect");
        };
        auto iterTake = [collectImpl](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            std::int64_t n = 0;
            if (!requireInt(args[1], "take", "count", n, ctx)) return Value::makeNull();
            return collectImpl(args[0], true, n, ctx, "take");
        };
        auto iterRange = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            std::int64_t start = 0, end = 0;
            if (!requireInt(args[0], "range", "start", start, ctx)) return Value::makeNull();
            if (!requireInt(args[1], "range", "end", end, ctx)) return Value::makeNull();
            return Value::makeRange(start, end);
        };
        auto iterState = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isGenerator() || !args[0].asGenerator()) {
                ctx.setError("gen_state(): expected a generator (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            return Value::makeString(generatorStateName(args[0].asGenerator()->state));
        };
        auto iterIsDone = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isGenerator() || !args[0].asGenerator()) {
                ctx.setError("is_done(): expected a generator (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            auto st = args[0].asGenerator()->state;
            return Value::makeBool(st == GeneratorState::Completed || st == GeneratorState::Failed);
        };

        StdModuleSpec mod{"std/iter", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "next", 1, 1, iterNext));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "collect", 1, 1, iterCollect));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "take", 2, 2, iterTake));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "range", 2, 2, iterRange));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "gen_state", 1, 1, iterState));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_done", 1, 1, iterIsDone));
        outModules.push_back(std::move(mod));
    }

    // 13. std/task (MUZ 0.4.0 — cooperative single-threaded tasks)
    {
        auto taskAwait = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isTask() || !args[0].asTask()) {
                ctx.setError("await_task(): expected a task value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            if (!ctx.awaitTaskFn) {
                ctx.setError("await_task(): cooperative task execution is not supported in this context.");
                return Value::makeNull();
            }
            Value res;
            std::string err;
            bool fatal = false;
            if (!ctx.awaitTaskFn(args[0].asTask(), res, err, fatal)) {
                ctx.setError(std::move(err), fatal);
                return Value::makeNull();
            }
            return res;
        };
        auto taskAwaitAll = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!requireArray(args[0], "await_all", "tasks", ctx)) return Value::makeNull();
            if (!ctx.awaitTaskFn) {
                ctx.setError("await_all(): cooperative task execution is not supported in this context.");
                return Value::makeNull();
            }
            const auto& pinned = ctx.pinValues(*args[0].asArray());
            if (ctx.hasError()) return Value::makeNull();
            ArrayPtr results = ctx.makeArray(pinned.size());
            if (!results) return Value::makeNull();
            for (const auto& elem : pinned) {
                if (!elem.isTask() || !elem.asTask()) {
                    ctx.setError("await_all(): all elements must be tasks (got " + elem.typeName() + ").");
                    return Value::makeNull();
                }
                Value res;
                std::string err;
                bool fatal = false;
                if (!ctx.awaitTaskFn(elem.asTask(), res, err, fatal)) {
                    ctx.setError(std::move(err), fatal);
                    return Value::makeNull();
                }
                results->push_back(std::move(res));
            }
            return Value::makeArray(std::move(results));
        };
        auto taskCancel = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isTask() || !args[0].asTask()) {
                ctx.setError("cancel(): expected a task value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            if (ctx.cancelTaskFn) ctx.cancelTaskFn(args[0].asTask());
            return Value::makeNull();
        };
        auto taskState = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isTask() || !args[0].asTask()) {
                ctx.setError("state(): expected a task value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            return Value::makeString(taskStateName(args[0].asTask()->state));
        };
        auto taskIsDone = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isTask() || !args[0].asTask()) {
                ctx.setError("is_done(): expected a task value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            auto st = args[0].asTask()->state;
            return Value::makeBool(st == TaskState::Completed || st == TaskState::Failed || st == TaskState::Cancelled);
        };
        auto taskResult = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isTask() || !args[0].asTask()) {
                ctx.setError("result(): expected a task value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            const auto& t = args[0].asTask();
            if (t->state != TaskState::Completed) {
                ctx.setError("result(): task is not completed (state: " + taskStateName(t->state) + ").");
                return Value::makeNull();
            }
            return t->result;
        };
        auto taskError = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isTask() || !args[0].asTask()) {
                ctx.setError("error(): expected a task value (got " + args[0].typeName() + ").");
                return Value::makeNull();
            }
            const auto& t = args[0].asTask();
            if (t->state == TaskState::Failed || t->state == TaskState::Cancelled) {
                return Value::makeString(t->errorMessage);
            }
            return Value::makeNull();
        };

        StdModuleSpec mod{"std/task", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "await_task", 1, 1, taskAwait));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "await_all", 1, 1, taskAwaitAll));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "cancel", 1, 1, taskCancel));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "state", 1, 1, taskState));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_done", 1, 1, taskIsDone));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "result", 1, 1, taskResult));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "error", 1, 1, taskError));
        outModules.push_back(std::move(mod));
    }

    // 14. std/test (MUZ 0.5.0 native testing framework)
    {
        struct TestFrameState {
            std::string suiteName = "default";
            Value beforeEach = Value::makeNull();
            Value afterEach = Value::makeNull();
        };
        struct TestStateRegistry {
            static std::vector<TestFrameState>& stack() {
                static thread_local std::vector<TestFrameState> s;
                return s;
            }
            static TestFrameState& current() {
                static thread_local TestFrameState root;
                auto& s = stack();
                return s.empty() ? root : s.back();
            }
        };

        auto sanitizeField = [](std::string s) -> std::string {
            for (char& c : s) {
                if (c == '\t' || c == '\n' || c == '\r') c = ' ';
            }
            return s;
        };

        auto callIsolated = [](NativeContext& ctx, const Value& fn, std::string& outErr, bool& outFatal) -> bool {
            Value ignored;
            return ctx.tryCallValue(fn, {}, ignored, outErr, outFatal);
        };

        auto testSuite = [callIsolated](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isString()) {
                ctx.setError("suite(): name must be a string.");
                return Value::makeNull();
            }
            if (!args[1].isCallable()) {
                ctx.setError("suite(): callback must be callable.");
                return Value::makeNull();
            }
            if (!ctx.invokeCallableFn) {
                ctx.setError("suite(): callback invocation is not available.");
                return Value::makeNull();
            }
            TestFrameState frame;
            frame.suiteName = args[0].asString();
            TestStateRegistry::stack().push_back(std::move(frame));
            std::string err;
            bool fatal = false;
            bool ok = callIsolated(ctx, args[1], err, fatal);
            TestStateRegistry::stack().pop_back();
            if (!ok) {
                ctx.setError(std::move(err), fatal);
            }
            return Value::makeNull();
        };

        auto testBeforeEach = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isCallable()) {
                ctx.setError("before_each(): callback must be callable.");
                return Value::makeNull();
            }
            TestStateRegistry::current().beforeEach = args[0];
            return Value::makeNull();
        };

        auto testAfterEach = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isCallable()) {
                ctx.setError("after_each(): callback must be callable.");
                return Value::makeNull();
            }
            TestStateRegistry::current().afterEach = args[0];
            return Value::makeNull();
        };

        auto testCase = [sanitizeField, callIsolated](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isString()) {
                ctx.setError("test(): name must be a string.");
                return Value::makeNull();
            }
            if (!args[1].isCallable()) {
                ctx.setError("test(): callback must be callable.");
                return Value::makeNull();
            }
            if (!ctx.invokeCallableFn) {
                ctx.setError("test(): callback invocation is not available.");
                return Value::makeNull();
            }
            TestFrameState& st = TestStateRegistry::current();
            std::string suiteName = sanitizeField(st.suiteName);
            std::string testName = sanitizeField(args[0].asString());
            auto t0 = std::chrono::steady_clock::now();

            std::string err;
            bool fatal = false;
            bool ok = true;
            if (st.beforeEach.isCallable()) {
                ok = callIsolated(ctx, st.beforeEach, err, fatal);
                if (fatal) {
                    ctx.setError(std::move(err), true);
                    return Value::makeNull();
                }
            }
            if (ok) {
                ok = callIsolated(ctx, args[1], err, fatal);
                if (fatal) {
                    ctx.setError(std::move(err), true);
                    return Value::makeNull();
                }
            }
            if (st.afterEach.isCallable()) {
                std::string afterErr;
                bool afterFatal = false;
                bool afterOk = callIsolated(ctx, st.afterEach, afterErr, afterFatal);
                if (afterFatal) {
                    ctx.setError(std::move(afterErr), true);
                    return Value::makeNull();
                }
                if (!afterOk && ok) {
                    ok = false;
                    err = afterErr;
                }
            }
            auto t1 = std::chrono::steady_clock::now();
            double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            std::ostringstream line;
            if (ok) {
                line << "__MUZ_TEST_PASS__\t" << suiteName << "\t" << testName << "\t" << ms << "\n";
            } else if (err.rfind("__MUZ_TEST_SKIP__:", 0) == 0) {
                line << "__MUZ_TEST_SKIP__\t" << suiteName << "\t" << testName << "\t"
                     << sanitizeField(err.substr(18)) << "\n";
            } else {
                line << "__MUZ_TEST_FAIL__\t" << suiteName << "\t" << testName << "\t" << ms
                     << "\t" << sanitizeField(err) << "\n";
            }
            ctx.out << line.str();
            return Value::makeNull();
        };

        auto testAssertEq = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].equals(args[1])) {
                std::string msg = (args.size() >= 3 && args[2].isString())
                    ? args[2].asString()
                    : ("Expected " + args[0].inspect() + " == " + args[1].inspect());
                ctx.setError(msg);
            }
            return Value::makeNull();
        };

        auto testAssertNe = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (args[0].equals(args[1])) {
                std::string msg = (args.size() >= 3 && args[2].isString())
                    ? args[2].asString()
                    : ("Expected " + args[0].inspect() + " != " + args[1].inspect());
                ctx.setError(msg);
            }
            return Value::makeNull();
        };

        auto testAssertTrue = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isTruthy()) {
                std::string msg = (args.size() >= 2 && args[1].isString())
                    ? args[1].asString()
                    : ("Expected truthy value, got " + args[0].inspect());
                ctx.setError(msg);
            }
            return Value::makeNull();
        };

        auto testAssertFalse = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (args[0].isTruthy()) {
                std::string msg = (args.size() >= 2 && args[1].isString())
                    ? args[1].asString()
                    : ("Expected falsy value, got " + args[0].inspect());
                ctx.setError(msg);
            }
            return Value::makeNull();
        };

        auto testAssertNull = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isNull()) {
                std::string msg = (args.size() >= 2 && args[1].isString())
                    ? args[1].asString()
                    : ("Expected null, got " + args[0].inspect());
                ctx.setError(msg);
            }
            return Value::makeNull();
        };

        auto testAssertNotNull = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (args[0].isNull()) {
                std::string msg = (args.size() >= 2 && args[1].isString())
                    ? args[1].asString()
                    : "Expected non-null value, got null";
                ctx.setError(msg);
            }
            return Value::makeNull();
        };

        auto testAssertThrows = [callIsolated](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!args[0].isCallable()) {
                ctx.setError("assert_throws(): first argument must be callable.");
                return Value::makeNull();
            }
            if (!ctx.invokeCallableFn) {
                ctx.setError("assert_throws(): callback invocation is not available.");
                return Value::makeNull();
            }
            std::string err;
            bool fatal = false;
            bool ok = callIsolated(ctx, args[0], err, fatal);
            if (fatal) {
                ctx.setError(std::move(err), true);
                return Value::makeNull();
            }
            if (ok) {
                ctx.setError("Expected callback to throw an exception, but it succeeded.");
                return Value::makeNull();
            }
            if (args.size() >= 2 && args[1].isString()) {
                const std::string& needle = args[1].asString();
                if (err.find(needle) == std::string::npos) {
                    ctx.setError("Expected exception containing '" + needle + "', got '" + err + "'.");
                }
            }
            return Value::makeNull();
        };

        auto testSkip = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            std::string reason = (args.size() >= 1) ? args[0].toString() : "skipped";
            ctx.setError("__MUZ_TEST_SKIP__:" + reason);
            return Value::makeNull();
        };

        auto testFail = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            std::string msg = (args.size() >= 1) ? args[0].toString() : "Explicit test failure";
            ctx.setError(msg);
            return Value::makeNull();
        };

        StdModuleSpec mod{"std/test", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "suite", 2, 2, testSuite));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "test", 2, 2, testCase));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "before_each", 1, 1, testBeforeEach));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "after_each", 1, 1, testAfterEach));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "assert_eq", 2, 3, testAssertEq));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "assert_ne", 2, 3, testAssertNe));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "assert_true", 1, 2, testAssertTrue));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "assert_false", 1, 2, testAssertFalse));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "assert_null", 1, 2, testAssertNull));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "assert_not_null", 1, 2, testAssertNotNull));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "assert_throws", 1, 2, testAssertThrows));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "skip", 0, 1, testSkip));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "fail", 0, 1, testFail));
        outModules.push_back(std::move(mod));
    }

    // 15. std/ffi (MUZ 0.9.0 — policy-gated native interoperability, default-deny)
    {
        auto ffiVersion = [](const std::vector<Value>&, NativeContext&) -> Value {
            return Value::makeInt(static_cast<std::int64_t>(MUZ_FFI_INTERFACE_VERSION));
        };
        auto ffiIsAllowed = [](const std::vector<Value>&, NativeContext& ctx) -> Value {
            if (!ctx.runtime) return Value::makeBool(false);
            return Value::makeBool(ctx.runtime->policy.allowFfi && !ctx.runtime->policy.sandboxStrict);
        };
        auto ffiHas = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!requireString(args[0], "ffi.has", "name", ctx)) return Value::makeNull();
            if (!ctx.runtime || !ctx.runtime->ffi) return Value::makeBool(false);
            return Value::makeBool(ctx.runtime->ffi->hasFunction(args[0].asString()));
        };
        auto ffiList = [](const std::vector<Value>&, NativeContext& ctx) -> Value {
            ArrayPtr arr = ctx.makeArray(0);
            if (!arr) return Value::makeNull();
            if (ctx.runtime && ctx.runtime->ffi) {
                auto names = ctx.runtime->ffi->listFunctionNames();
                for (const auto& n : names) arr->push_back(Value::makeString(n));
            }
            return Value::makeArray(arr);
        };
        auto ffiCall = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!requireString(args[0], "ffi.call", "name", ctx)) return Value::makeNull();
            if (!ctx.runtime) {
                ctx.setError("ffi.call(): runtime policy unavailable.");
                return Value::makeNull();
            }
            if (ctx.runtime->policy.sandboxStrict || !ctx.runtime->policy.allowFfi) {
                ctx.setError("ffi.call(): native FFI is disabled by runtime policy.");
                return Value::makeNull();
            }
            if (!ctx.runtime->ffi) {
                ctx.setError("ffi.call(): no FFI registry attached to this runtime instance.");
                return Value::makeNull();
            }
            std::vector<Value> callArgs(args.begin() + 1, args.end());
            Value outVal;
            std::string err;
            if (!ctx.runtime->ffi->invoke(args[0].asString(), callArgs, ctx.runtime->policy, outVal, err)) {
                ctx.setError(err);
                return Value::makeNull();
            }
            return outVal;
        };
        auto ffiLoad = [](const std::vector<Value>& args, NativeContext& ctx) -> Value {
            if (!requireString(args[0], "ffi.load", "path", ctx)) return Value::makeNull();
            if (!ctx.runtime) {
                ctx.setError("ffi.load(): runtime policy unavailable.");
                return Value::makeNull();
            }
            if (!ctx.runtime->ffi) {
                ctx.setError("ffi.load(): native plugin loading is only available in an embedded runtime with an FFI registry.");
                return Value::makeNull();
            }
            std::string err;
            if (!ctx.runtime->ffi->loadPluginLibrary(args[0].asString(), ctx.runtime->policy, ctx.runtime->cRuntimeOpaque, err)) {
                ctx.setError(err);
                return Value::makeNull();
            }
            return Value::makeBool(true);
        };

        StdModuleSpec mod{"std/ffi", {}};
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "version", 0, 0, ffiVersion));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "is_allowed", 0, 0, ffiIsAllowed));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "has", 1, 1, ffiHas));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "list", 0, 0, ffiList));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "call", 1, 16, ffiCall));
        mod.members.push_back(makeModFn(outBuiltins, mod.name, "load", 1, 1, ffiLoad));
        outModules.push_back(std::move(mod));
    }
}

} // namespace muz
