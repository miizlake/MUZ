#include "muz/stdlib.hpp"
#include "muz/utf8.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <sstream>

namespace muz {

namespace {

bool tryDoubleToInt64(double d, std::int64_t& out) noexcept {
    // 9223372036854775808.0 is exactly 2^63 in IEEE-754 double, and -9223372036854775808.0 is INT64_MIN.
    if (!std::isfinite(d) || d < -9223372036854775808.0 || d >= 9223372036854775808.0) {
        return false;
    }
    out = static_cast<std::int64_t>(d);
    return true;
}

bool checkedMul(std::int64_t a, std::int64_t b, std::int64_t& out) noexcept {
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
    if (a == 0 || b == 0) {
        out = 0;
        return true;
    }
    if ((a == -1 && b == kMin) || (b == -1 && a == kMin)) {
        return false;
    }
    if (a > 0) {
        if ((b > 0 && a > kMax / b) || (b < 0 && b < kMin / a)) {
            return false;
        }
    } else {
        if ((b > 0 && a < kMin / b) || (b < 0 && a < kMax / b)) {
            return false;
        }
    }
    out = a * b;
    return true;
}

std::string trimCopy(const std::string& s) {
    std::size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

Value builtinSay(const std::vector<Value>& args, NativeContext& ctx) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i > 0) ctx.out << ' ';
        ctx.out << args[i].toString();
    }
    ctx.out << '\n';
    return Value::makeNull();
}

Value builtinPrint(const std::vector<Value>& args, NativeContext& ctx) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i > 0) ctx.out << ' ';
        ctx.out << args[i].toString();
    }
    ctx.out.flush();
    return Value::makeNull();
}

Value builtinAsk(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args.empty()) {
        ctx.out << args[0].toString();
        ctx.out.flush();
    }
    std::string line;
    if (!std::getline(ctx.in, line)) {
        return Value::makeNull();
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    if (!ctx.checkMemory(line.size())) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    return Value::makeString(std::move(line));
}

Value builtinType(const std::vector<Value>& args, NativeContext&) {
    return Value::makeString(args[0].typeName());
}

Value builtinToInt(const std::vector<Value>& args, NativeContext& ctx) {
    const Value& v = args[0];
    if (v.isInt()) return v;
    if (v.isFloat()) {
        std::int64_t out = 0;
        if (!tryDoubleToInt64(v.asFloat(), out)) {
            ctx.setError("Cannot convert non-finite or out-of-range float to int.");
            return Value::makeNull();
        }
        return Value::makeInt(out);
    }
    if (v.isBool()) return Value::makeInt(v.asBool() ? 1 : 0);
    if (v.isString()) {
        std::string trimmed = trimCopy(v.asString());
        if (trimmed.empty()) {
            ctx.setError("Cannot convert empty string to int.");
            return Value::makeNull();
        }
        char* endPtr = nullptr;
        errno = 0;
        long long parsed = std::strtoll(trimmed.c_str(), &endPtr, 10);
        if (errno == ERANGE || endPtr == trimmed.c_str() || *endPtr != '\0' ||
            parsed < std::numeric_limits<std::int64_t>::min() ||
            parsed > std::numeric_limits<std::int64_t>::max()) {
            ctx.setError("Cannot convert string '" + v.asString() + "' to int.");
            return Value::makeNull();
        }
        return Value::makeInt(static_cast<std::int64_t>(parsed));
    }
    ctx.setError("Cannot convert value of type '" + v.typeName() + "' to int.");
    return Value::makeNull();
}

Value builtinToFloat(const std::vector<Value>& args, NativeContext& ctx) {
    const Value& v = args[0];
    if (v.isFloat()) return v;
    if (v.isInt()) return Value::makeFloat(static_cast<double>(v.asInt()));
    if (v.isBool()) return Value::makeFloat(v.asBool() ? 1.0 : 0.0);
    if (v.isString()) {
        std::string trimmed = trimCopy(v.asString());
        if (trimmed.empty()) {
            ctx.setError("Cannot convert empty string to float.");
            return Value::makeNull();
        }
        char* endPtr = nullptr;
        errno = 0;
        double parsed = std::strtod(trimmed.c_str(), &endPtr);
        if (endPtr == trimmed.c_str() || *endPtr != '\0' || !std::isfinite(parsed) ||
            (errno == ERANGE && parsed != 0.0)) {
            ctx.setError("Cannot convert string '" + v.asString() + "' to float.");
            return Value::makeNull();
        }
        return Value::makeFloat(parsed);
    }
    ctx.setError("Cannot convert value of type '" + v.typeName() + "' to float.");
    return Value::makeNull();
}

Value builtinToStr(const std::vector<Value>& args, NativeContext& ctx) {
    std::string s = args[0].toString();
    if (!ctx.checkMemory(s.size())) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    return Value::makeString(std::move(s));
}

Value builtinToBool(const std::vector<Value>& args, NativeContext&) {
    return Value::makeBool(args[0].isTruthy());
}

Value builtinLen(const std::vector<Value>& args, NativeContext& ctx) {
    const Value& v = args[0];
    if (v.isString()) {
        return Value::makeInt(static_cast<std::int64_t>(utf8CodepointLength(v.asString())));
    }
    if (v.isArray()) {
        return Value::makeInt(static_cast<std::int64_t>(v.asArray()->size()));
    }
    if (v.isDict()) {
        return Value::makeInt(static_cast<std::int64_t>(v.asDict()->entries.size()));
    }
    ctx.setError("len() expects a string, array, or dict, got '" + v.typeName() + "'.");
    return Value::makeNull();
}

Value builtinPush(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isArray()) {
        ctx.setError("push() expects an array as its first argument, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    auto& arr = *args[0].asArray();
    if (arr.size() == arr.capacity()) {
        std::size_t currentCap = arr.capacity();
        std::size_t nextCap = currentCap == 0
            ? 4
            : (currentCap <= std::numeric_limits<std::size_t>::max() / 2 ? currentCap * 2 : currentCap + 1);
        std::size_t extraElems = nextCap > currentCap ? (nextCap - currentCap) : 1;
        if (extraElems > std::numeric_limits<std::size_t>::max() / sizeof(Value) ||
            !ctx.checkMemory(extraElems * sizeof(Value))) {
            if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
            return Value::makeNull();
        }
    }
    arr.push_back(args[1]);
    return Value::makeInt(static_cast<std::int64_t>(arr.size()));
}

Value builtinPop(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isArray()) {
        ctx.setError("pop() expects an array, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    auto& arr = *args[0].asArray();
    if (arr.empty()) {
        ctx.setError("Cannot pop() from an empty array.");
        return Value::makeNull();
    }
    Value last = arr.back();
    arr.pop_back();
    return last;
}

Value builtinSlice(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[1].isInt()) {
        ctx.setError("slice() start index must be an int.");
        return Value::makeNull();
    }
    std::int64_t start = args[1].asInt();

    if (args[0].isArray()) {
        const auto& src = *args[0].asArray();
        std::int64_t n = static_cast<std::int64_t>(src.size());
        std::int64_t end = n;
        if (args.size() >= 3) {
            if (!args[2].isInt()) {
                ctx.setError("slice() end index must be an int.");
                return Value::makeNull();
            }
            end = args[2].asInt();
        }
        if (start < 0) start += n;
        if (end < 0) end += n;
        start = std::clamp<std::int64_t>(start, 0, n);
        end = std::clamp<std::int64_t>(end, 0, n);
        std::size_t count = (end > start) ? static_cast<std::size_t>(end - start) : 0;
        ArrayPtr out = ctx.makeArray(count);
        if (!out) {
            if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
            return Value::makeNull();
        }
        for (std::int64_t i = start; i < end; ++i) {
            out->push_back(src[static_cast<std::size_t>(i)]);
        }
        return Value::makeArray(std::move(out));
    }

    if (args[0].isString()) {
        const auto& src = args[0].asString();
        std::int64_t n = static_cast<std::int64_t>(utf8CodepointLength(src));
        std::int64_t end = n;
        if (args.size() >= 3) {
            if (!args[2].isInt()) {
                ctx.setError("slice() end index must be an int.");
                return Value::makeNull();
            }
            end = args[2].asInt();
        }
        if (start < 0) start += n;
        if (end < 0) end += n;
        start = std::clamp<std::int64_t>(start, 0, n);
        end = std::clamp<std::int64_t>(end, 0, n);
        if (end <= start) return Value::makeString("");
        std::string sliced = utf8Slice(src, static_cast<std::size_t>(start), static_cast<std::size_t>(end));
        if (!ctx.checkMemory(sliced.size())) {
            if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
            return Value::makeNull();
        }
        return Value::makeString(std::move(sliced));
    }

    ctx.setError("slice() expects a string or array, got '" + args[0].typeName() + "'.");
    return Value::makeNull();
}

Value builtinContains(const std::vector<Value>& args, NativeContext& ctx) {
    if (args[0].isArray()) {
        for (const auto& elem : *args[0].asArray()) {
            if (elem.equals(args[1])) {
                return Value::makeBool(true);
            }
        }
        return Value::makeBool(false);
    }
    if (args[0].isDict()) {
        DictKey dk;
        std::string err;
        if (!DictKey::fromValue(args[1], dk, err)) {
            ctx.setError(err);
            return Value::makeNull();
        }
        return Value::makeBool(args[0].asDict()->contains(dk));
    }
    if (args[0].isString()) {
        if (!args[1].isString()) {
            ctx.setError("contains() on a string expects a string needle.");
            return Value::makeNull();
        }
        return Value::makeBool(args[0].asString().find(args[1].asString()) != std::string::npos);
    }
    ctx.setError("contains() expects an array, dict, or string, got '" + args[0].typeName() + "'.");
    return Value::makeNull();
}

Value builtinJoin(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isArray()) {
        ctx.setError("join() expects an array as its first argument.");
        return Value::makeNull();
    }
    std::string sep;
    if (args.size() >= 2) {
        if (!args[1].isString()) {
            ctx.setError("join() separator must be a string.");
            return Value::makeNull();
        }
        sep = args[1].asString();
    }
    std::string out;
    std::size_t checkedCapacity = 0;
    const auto& vec = *args[0].asArray();
    for (std::size_t i = 0; i < vec.size(); ++i) {
        std::string piece = vec[i].toString();
        std::size_t sepBytes = i > 0 ? sep.size() : 0;
        if (piece.size() > std::numeric_limits<std::size_t>::max() - sepBytes) {
            ctx.setError("Memory allocation limit exceeded.");
            return Value::makeNull();
        }
        std::size_t addBytes = piece.size() + sepBytes;
        if (addBytes > std::numeric_limits<std::size_t>::max() - out.size()) {
            ctx.setError("Memory allocation limit exceeded.");
            return Value::makeNull();
        }
        std::size_t nextSize = out.size() + addBytes;
        if (nextSize > checkedCapacity) {
            if (!ctx.checkMemory(nextSize)) {
                if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
                return Value::makeNull();
            }
            std::size_t doubled = checkedCapacity <= std::numeric_limits<std::size_t>::max() / 2
                ? checkedCapacity * 2
                : nextSize;
            checkedCapacity = std::max<std::size_t>({nextSize, doubled, 64});
        }
        if (i > 0) out.append(sep);
        out.append(piece);
    }
    if (!out.empty() && !ctx.checkMemory(out.size())) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    return Value::makeString(std::move(out));
}

Value builtinSplit(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isString()) {
        ctx.setError("split() expects a string as its first argument.");
        return Value::makeNull();
    }
    const std::string& text = args[0].asString();
    if (args.size() >= 2 && !args[1].isString()) {
        ctx.setError("split() delimiter must be a string.");
        return Value::makeNull();
    }

    ArrayPtr out = ctx.makeArray(0);
    if (!out) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }

    auto appendPiece = [&out, &ctx](std::string piece) -> bool {
        if (out->size() == out->capacity()) {
            std::size_t currentCap = out->capacity();
            std::size_t nextCap = currentCap == 0
                ? 4
                : (currentCap <= std::numeric_limits<std::size_t>::max() / 2 ? currentCap * 2 : currentCap + 1);
            std::size_t extraElems = nextCap > currentCap ? (nextCap - currentCap) : 1;
            if (extraElems > std::numeric_limits<std::size_t>::max() / sizeof(Value) ||
                !ctx.checkMemory(extraElems * sizeof(Value))) {
                if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
                return false;
            }
        }
        if (!ctx.checkMemory(piece.size())) {
            if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
            return false;
        }
        out->push_back(Value::makeString(std::move(piece)));
        return true;
    };

    if (args.size() == 1) {
        std::istringstream iss(text);
        std::string word;
        while (iss >> word) {
            if (!appendPiece(std::move(word))) {
                return Value::makeNull();
            }
        }
        return Value::makeArray(std::move(out));
    }

    const std::string& delim = args[1].asString();
    if (delim.empty()) {
        for (std::string& ch : utf8SplitChars(text)) {
            if (!appendPiece(std::move(ch))) {
                return Value::makeNull();
            }
        }
        return Value::makeArray(std::move(out));
    }

    std::size_t start = 0;
    while (true) {
        std::size_t pos = text.find(delim, start);
        if (pos == std::string::npos) {
            if (!appendPiece(text.substr(start))) {
                return Value::makeNull();
            }
            break;
        }
        if (!appendPiece(text.substr(start, pos - start))) {
            return Value::makeNull();
        }
        start = pos + delim.size();
    }
    return Value::makeArray(std::move(out));
}

Value builtinReverse(const std::vector<Value>& args, NativeContext& ctx) {
    if (args[0].isArray()) {
        const auto& src = *args[0].asArray();
        ArrayPtr copy = ctx.makeArray(src.size());
        if (!copy) {
            if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
            return Value::makeNull();
        }
        copy->assign(src.rbegin(), src.rend());
        return Value::makeArray(std::move(copy));
    }
    if (args[0].isString()) {
        const auto& src = args[0].asString();
        if (!ctx.checkMemory(src.size())) {
            if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
            return Value::makeNull();
        }
        return Value::makeString(utf8Reverse(src));
    }
    ctx.setError("reverse() expects an array or string, got '" + args[0].typeName() + "'.");
    return Value::makeNull();
}

Value builtinRange(const std::vector<Value>& args, NativeContext& ctx) {
    for (const auto& arg : args) {
        if (!arg.isInt()) {
            ctx.setError("range() arguments must be integers.");
            return Value::makeNull();
        }
    }
    std::int64_t start = 0;
    std::int64_t end = 0;
    std::int64_t step = 1;
    if (args.size() == 1) {
        end = args[0].asInt();
    } else if (args.size() == 2) {
        start = args[0].asInt();
        end = args[1].asInt();
    } else {
        start = args[0].asInt();
        end = args[1].asInt();
        step = args[2].asInt();
    }
    if (step == 0) {
        ctx.setError("range() step cannot be zero.");
        return Value::makeNull();
    }

    std::size_t expectedCount = 0;
    if (step > 0 && start < end) {
        std::uint64_t span = static_cast<std::uint64_t>(end) - static_cast<std::uint64_t>(start);
        std::uint64_t stepU = static_cast<std::uint64_t>(step);
        std::uint64_t countU = (span - 1) / stepU + 1;
        if (countU > 1000000ULL) {
            ctx.setError("range() exceeded maximum size (1,000,000 elements).");
            return Value::makeNull();
        }
        expectedCount = static_cast<std::size_t>(countU);
    } else if (step < 0 && start > end) {
        std::uint64_t span = static_cast<std::uint64_t>(start) - static_cast<std::uint64_t>(end);
        std::uint64_t stepU = static_cast<std::uint64_t>(-(step + 1)) + 1ULL;
        std::uint64_t countU = (span - 1) / stepU + 1;
        if (countU > 1000000ULL) {
            ctx.setError("range() exceeded maximum size (1,000,000 elements).");
            return Value::makeNull();
        }
        expectedCount = static_cast<std::size_t>(countU);
    }

    ArrayPtr out = ctx.makeArray(expectedCount);
    if (!out) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }

    if (step > 0) {
        for (std::int64_t i = start; i < end; ) {
            if (out->size() >= 1000000) {
                ctx.setError("range() exceeded maximum size (1,000,000 elements).");
                return Value::makeNull();
            }
            out->push_back(Value::makeInt(i));
            if (i > std::numeric_limits<std::int64_t>::max() - step) {
                break;
            }
            i += step;
        }
    } else {
        for (std::int64_t i = start; i > end; ) {
            if (out->size() >= 1000000) {
                ctx.setError("range() exceeded maximum size (1,000,000 elements).");
                return Value::makeNull();
            }
            out->push_back(Value::makeInt(i));
            if (i < std::numeric_limits<std::int64_t>::min() - step) {
                break;
            }
            i += step;
        }
    }
    return Value::makeArray(std::move(out));
}

Value builtinUpper(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isString()) {
        ctx.setError("upper() expects a string.");
        return Value::makeNull();
    }
    std::string s = args[0].asString();
    if (!ctx.checkMemory(s.size())) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    for (char& c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return Value::makeString(std::move(s));
}

Value builtinLower(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isString()) {
        ctx.setError("lower() expects a string.");
        return Value::makeNull();
    }
    std::string s = args[0].asString();
    if (!ctx.checkMemory(s.size())) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return Value::makeString(std::move(s));
}

Value builtinTrim(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isString()) {
        ctx.setError("trim() expects a string.");
        return Value::makeNull();
    }
    std::string s = trimCopy(args[0].asString());
    if (!ctx.checkMemory(s.size())) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    return Value::makeString(std::move(s));
}

Value builtinReplace(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isString() || !args[1].isString() || !args[2].isString()) {
        ctx.setError("replace() expects three string arguments.");
        return Value::makeNull();
    }
    std::string s = args[0].asString();
    const std::string& from = args[1].asString();
    const std::string& to = args[2].asString();
    if (!ctx.checkMemory(s.size())) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    if (from.empty()) {
        return Value::makeString(std::move(s));
    }
    std::size_t checkedCapacity = std::max<std::size_t>(s.size(), 64);
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        std::size_t growth = (to.size() > from.size()) ? (to.size() - from.size()) : 0;
        if (growth > 0) {
            if (growth > std::numeric_limits<std::size_t>::max() - s.size()) {
                ctx.setError("Memory allocation limit exceeded.");
                return Value::makeNull();
            }
            std::size_t nextSize = s.size() + growth;
            if (nextSize > checkedCapacity) {
                if (!ctx.checkMemory(nextSize)) {
                    if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
                    return Value::makeNull();
                }
                std::size_t doubled = checkedCapacity <= std::numeric_limits<std::size_t>::max() / 2
                    ? checkedCapacity * 2
                    : nextSize;
                checkedCapacity = std::max(nextSize, doubled);
            }
        }
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    if (s.size() > args[0].asString().size() && !ctx.checkMemory(s.size())) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    return Value::makeString(std::move(s));
}

Value builtinAbs(const std::vector<Value>& args, NativeContext& ctx) {
    if (args[0].isInt()) {
        std::int64_t val = args[0].asInt();
        if (val == std::numeric_limits<std::int64_t>::min()) {
            ctx.setError("abs() integer overflow for minimum 64-bit integer.");
            return Value::makeNull();
        }
        return Value::makeInt(val < 0 ? -val : val);
    }
    if (args[0].isFloat()) {
        return Value::makeFloat(std::fabs(args[0].asFloat()));
    }
    ctx.setError("abs() expects a numeric argument.");
    return Value::makeNull();
}

Value builtinMin(const std::vector<Value>& args, NativeContext& ctx) {
    for (const auto& a : args) {
        if (!a.isNumber()) {
            ctx.setError("min() expects numeric arguments.");
            return Value::makeNull();
        }
    }
    Value best = args[0];
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i].asNumber() < best.asNumber()) {
            best = args[i];
        }
    }
    return best;
}

Value builtinMax(const std::vector<Value>& args, NativeContext& ctx) {
    for (const auto& a : args) {
        if (!a.isNumber()) {
            ctx.setError("max() expects numeric arguments.");
            return Value::makeNull();
        }
    }
    Value best = args[0];
    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i].asNumber() > best.asNumber()) {
            best = args[i];
        }
    }
    return best;
}

Value builtinFloor(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isNumber()) {
        ctx.setError("floor() expects a numeric argument.");
        return Value::makeNull();
    }
    if (args[0].isInt()) {
        return args[0];
    }
    std::int64_t out = 0;
    if (!tryDoubleToInt64(std::floor(args[0].asFloat()), out)) {
        ctx.setError("floor() result is out of 64-bit int range or not finite.");
        return Value::makeNull();
    }
    return Value::makeInt(out);
}

Value builtinCeil(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isNumber()) {
        ctx.setError("ceil() expects a numeric argument.");
        return Value::makeNull();
    }
    if (args[0].isInt()) {
        return args[0];
    }
    std::int64_t out = 0;
    if (!tryDoubleToInt64(std::ceil(args[0].asFloat()), out)) {
        ctx.setError("ceil() result is out of 64-bit int range or not finite.");
        return Value::makeNull();
    }
    return Value::makeInt(out);
}

Value builtinRound(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isNumber()) {
        ctx.setError("round() expects a numeric argument.");
        return Value::makeNull();
    }
    if (args[0].isInt()) {
        return args[0];
    }
    std::int64_t out = 0;
    if (!tryDoubleToInt64(std::round(args[0].asFloat()), out)) {
        ctx.setError("round() result is out of 64-bit int range or not finite.");
        return Value::makeNull();
    }
    return Value::makeInt(out);
}

Value builtinSqrt(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isNumber()) {
        ctx.setError("sqrt() expects a numeric argument.");
        return Value::makeNull();
    }
    double val = args[0].asNumber();
    if (val < 0.0) {
        ctx.setError("sqrt() domain error: argument must be non-negative.");
        return Value::makeNull();
    }
    return Value::makeFloat(std::sqrt(val));
}

Value builtinPow(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isNumber() || !args[1].isNumber()) {
        ctx.setError("pow() expects two numeric arguments.");
        return Value::makeNull();
    }
    if (args[0].isInt() && args[1].isInt() && args[1].asInt() >= 0) {
        std::int64_t base = args[0].asInt();
        std::int64_t exp = args[1].asInt();
        if (exp == 0) {
            return Value::makeInt(1);
        }
        if (base == 0) {
            return Value::makeInt(0);
        }
        if (base == 1) {
            return Value::makeInt(1);
        }
        if (base == -1) {
            return Value::makeInt((exp % 2 == 0) ? 1 : -1);
        }
        std::int64_t res = 1;
        bool overflow = false;
        for (std::int64_t i = 0; i < exp; ++i) {
            std::int64_t nextRes = 0;
            if (!checkedMul(res, base, nextRes)) {
                overflow = true;
                break;
            }
            res = nextRes;
        }
        if (!overflow) {
            return Value::makeInt(res);
        }
    }
    return Value::makeFloat(std::pow(args[0].asNumber(), args[1].asNumber()));
}

Value builtinClock(const std::vector<Value>&, NativeContext&) {
    static const auto start = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    std::chrono::duration<double> diff = now - start;
    return Value::makeFloat(diff.count());
}

Value builtinAssert(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isTruthy()) {
        std::string msg = args.size() >= 2 ? args[1].toString() : "Assertion failed.";
        ctx.setError(std::move(msg));
    }
    return Value::makeNull();
}

Value builtinByteLen(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isString()) {
        ctx.setError("byte_len() expects a string, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    return Value::makeInt(static_cast<std::int64_t>(args[0].asString().size()));
}

Value builtinOrd(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isString()) {
        ctx.setError("ord() expects a string, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    const std::string& s = args[0].asString();
    if (s.empty()) {
        ctx.setError("ord() expects a non-empty string.");
        return Value::makeNull();
    }
    std::uint32_t cp = 0;
    std::size_t byteLen = 0;
    if (!utf8NextCodepoint(s, 0, cp, byteLen)) {
        ctx.setError("ord() encountered an invalid UTF-8 sequence.");
        return Value::makeNull();
    }
    return Value::makeInt(static_cast<std::int64_t>(cp));
}

Value builtinChr(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isInt()) {
        ctx.setError("chr() expects an integer codepoint, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    std::int64_t val = args[0].asInt();
    if (val < 0 || val > 0x10FFFF) {
        ctx.setError("chr() codepoint out of valid Unicode range (0..0x10FFFF).");
        return Value::makeNull();
    }
    std::string encoded;
    if (!utf8EncodeCodepoint(static_cast<std::uint32_t>(val), encoded)) {
        ctx.setError("chr() codepoint cannot be a UTF-16 surrogate (0xD800..0xDFFF).");
        return Value::makeNull();
    }
    if (!ctx.checkMemory(encoded.size())) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    return Value::makeString(std::move(encoded));
}

Value builtinIsValidUtf8(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isString()) {
        ctx.setError("is_valid_utf8() expects a string, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    return Value::makeBool(utf8IsValid(args[0].asString()));
}

Value builtinHas(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isDict()) {
        ctx.setError("has() expects a dict as its first argument, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    DictKey dk;
    std::string err;
    if (!DictKey::fromValue(args[1], dk, err)) {
        ctx.setError(err);
        return Value::makeNull();
    }
    return Value::makeBool(args[0].asDict()->contains(dk));
}

Value builtinGet(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isDict()) {
        ctx.setError("get() expects a dict as its first argument, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    DictKey dk;
    std::string err;
    if (!DictKey::fromValue(args[1], dk, err)) {
        ctx.setError(err);
        return Value::makeNull();
    }
    const Value* found = args[0].asDict()->find(dk);
    if (found) {
        return *found;
    }
    return args.size() >= 3 ? args[2] : Value::makeNull();
}

Value builtinRemove(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isDict()) {
        ctx.setError("remove() expects a dict as its first argument, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    DictKey dk;
    std::string err;
    if (!DictKey::fromValue(args[1], dk, err)) {
        ctx.setError(err);
        return Value::makeNull();
    }
    return Value::makeBool(args[0].asDict()->remove(dk));
}

Value builtinKeys(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isDict()) {
        ctx.setError("keys() expects a dict, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    const auto& entries = args[0].asDict()->entries;
    ArrayPtr out = ctx.makeArray(entries.size());
    if (!out) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    for (const auto& entry : entries) {
        out->push_back(entry.first);
    }
    return Value::makeArray(std::move(out));
}

Value builtinValues(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isDict()) {
        ctx.setError("values() expects a dict, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    const auto& entries = args[0].asDict()->entries;
    ArrayPtr out = ctx.makeArray(entries.size());
    if (!out) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    for (const auto& entry : entries) {
        out->push_back(entry.second);
    }
    return Value::makeArray(std::move(out));
}

Value builtinEntries(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isDict()) {
        ctx.setError("entries() expects a dict, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    const auto& entries = args[0].asDict()->entries;
    ArrayPtr out = ctx.makeArray(entries.size());
    if (!out) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }
    for (const auto& entry : entries) {
        ArrayPtr pair = ctx.makeArray(2);
        if (!pair) {
            if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
            return Value::makeNull();
        }
        pair->push_back(entry.first);
        pair->push_back(entry.second);
        out->push_back(Value::makeArray(std::move(pair)));
    }
    return Value::makeArray(std::move(out));
}

Value builtinMap(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isArray()) {
        ctx.setError("map() expects an array as its first argument, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    if (!args[1].isCallable()) {
        ctx.setError("map() expects a callable as its second argument, got '" + args[1].typeName() + "'.");
        return Value::makeNull();
    }

    const std::vector<Value>& items = ctx.pinValues(*args[0].asArray());
    if (ctx.hasError()) {
        return Value::makeNull();
    }
    const Value& fn = args[1];
    std::size_t minArgs = 0;
    std::size_t maxArgs = 0;
    bool passIndex = fn.isFunction() && ctx.getCallableArity(fn, minArgs, maxArgs) && minArgs == 2 && maxArgs >= 2;

    ArrayPtr out = ctx.makeArray(items.size());
    if (!out) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }

    for (std::size_t i = 0; i < items.size(); ++i) {
        std::vector<Value> callArgs;
        callArgs.reserve(passIndex ? 2 : 1);
        callArgs.push_back(items[i]);
        if (passIndex) {
            callArgs.push_back(Value::makeInt(static_cast<std::int64_t>(i)));
        }
        Value mapped;
        if (!ctx.callValue(fn, std::move(callArgs), mapped)) {
            return Value::makeNull();
        }
        out->push_back(std::move(mapped));
    }
    return Value::makeArray(std::move(out));
}

Value builtinFilter(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isArray()) {
        ctx.setError("filter() expects an array as its first argument, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    if (!args[1].isCallable()) {
        ctx.setError("filter() expects a callable as its second argument, got '" + args[1].typeName() + "'.");
        return Value::makeNull();
    }

    const std::vector<Value>& items = ctx.pinValues(*args[0].asArray());
    if (ctx.hasError()) {
        return Value::makeNull();
    }
    const Value& fn = args[1];
    std::size_t minArgs = 0;
    std::size_t maxArgs = 0;
    bool passIndex = fn.isFunction() && ctx.getCallableArity(fn, minArgs, maxArgs) && minArgs == 2 && maxArgs >= 2;

    ArrayPtr out = ctx.makeArray(0);
    if (!out) {
        if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
        return Value::makeNull();
    }

    for (std::size_t i = 0; i < items.size(); ++i) {
        std::vector<Value> callArgs;
        callArgs.reserve(passIndex ? 2 : 1);
        callArgs.push_back(items[i]);
        if (passIndex) {
            callArgs.push_back(Value::makeInt(static_cast<std::int64_t>(i)));
        }
        Value pred;
        if (!ctx.callValue(fn, std::move(callArgs), pred)) {
            return Value::makeNull();
        }
        if (pred.isTruthy()) {
            if (out->size() == out->capacity()) {
                std::size_t currentCap = out->capacity();
                std::size_t nextCap = currentCap == 0
                    ? 4
                    : (currentCap <= std::numeric_limits<std::size_t>::max() / 2 ? currentCap * 2 : currentCap + 1);
                std::size_t extraElems = nextCap > currentCap ? (nextCap - currentCap) : 1;
                if (extraElems > std::numeric_limits<std::size_t>::max() / sizeof(Value) ||
                    !ctx.checkMemory(extraElems * sizeof(Value))) {
                    if (!ctx.hasError()) ctx.setError("Memory allocation limit exceeded.");
                    return Value::makeNull();
                }
            }
            out->push_back(items[i]);
        }
    }
    return Value::makeArray(std::move(out));
}

Value builtinReduce(const std::vector<Value>& args, NativeContext& ctx) {
    if (!args[0].isArray()) {
        ctx.setError("reduce() expects an array as its first argument, got '" + args[0].typeName() + "'.");
        return Value::makeNull();
    }
    if (!args[1].isCallable()) {
        ctx.setError("reduce() expects a callable as its second argument, got '" + args[1].typeName() + "'.");
        return Value::makeNull();
    }

    const std::vector<Value>& items = ctx.pinValues(*args[0].asArray());
    if (ctx.hasError()) {
        return Value::makeNull();
    }
    const Value& fn = args[1];
    std::size_t minArgs = 0;
    std::size_t maxArgs = 0;
    bool passIndex = fn.isFunction() && ctx.getCallableArity(fn, minArgs, maxArgs) && minArgs == 3 && maxArgs >= 3;

    std::size_t startIndex = 0;
    Value acc;
    if (args.size() >= 3) {
        acc = args[2];
    } else {
        if (items.empty()) {
            ctx.setError("reduce() of empty array with no initial value.");
            return Value::makeNull();
        }
        acc = items[0];
        startIndex = 1;
    }

    for (std::size_t i = startIndex; i < items.size(); ++i) {
        std::vector<Value> callArgs;
        callArgs.reserve(passIndex ? 3 : 2);
        callArgs.push_back(acc);
        callArgs.push_back(items[i]);
        if (passIndex) {
            callArgs.push_back(Value::makeInt(static_cast<std::int64_t>(i)));
        }
        Value nextAcc;
        if (!ctx.callValue(fn, std::move(callArgs), nextAcc)) {
            return Value::makeNull();
        }
        acc = std::move(nextAcc);
    }
    return acc;
}

} // namespace

namespace {

struct StdLibRegistry {
    std::vector<BuiltinSpec> allBuiltins;
    std::vector<StdModuleSpec> modules;
    std::size_t globalCount = 0;

    StdLibRegistry() {
        allBuiltins = {
            {"say",           0, StdLib::kVariadic, builtinSay},
            {"print",         0, StdLib::kVariadic, builtinPrint},
            {"ask",           0, 1,                 builtinAsk},
            {"type",          1, 1,                 builtinType},
            {"to_int",        1, 1,                 builtinToInt},
            {"to_float",      1, 1,                 builtinToFloat},
            {"to_str",        1, 1,                 builtinToStr},
            {"to_bool",       1, 1,                 builtinToBool},
            {"len",           1, 1,                 builtinLen},
            {"push",          2, 2,                 builtinPush},
            {"pop",           1, 1,                 builtinPop},
            {"slice",         2, 3,                 builtinSlice},
            {"contains",      2, 2,                 builtinContains},
            {"join",          1, 2,                 builtinJoin},
            {"split",         1, 2,                 builtinSplit},
            {"reverse",       1, 1,                 builtinReverse},
            {"range",         1, 3,                 builtinRange},
            {"upper",         1, 1,                 builtinUpper},
            {"lower",         1, 1,                 builtinLower},
            {"trim",          1, 1,                 builtinTrim},
            {"replace",       3, 3,                 builtinReplace},
            {"abs",           1, 1,                 builtinAbs},
            {"min",           1, StdLib::kVariadic, builtinMin},
            {"max",           1, StdLib::kVariadic, builtinMax},
            {"floor",         1, 1,                 builtinFloor},
            {"ceil",          1, 1,                 builtinCeil},
            {"round",         1, 1,                 builtinRound},
            {"sqrt",          1, 1,                 builtinSqrt},
            {"pow",           2, 2,                 builtinPow},
            {"clock",         0, 0,                 builtinClock},
            {"assert",        1, 2,                 builtinAssert},
            {"byte_len",      1, 1,                 builtinByteLen},
            {"ord",           1, 1,                 builtinOrd},
            {"chr",           1, 1,                 builtinChr},
            {"is_valid_utf8", 1, 1,                 builtinIsValidUtf8},
            {"has",           2, 2,                 builtinHas},
            {"get",           2, 3,                 builtinGet},
            {"remove",        2, 2,                 builtinRemove},
            {"keys",          1, 1,                 builtinKeys},
            {"values",        1, 1,                 builtinValues},
            {"entries",       1, 1,                 builtinEntries},
            {"map",           2, 2,                 builtinMap},
            {"filter",        2, 2,                 builtinFilter},
            {"reduce",        2, 3,                 builtinReduce}
        };
        globalCount = allBuiltins.size();
        appendExtendedStdLib(allBuiltins, modules, globalCount);
    }
};

const StdLibRegistry& registry() {
    static const StdLibRegistry reg;
    return reg;
}

} // namespace

const std::vector<BuiltinSpec>& StdLib::builtins() {
    return registry().allBuiltins;
}

std::size_t StdLib::globalBuiltinCount() {
    return registry().globalCount;
}

int StdLib::findBuiltinIndex(const std::string& name) {
    const auto& reg = registry();
    for (std::size_t i = 0; i < reg.globalCount; ++i) {
        if (reg.allBuiltins[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const std::vector<StdModuleSpec>& StdLib::stdModules() {
    return registry().modules;
}

const StdModuleSpec* StdLib::findStdModule(const std::string& name) {
    const auto& mods = registry().modules;
    for (const auto& m : mods) {
        if (m.name == name) {
            return &m;
        }
    }
    return nullptr;
}

} // namespace muz
