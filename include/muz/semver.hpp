#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace muz {

struct SemVer {
    std::uint64_t major = 0;
    std::uint64_t minor = 0;
    std::uint64_t patch = 0;
    std::string prerelease;
    std::string build;

    std::string toString() const;
    int compare(const SemVer& other) const noexcept;

    bool operator==(const SemVer& other) const noexcept { return compare(other) == 0; }
    bool operator!=(const SemVer& other) const noexcept { return compare(other) != 0; }
    bool operator<(const SemVer& other) const noexcept { return compare(other) < 0; }
    bool operator<=(const SemVer& other) const noexcept { return compare(other) <= 0; }
    bool operator>(const SemVer& other) const noexcept { return compare(other) > 0; }
    bool operator>=(const SemVer& other) const noexcept { return compare(other) >= 0; }
};

bool parseSemVer(const std::string& text, SemVer& outVersion, std::string& outError);

class VersionConstraint {
public:
    static bool parse(const std::string& expr, VersionConstraint& out, std::string& outError);
    bool matches(const SemVer& version) const noexcept;
    const std::string& raw() const noexcept { return raw_; }

private:
    enum class Op {
        Any,
        Exact,
        NotEq,
        Lt,
        Le,
        Gt,
        Ge,
        Caret,
        Tilde
    };

    struct Clause {
        Op op = Op::Any;
        SemVer version;
        bool hasMinor = true;
        bool hasPatch = true;
    };

    std::string raw_;
    std::vector<Clause> clauses_;
};

// Pure portable C++20 SHA-256 (FIPS 180-4) — no external OpenSSL dependency.
std::string sha256Hex(const std::string& data);
std::string sha256Digest(const std::string& data); // "sha256:<64-hex>"

} // namespace muz
