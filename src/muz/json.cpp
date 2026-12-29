#include "muz/json.hpp"

#include "muz/utf8.hpp"

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <sstream>
#include <unordered_set>

namespace muz {

namespace {

bool isValidJsonCodepoint(std::uint32_t cp) noexcept {
    return cp <= 0x10FFFFu && !(cp >= 0xD800u && cp <= 0xDFFFu);
}

class JsonParser {
public:
    JsonParser(const std::string& input,
               const JsonLimits& limits,
               const JsonAllocators& allocators,
               std::string& outError)
        : input_(input),
          limits_(limits),
          allocators_(allocators),
          error_(outError) {}

    bool parse(Value& out) {
        if (limits_.maxBytes > 0 && input_.size() > limits_.maxBytes) {
            error_ = "JSON input exceeds maximum allowed size (" +
                     std::to_string(limits_.maxBytes) + " bytes).";
            return false;
        }
        skipWhitespace();
        if (pos_ >= input_.size()) {
            error_ = "Unexpected end of JSON input.";
            return false;
        }
        if (!parseValue(out, 0)) {
            return false;
        }
        skipWhitespace();
        if (pos_ < input_.size()) {
            error_ = "Unexpected trailing character at offset " + std::to_string(pos_) + ".";
            return false;
        }
        return true;
    }

private:
    void skipWhitespace() noexcept {
        while (pos_ < input_.size()) {
            char c = input_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parseValue(Value& out, std::size_t depth) {
        skipWhitespace();
        if (pos_ >= input_.size()) {
            error_ = "Unexpected end of JSON input at offset " + std::to_string(pos_) + ".";
            return false;
        }
        char c = input_[pos_];
        switch (c) {
            case 'n': return parseLiteral("null", Value::makeNull(), out);
            case 't': return parseLiteral("true", Value::makeBool(true), out);
            case 'f': return parseLiteral("false", Value::makeBool(false), out);
            case '"': {
                std::string s;
                if (!parseString(s)) return false;
                if (allocators_.checkMemory && !allocators_.checkMemory(s.size())) {
                    error_ = "Memory allocation limit exceeded while parsing JSON string.";
                    return false;
                }
                out = Value::makeString(std::move(s));
                return true;
            }
            case '[': return parseArray(out, depth + 1);
            case '{': return parseObject(out, depth + 1);
            default:
                if (c == '-' || (c >= '0' && c <= '9')) {
                    return parseNumber(out);
                }
                error_ = "Invalid JSON token at offset " + std::to_string(pos_) + ".";
                return false;
        }
    }

    bool parseLiteral(const char* lit, Value val, Value& out) {
        std::size_t i = 0;
        while (lit[i] != '\0') {
            if (pos_ + i >= input_.size() || input_[pos_ + i] != lit[i]) {
                error_ = std::string("Invalid JSON literal at offset ") + std::to_string(pos_) + ".";
                return false;
            }
            ++i;
        }
        pos_ += i;
        out = std::move(val);
        return true;
    }

    bool parseHex4(std::uint32_t& out) {
        if (pos_ + 4 > input_.size()) {
            error_ = "Incomplete Unicode escape in JSON string at offset " + std::to_string(pos_) + ".";
            return false;
        }
        std::uint32_t val = 0;
        for (int i = 0; i < 4; ++i) {
            char c = input_[pos_++];
            val <<= 4;
            if (c >= '0' && c <= '9') val |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') val |= static_cast<std::uint32_t>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') val |= static_cast<std::uint32_t>(10 + (c - 'A'));
            else {
                error_ = "Invalid hex digit in JSON Unicode escape at offset " + std::to_string(pos_ - 1) + ".";
                return false;
            }
        }
        out = val;
        return true;
    }

    bool parseString(std::string& out) {
        if (pos_ >= input_.size() || input_[pos_] != '"') {
            error_ = "Expected '\"' at offset " + std::to_string(pos_) + ".";
            return false;
        }
        std::size_t startPos = pos_++;
        out.clear();

        while (pos_ < input_.size()) {
            unsigned char ch = static_cast<unsigned char>(input_[pos_++]);
            if (ch == '"') {
                return true;
            }
            if (ch < 0x20) {
                error_ = "Unescaped control character in JSON string at offset " +
                         std::to_string(pos_ - 1) + ".";
                return false;
            }
            if (ch != '\\') {
                out.push_back(static_cast<char>(ch));
                continue;
            }
            if (pos_ >= input_.size()) {
                error_ = "Unterminated escape sequence in JSON string at offset " +
                         std::to_string(pos_) + ".";
                return false;
            }
            char esc = input_[pos_++];
            switch (esc) {
                case '"':  out.push_back('"');  break;
                case '\\': out.push_back('\\'); break;
                case '/':  out.push_back('/');  break;
                case 'b':  out.push_back('\b'); break;
                case 'f':  out.push_back('\f'); break;
                case 'n':  out.push_back('\n'); break;
                case 'r':  out.push_back('\r'); break;
                case 't':  out.push_back('\t'); break;
                case 'u': {
                    std::uint32_t cp = 0;
                    if (!parseHex4(cp)) return false;
                    if (cp >= 0xD800u && cp <= 0xDBFFu) {
                        if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u') {
                            error_ = "Unpaired UTF-16 high surrogate in JSON string at offset " +
                                     std::to_string(pos_) + ".";
                            return false;
                        }
                        pos_ += 2;
                        std::uint32_t low = 0;
                        if (!parseHex4(low)) return false;
                        if (low < 0xDC00u || low > 0xDFFFu) {
                            error_ = "Invalid UTF-16 low surrogate in JSON string at offset " +
                                     std::to_string(pos_) + ".";
                            return false;
                        }
                        cp = 0x10000u + (((cp - 0xD800u) << 10) | (low - 0xDC00u));
                    } else if (cp >= 0xDC00u && cp <= 0xDFFFu) {
                        error_ = "Unexpected UTF-16 low surrogate in JSON string at offset " +
                                 std::to_string(pos_) + ".";
                        return false;
                    }
                    if (!isValidJsonCodepoint(cp)) {
                        error_ = "Invalid Unicode codepoint in JSON string.";
                        return false;
                    }
                    utf8EncodeCodepoint(cp, out);
                    break;
                }
                default:
                    error_ = "Invalid escape sequence '\\" + std::string(1, esc) +
                             "' in JSON string at offset " + std::to_string(pos_ - 1) + ".";
                    return false;
            }
        }
        error_ = "Unterminated JSON string starting at offset " + std::to_string(startPos) + ".";
        return false;
    }

    bool parseNumber(Value& out) {
        std::size_t start = pos_;
        bool isFloat = false;

        if (input_[pos_] == '-') {
            ++pos_;
            if (pos_ >= input_.size()) {
                error_ = "Invalid JSON number at offset " + std::to_string(start) + ".";
                return false;
            }
        }
        if (input_[pos_] == '0') {
            ++pos_;
            if (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                error_ = "Leading zeros are not allowed in JSON numbers at offset " +
                         std::to_string(start) + ".";
                return false;
            }
        } else if (input_[pos_] >= '1' && input_[pos_] <= '9') {
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        } else {
            error_ = "Invalid JSON number at offset " + std::to_string(start) + ".";
            return false;
        }

        if (pos_ < input_.size() && input_[pos_] == '.') {
            isFloat = true;
            ++pos_;
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                error_ = "Invalid fractional part in JSON number at offset " +
                         std::to_string(start) + ".";
                return false;
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        }

        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            isFloat = true;
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) {
                ++pos_;
            }
            if (pos_ >= input_.size() || input_[pos_] < '0' || input_[pos_] > '9') {
                error_ = "Invalid exponent in JSON number at offset " +
                         std::to_string(start) + ".";
                return false;
            }
            while (pos_ < input_.size() && input_[pos_] >= '0' && input_[pos_] <= '9') {
                ++pos_;
            }
        }

        std::string numStr = input_.substr(start, pos_ - start);
        if (!isFloat) {
            errno = 0;
            char* endPtr = nullptr;
            long long iv = std::strtoll(numStr.c_str(), &endPtr, 10);
            if (errno == 0 && endPtr != numStr.c_str() && *endPtr == '\0') {
                out = Value::makeInt(static_cast<std::int64_t>(iv));
                return true;
            }
            // Fall through to double if outside int64_t range (valid per JSON RFC 8259)
        }
        errno = 0;
        char* endPtr = nullptr;
        double dv = std::strtod(numStr.c_str(), &endPtr);
        if (endPtr == numStr.c_str() || *endPtr != '\0' || !std::isfinite(dv) ||
            (errno == ERANGE && dv != 0.0 && std::fabs(dv) > 1.0)) {
            error_ = "JSON number out of range: '" + numStr + "'.";
            return false;
        }
        out = Value::makeFloat(dv);
        return true;
    }

    bool parseArray(Value& out, std::size_t depth) {
        if (limits_.maxDepth > 0 && depth > limits_.maxDepth) {
            error_ = "JSON maximum nesting depth exceeded (limit: " +
                     std::to_string(limits_.maxDepth) + ").";
            return false;
        }
        ++pos_; // '['
        ArrayPtr arr = allocators_.makeArray ? allocators_.makeArray(0) : std::make_shared<ArrayData>();
        if (!arr) {
            error_ = "Memory allocation limit exceeded while parsing JSON array.";
            return false;
        }
        skipWhitespace();
        if (pos_ < input_.size() && input_[pos_] == ']') {
            ++pos_;
            out = Value::makeArray(std::move(arr));
            return true;
        }
        while (true) {
            Value elem;
            if (!parseValue(elem, depth)) return false;
            if (allocators_.checkMemory && !allocators_.checkMemory(sizeof(Value))) {
                error_ = "Memory allocation limit exceeded while parsing JSON array.";
                return false;
            }
            arr->push_back(std::move(elem));
            skipWhitespace();
            if (pos_ >= input_.size()) {
                error_ = "Unterminated JSON array.";
                return false;
            }
            if (input_[pos_] == ']') {
                ++pos_;
                out = Value::makeArray(std::move(arr));
                return true;
            }
            if (input_[pos_] != ',') {
                error_ = "Expected ',' or ']' in JSON array at offset " + std::to_string(pos_) + ".";
                return false;
            }
            ++pos_;
            skipWhitespace();
            if (pos_ < input_.size() && input_[pos_] == ']') {
                error_ = "Trailing comma is not allowed in JSON array at offset " +
                         std::to_string(pos_) + ".";
                return false;
            }
        }
    }

    bool parseObject(Value& out, std::size_t depth) {
        if (limits_.maxDepth > 0 && depth > limits_.maxDepth) {
            error_ = "JSON maximum nesting depth exceeded (limit: " +
                     std::to_string(limits_.maxDepth) + ").";
            return false;
        }
        ++pos_; // '{'
        DictPtr dict = allocators_.makeDict ? allocators_.makeDict() : std::make_shared<DictData>();
        if (!dict) {
            error_ = "Memory allocation limit exceeded while parsing JSON object.";
            return false;
        }
        skipWhitespace();
        if (pos_ < input_.size() && input_[pos_] == '}') {
            ++pos_;
            out = Value::makeDict(std::move(dict));
            return true;
        }
        while (true) {
            skipWhitespace();
            if (pos_ >= input_.size() || input_[pos_] != '"') {
                error_ = "Expected string key in JSON object at offset " +
                         std::to_string(pos_) + ".";
                return false;
            }
            std::string keyStr;
            if (!parseString(keyStr)) return false;
            skipWhitespace();
            if (pos_ >= input_.size() || input_[pos_] != ':') {
                error_ = "Expected ':' after JSON object key at offset " +
                         std::to_string(pos_) + ".";
                return false;
            }
            ++pos_;
            Value val;
            if (!parseValue(val, depth)) return false;
            DictKey key;
            std::string keyErr;
            Value keyVal = Value::makeString(keyStr);
            if (!DictKey::fromValue(keyVal, key, keyErr)) {
                error_ = std::move(keyErr);
                return false;
            }
            if (allocators_.checkMemory && !allocators_.checkMemory(sizeof(Value) * 2 + keyStr.size() * 2 + 64)) {
                error_ = "Memory allocation limit exceeded while parsing JSON object.";
                return false;
            }
            dict->set(key, std::move(keyVal), std::move(val));
            skipWhitespace();
            if (pos_ >= input_.size()) {
                error_ = "Unterminated JSON object.";
                return false;
            }
            if (input_[pos_] == '}') {
                ++pos_;
                out = Value::makeDict(std::move(dict));
                return true;
            }
            if (input_[pos_] != ',') {
                error_ = "Expected ',' or '}' in JSON object at offset " + std::to_string(pos_) + ".";
                return false;
            }
            ++pos_;
            skipWhitespace();
            if (pos_ < input_.size() && input_[pos_] == '}') {
                error_ = "Trailing comma is not allowed in JSON object at offset " +
                         std::to_string(pos_) + ".";
                return false;
            }
        }
    }

    const std::string& input_;
    const JsonLimits& limits_;
    const JsonAllocators& allocators_;
    std::string& error_;
    std::size_t pos_ = 0;
};

class JsonSerializer {
public:
    JsonSerializer(bool pretty,
                   int indentSpaces,
                   const JsonLimits& limits,
                   std::string& outJson,
                   std::string& outError)
        : pretty_(pretty),
          indentSpaces_(indentSpaces < 0 ? 0 : (indentSpaces > 8 ? 8 : indentSpaces)),
          limits_(limits),
          out_(outJson),
          error_(outError) {}

    bool serialize(const Value& value) {
        out_.clear();
        if (!writeValue(value, 0)) {
            return false;
        }
        return checkSize();
    }

private:
    bool checkSize() {
        if (limits_.maxBytes > 0 && out_.size() > limits_.maxBytes) {
            error_ = "Serialized JSON exceeds maximum allowed size (" +
                     std::to_string(limits_.maxBytes) + " bytes).";
            return false;
        }
        return true;
    }

    void writeIndent(std::size_t depth) {
        if (!pretty_ || indentSpaces_ == 0) return;
        out_.append(depth * static_cast<std::size_t>(indentSpaces_), ' ');
    }

    void writeString(const std::string& s) {
        out_.push_back('"');
        for (unsigned char c : s) {
            switch (c) {
                case '"':  out_ += "\\\""; break;
                case '\\': out_ += "\\\\"; break;
                case '\b': out_ += "\\b";  break;
                case '\f': out_ += "\\f";  break;
                case '\n': out_ += "\\n";  break;
                case '\r': out_ += "\\r";  break;
                case '\t': out_ += "\\t";  break;
                default:
                    if (c < 0x20) {
                        static constexpr char kHex[] = "0123456789abcdef";
                        out_ += "\\u00";
                        out_.push_back(kHex[(c >> 4) & 0xF]);
                        out_.push_back(kHex[c & 0xF]);
                    } else {
                        out_.push_back(static_cast<char>(c));
                    }
                    break;
            }
        }
        out_.push_back('"');
    }

    bool writeValue(const Value& value, std::size_t depth) {
        if (!checkSize()) return false;
        switch (value.type) {
            case ValueType::Null:
                out_ += "null";
                return checkSize();
            case ValueType::Bool:
                out_ += value.asBool() ? "true" : "false";
                return checkSize();
            case ValueType::Int:
                out_ += std::to_string(value.asInt());
                return checkSize();
            case ValueType::Float: {
                double d = value.asFloat();
                if (!std::isfinite(d)) {
                    error_ = "Cannot serialize non-finite float (NaN or Infinity) to JSON.";
                    return false;
                }
                std::ostringstream oss;
                oss << std::setprecision(17) << d;
                out_ += oss.str();
                return checkSize();
            }
            case ValueType::String:
                if (!utf8IsValid(value.asString())) {
                    error_ = "Cannot serialize invalid UTF-8 string to JSON.";
                    return false;
                }
                writeString(value.asString());
                return checkSize();
            case ValueType::Array: {
                std::size_t nextDepth = depth + 1;
                if (limits_.maxDepth > 0 && nextDepth > limits_.maxDepth) {
                    error_ = "JSON maximum nesting depth exceeded (limit: " +
                             std::to_string(limits_.maxDepth) + ").";
                    return false;
                }
                const auto& arr = value.asArray();
                if (!arr) {
                    out_ += "null";
                    return true;
                }
                if (!activeContainers_.insert(arr.get()).second) {
                    error_ = "Cannot serialize cyclic array to JSON.";
                    return false;
                }
                out_.push_back('[');
                if (!arr->empty()) {
                    if (pretty_) out_.push_back('\n');
                    for (std::size_t i = 0; i < arr->size(); ++i) {
                        if (i > 0) {
                            out_.push_back(',');
                            if (pretty_) out_.push_back('\n');
                        }
                        if (pretty_) writeIndent(nextDepth);
                        if (!writeValue((*arr)[i], nextDepth)) {
                            activeContainers_.erase(arr.get());
                            return false;
                        }
                    }
                    if (pretty_) {
                        out_.push_back('\n');
                        writeIndent(depth);
                    }
                }
                out_.push_back(']');
                activeContainers_.erase(arr.get());
                return checkSize();
            }
            case ValueType::Dict: {
                std::size_t nextDepth = depth + 1;
                if (limits_.maxDepth > 0 && nextDepth > limits_.maxDepth) {
                    error_ = "JSON maximum nesting depth exceeded (limit: " +
                             std::to_string(limits_.maxDepth) + ").";
                    return false;
                }
                const auto& dict = value.asDict();
                if (!dict) {
                    out_ += "null";
                    return true;
                }
                if (!activeContainers_.insert(dict.get()).second) {
                    error_ = "Cannot serialize cyclic dictionary to JSON.";
                    return false;
                }
                out_.push_back('{');
                if (!dict->entries.empty()) {
                    if (pretty_) out_.push_back('\n');
                    for (std::size_t i = 0; i < dict->entries.size(); ++i) {
                        if (i > 0) {
                            out_.push_back(',');
                            if (pretty_) out_.push_back('\n');
                        }
                        const auto& entry = dict->entries[i];
                        if (!entry.first.isString()) {
                            activeContainers_.erase(dict.get());
                            error_ = "JSON object keys must be strings (got " +
                                     entry.first.typeName() + ").";
                            return false;
                        }
                        if (!utf8IsValid(entry.first.asString())) {
                            activeContainers_.erase(dict.get());
                            error_ = "Cannot serialize invalid UTF-8 dictionary key to JSON.";
                            return false;
                        }
                        if (pretty_) writeIndent(nextDepth);
                        writeString(entry.first.asString());
                        out_ += pretty_ ? ": " : ":";
                        if (!writeValue(entry.second, nextDepth)) {
                            activeContainers_.erase(dict.get());
                            return false;
                        }
                    }
                    if (pretty_) {
                        out_.push_back('\n');
                        writeIndent(depth);
                    }
                }
                out_.push_back('}');
                activeContainers_.erase(dict.get());
                return checkSize();
            }
            case ValueType::Function:
            case ValueType::NativeFunction:
            case ValueType::Tuple:
            case ValueType::Struct:
            case ValueType::EnumValue:
            case ValueType::BoundMethod:
            case ValueType::Range:
            case ValueType::Generator:
            case ValueType::Task:
            case ValueType::Unset:
                error_ = "Cannot serialize value of type '" + value.typeName() + "' to JSON.";
                return false;
        }
        error_ = "Unsupported value type for JSON serialization.";
        return false;
    }

    bool pretty_;
    int indentSpaces_;
    const JsonLimits& limits_;
    std::string& out_;
    std::string& error_;
    std::unordered_set<const void*> activeContainers_;
};

} // namespace

bool parseJson(const std::string& input,
               Value& outValue,
               std::string& outError,
               const JsonLimits& limits,
               const JsonAllocators& allocators) {
    outError.clear();
    if (!utf8IsValid(input)) {
        outError = "JSON input contains invalid UTF-8.";
        return false;
    }
    JsonParser parser(input, limits, allocators, outError);
    return parser.parse(outValue);
}

bool stringifyJson(const Value& value,
                   std::string& outJson,
                   std::string& outError,
                   bool pretty,
                   int indentSpaces,
                   const JsonLimits& limits) {
    outError.clear();
    JsonSerializer serializer(pretty, indentSpaces, limits, outJson, outError);
    return serializer.serialize(value);
}

} // namespace muz
