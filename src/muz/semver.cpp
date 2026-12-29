#include "muz/semver.hpp"

#include <array>
#include <cctype>
#include <cstring>
#include <limits>
#include <sstream>

namespace muz {

namespace {

bool parseUint(const std::string& s, std::uint64_t& out) noexcept {
    if (s.empty()) return false;
    std::uint64_t v = 0;
    constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        std::uint64_t d = static_cast<std::uint64_t>(c - '0');
        if (v > (kMax - d) / 10) return false;
        v = v * 10 + d;
    }
    out = v;
    return true;
}

bool isIdentChar(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '-';
}

bool isAllDigits(const std::string& s) noexcept {
    if (s.empty()) return false;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

std::vector<std::string> splitDot(const std::string& s) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        std::size_t dot = s.find('.', start);
        if (dot == std::string::npos) {
            parts.push_back(s.substr(start));
            break;
        }
        parts.push_back(s.substr(start, dot - start));
        start = dot + 1;
    }
    return parts;
}

int comparePrerelease(const std::string& a, const std::string& b) noexcept {
    if (a == b) return 0;
    if (a.empty()) return 1;  // release > prerelease
    if (b.empty()) return -1;

    auto pa = splitDot(a);
    auto pb = splitDot(b);
    std::size_t n = pa.size() < pb.size() ? pa.size() : pb.size();
    for (std::size_t i = 0; i < n; ++i) {
        if (pa[i] == pb[i]) continue;
        bool na = isAllDigits(pa[i]);
        bool nb = isAllDigits(pb[i]);
        if (na && nb) {
            std::uint64_t va = 0;
            std::uint64_t vb = 0;
            if (parseUint(pa[i], va) && parseUint(pb[i], vb)) {
                return va < vb ? -1 : 1;
            }
            if (pa[i].size() != pb[i].size()) {
                return pa[i].size() < pb[i].size() ? -1 : 1;
            }
        }
        if (na != nb) {
            return na ? -1 : 1; // numeric < non-numeric
        }
        return pa[i] < pb[i] ? -1 : 1;
    }
    if (pa.size() == pb.size()) return 0;
    return pa.size() < pb.size() ? -1 : 1;
}

std::string trimCopy(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool parsePartialSemVer(const std::string& raw,
                        SemVer& out,
                        bool& hasMinor,
                        bool& hasPatch,
                        std::string& outError) {
    std::string s = trimCopy(raw);
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    if (s.empty()) {
        outError = "Empty version string.";
        return false;
    }

    hasMinor = false;
    hasPatch = false;
    out = SemVer{};

    std::size_t plus = s.find('+');
    if (plus != std::string::npos) {
        out.build = s.substr(plus + 1);
        s = s.substr(0, plus);
    }
    std::size_t dash = s.find('-');
    if (dash != std::string::npos) {
        out.prerelease = s.substr(dash + 1);
        s = s.substr(0, dash);
    }

    auto nums = splitDot(s);
    if (nums.size() < 1 || nums.size() > 3) {
        outError = "Invalid version '" + raw + "'.";
        return false;
    }
    if (!parseUint(nums[0], out.major)) {
        outError = "Invalid major version in '" + raw + "'.";
        return false;
    }
    if (nums.size() >= 2) {
        if (nums[1] == "*" || nums[1] == "x" || nums[1] == "X") {
            hasMinor = false;
        } else {
            if (!parseUint(nums[1], out.minor)) {
                outError = "Invalid minor version in '" + raw + "'.";
                return false;
            }
            hasMinor = true;
        }
    }
    if (nums.size() == 3) {
        if (nums[2] == "*" || nums[2] == "x" || nums[2] == "X") {
            hasPatch = false;
        } else {
            if (!parseUint(nums[2], out.patch)) {
                outError = "Invalid patch version in '" + raw + "'.";
                return false;
            }
            hasPatch = true;
        }
    }
    return true;
}

inline std::uint32_t rotr(std::uint32_t x, std::uint32_t n) noexcept {
    return (x >> n) | (x << (32 - n));
}

} // namespace

std::string SemVer::toString() const {
    std::ostringstream oss;
    oss << major << '.' << minor << '.' << patch;
    if (!prerelease.empty()) oss << '-' << prerelease;
    if (!build.empty()) oss << '+' << build;
    return oss.str();
}

int SemVer::compare(const SemVer& other) const noexcept {
    if (major != other.major) return major < other.major ? -1 : 1;
    if (minor != other.minor) return minor < other.minor ? -1 : 1;
    if (patch != other.patch) return patch < other.patch ? -1 : 1;
    return comparePrerelease(prerelease, other.prerelease);
}

bool parseSemVer(const std::string& text, SemVer& outVersion, std::string& outError) {
    std::string s = trimCopy(text);
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(0, 1);
    if (s.empty()) {
        outError = "Version string must not be empty.";
        return false;
    }

    SemVer v;
    std::size_t plus = s.find('+');
    if (plus != std::string::npos) {
        v.build = s.substr(plus + 1);
        s = s.substr(0, plus);
        if (v.build.empty()) {
            outError = "Empty build metadata in version '" + text + "'.";
            return false;
        }
        for (const auto& part : splitDot(v.build)) {
            if (part.empty()) {
                outError = "Invalid build metadata in version '" + text + "'.";
                return false;
            }
            for (char c : part) {
                if (!isIdentChar(c)) {
                    outError = "Invalid character in build metadata of version '" + text + "'.";
                    return false;
                }
            }
        }
    }

    std::size_t dash = s.find('-');
    if (dash != std::string::npos) {
        v.prerelease = s.substr(dash + 1);
        s = s.substr(0, dash);
        if (v.prerelease.empty()) {
            outError = "Empty prerelease identifier in version '" + text + "'.";
            return false;
        }
        for (const auto& part : splitDot(v.prerelease)) {
            if (part.empty()) {
                outError = "Invalid prerelease identifier in version '" + text + "'.";
                return false;
            }
            if (part.size() > 1 && part[0] == '0' && isAllDigits(part)) {
                outError = "Leading zero in numeric prerelease identifier of '" + text + "'.";
                return false;
            }
            for (char c : part) {
                if (!isIdentChar(c)) {
                    outError = "Invalid character in prerelease of version '" + text + "'.";
                    return false;
                }
            }
        }
    }

    auto nums = splitDot(s);
    if (nums.size() != 3) {
        outError = "Expected MAJOR.MINOR.PATCH semantic version, got '" + text + "'.";
        return false;
    }
    for (const auto& n : nums) {
        if (n.empty() || (n.size() > 1 && n[0] == '0')) {
            outError = "Invalid numeric component in version '" + text + "'.";
            return false;
        }
    }
    if (!parseUint(nums[0], v.major) ||
        !parseUint(nums[1], v.minor) ||
        !parseUint(nums[2], v.patch)) {
        outError = "Version number out of range in '" + text + "'.";
        return false;
    }

    outVersion = std::move(v);
    return true;
}

bool VersionConstraint::parse(const std::string& expr, VersionConstraint& out, std::string& outError) {
    VersionConstraint result;
    result.raw_ = trimCopy(expr);
    if (result.raw_.empty() || result.raw_ == "*" || result.raw_ == "latest") {
        result.clauses_.push_back(Clause{Op::Any, SemVer{}, false, false});
        out = std::move(result);
        return true;
    }

    // Handle hyphen range: "1.2.3 - 2.0.0"
    std::size_t hyphen = result.raw_.find(" - ");
    if (hyphen != std::string::npos) {
        std::string loStr = trimCopy(result.raw_.substr(0, hyphen));
        std::string hiStr = trimCopy(result.raw_.substr(hyphen + 3));
        SemVer lo, hi;
        bool loMin = false, loPat = false, hiMin = false, hiPat = false;
        if (!parsePartialSemVer(loStr, lo, loMin, loPat, outError) ||
            !parsePartialSemVer(hiStr, hi, hiMin, hiPat, outError)) {
            return false;
        }
        result.clauses_.push_back(Clause{Op::Ge, lo, loMin, loPat});
        if (!hiMin) {
            SemVer upper{hi.major + 1, 0, 0, "", ""};
            result.clauses_.push_back(Clause{Op::Lt, upper, true, true});
        } else if (!hiPat) {
            SemVer upper{hi.major, hi.minor + 1, 0, "", ""};
            result.clauses_.push_back(Clause{Op::Lt, upper, true, true});
        } else {
            result.clauses_.push_back(Clause{Op::Le, hi, true, true});
        }
        out = std::move(result);
        return true;
    }

    // Split on comma or whitespace into AND clauses
    std::vector<std::string> tokens;
    std::string cur;
    for (std::size_t i = 0; i < result.raw_.size(); ++i) {
        char c = result.raw_[i];
        if (c == ',' || std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) {
                tokens.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) tokens.push_back(cur);

    // Re-join standalone operator tokens like ">= 1.0.0"
    std::vector<std::string> merged;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const std::string& t = tokens[i];
        if ((t == ">=" || t == "<=" || t == "==" || t == "!=" ||
             t == ">" || t == "<" || t == "=" || t == "^" || t == "~") &&
            i + 1 < tokens.size()) {
            merged.push_back(t + tokens[i + 1]);
            ++i;
        } else {
            merged.push_back(t);
        }
    }

    for (const auto& tok : merged) {
        if (tok == "*") {
            result.clauses_.push_back(Clause{Op::Any, SemVer{}, false, false});
            continue;
        }
        Clause cl;
        std::string rest = tok;
        if (tok.rfind(">=", 0) == 0) { cl.op = Op::Ge; rest = tok.substr(2); }
        else if (tok.rfind("<=", 0) == 0) { cl.op = Op::Le; rest = tok.substr(2); }
        else if (tok.rfind("==", 0) == 0) { cl.op = Op::Exact; rest = tok.substr(2); }
        else if (tok.rfind("!=", 0) == 0) { cl.op = Op::NotEq; rest = tok.substr(2); }
        else if (tok.rfind(">", 0) == 0) { cl.op = Op::Gt; rest = tok.substr(1); }
        else if (tok.rfind("<", 0) == 0) { cl.op = Op::Lt; rest = tok.substr(1); }
        else if (tok.rfind("=", 0) == 0) { cl.op = Op::Exact; rest = tok.substr(1); }
        else if (tok.rfind("^", 0) == 0) { cl.op = Op::Caret; rest = tok.substr(1); }
        else if (tok.rfind("~", 0) == 0) { cl.op = Op::Tilde; rest = tok.substr(1); }
        else { cl.op = Op::Exact; }

        if (!parsePartialSemVer(rest, cl.version, cl.hasMinor, cl.hasPatch, outError)) {
            return false;
        }
        if (cl.op == Op::Exact && (!cl.hasMinor || !cl.hasPatch)) {
            // Wildcard exact like "1.2.*" behaves like tilde/minor range
            cl.op = Op::Tilde;
        }
        result.clauses_.push_back(cl);
    }

    if (result.clauses_.empty()) {
        outError = "Empty version constraint.";
        return false;
    }

    out = std::move(result);
    return true;
}

bool VersionConstraint::matches(const SemVer& v) const noexcept {
    for (const auto& c : clauses_) {
        switch (c.op) {
            case Op::Any:
                break;
            case Op::Exact:
                if (v != c.version) return false;
                break;
            case Op::NotEq:
                if (v == c.version) return false;
                break;
            case Op::Lt:
                if (!(v < c.version)) return false;
                break;
            case Op::Le:
                if (!(v <= c.version)) return false;
                break;
            case Op::Gt:
                if (!(v > c.version)) return false;
                break;
            case Op::Ge:
                if (!(v >= c.version)) return false;
                break;
            case Op::Caret: {
                if (v < c.version) return false;
                // Exclude prereleases on different base version
                if (!v.prerelease.empty() &&
                    (v.major != c.version.major || v.minor != c.version.minor || v.patch != c.version.patch)) {
                    return false;
                }
                SemVer upper;
                if (c.version.major > 0) {
                    upper = SemVer{c.version.major + 1, 0, 0, "", ""};
                } else if (c.version.minor > 0 || !c.hasPatch) {
                    upper = SemVer{0, c.version.minor + 1, 0, "", ""};
                } else {
                    upper = SemVer{0, 0, c.version.patch + 1, "", ""};
                }
                if (!(v < upper)) return false;
                break;
            }
            case Op::Tilde: {
                if (v < c.version) return false;
                if (!v.prerelease.empty() &&
                    (v.major != c.version.major || v.minor != c.version.minor || v.patch != c.version.patch)) {
                    return false;
                }
                SemVer upper = !c.hasMinor
                    ? SemVer{c.version.major + 1, 0, 0, "", ""}
                    : SemVer{c.version.major, c.version.minor + 1, 0, "", ""};
                if (!(v < upper)) return false;
                break;
            }
        }
    }
    return true;
}

std::string sha256Hex(const std::string& data) {
    static constexpr std::array<std::uint32_t, 64> K = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
    };

    std::uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };

    std::vector<std::uint8_t> msg(data.begin(), data.end());
    std::uint64_t bitLen = static_cast<std::uint64_t>(msg.size()) * 8ULL;
    msg.push_back(0x80u);
    while ((msg.size() % 64) != 56) {
        msg.push_back(0x00u);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<std::uint8_t>((bitLen >> (i * 8)) & 0xFFu));
    }

    std::uint32_t w[64];
    for (std::size_t off = 0; off < msg.size(); off += 64) {
        for (int i = 0; i < 16; ++i) {
            std::size_t j = off + static_cast<std::size_t>(i) * 4;
            w[i] = (static_cast<std::uint32_t>(msg[j]) << 24) |
                   (static_cast<std::uint32_t>(msg[j + 1]) << 16) |
                   (static_cast<std::uint32_t>(msg[j + 2]) << 8) |
                   static_cast<std::uint32_t>(msg[j + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            std::uint32_t ch = (e & f) ^ ((~e) & g);
            std::uint32_t temp1 = hh + S1 + ch + K[static_cast<std::size_t>(i)] + w[i];
            std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            std::uint32_t temp2 = S0 + maj;

            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (int i = 0; i < 8; ++i) {
        for (int s = 28; s >= 0; s -= 4) {
            out.push_back(kHex[(h[i] >> s) & 0xFu]);
        }
    }
    return out;
}

std::string sha256Digest(const std::string& data) {
    return "sha256:" + sha256Hex(data);
}

} // namespace muz
