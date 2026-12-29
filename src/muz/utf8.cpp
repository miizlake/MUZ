#include "muz/utf8.hpp"

namespace muz {

bool utf8NextCodepoint(const std::string& s,
                       std::size_t byteOffset,
                       std::uint32_t& outCodepoint,
                       std::size_t& outByteLen) noexcept {
    if (byteOffset >= s.size()) {
        outCodepoint = 0;
        outByteLen = 0;
        return false;
    }

    const auto b0 = static_cast<unsigned char>(s[byteOffset]);
    if (b0 < 0x80) {
        outCodepoint = b0;
        outByteLen = 1;
        return true;
    }

    auto isCont = [](unsigned char b) noexcept {
        return (b & 0xC0) == 0x80;
    };

    if ((b0 & 0xE0) == 0xC0) {
        if (byteOffset + 1 < s.size()) {
            const auto b1 = static_cast<unsigned char>(s[byteOffset + 1]);
            if (isCont(b1)) {
                std::uint32_t cp = ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
                if (cp >= 0x80) {
                    outCodepoint = cp;
                    outByteLen = 2;
                    return true;
                }
            }
        }
    } else if ((b0 & 0xF0) == 0xE0) {
        if (byteOffset + 2 < s.size()) {
            const auto b1 = static_cast<unsigned char>(s[byteOffset + 1]);
            const auto b2 = static_cast<unsigned char>(s[byteOffset + 2]);
            if (isCont(b1) && isCont(b2)) {
                std::uint32_t cp = ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
                if (cp >= 0x800 && (cp < 0xD800 || cp > 0xDFFF)) {
                    outCodepoint = cp;
                    outByteLen = 3;
                    return true;
                }
            }
        }
    } else if ((b0 & 0xF8) == 0xF0) {
        if (byteOffset + 3 < s.size()) {
            const auto b1 = static_cast<unsigned char>(s[byteOffset + 1]);
            const auto b2 = static_cast<unsigned char>(s[byteOffset + 2]);
            const auto b3 = static_cast<unsigned char>(s[byteOffset + 3]);
            if (isCont(b1) && isCont(b2) && isCont(b3)) {
                std::uint32_t cp = ((b0 & 0x07u) << 18) | ((b1 & 0x3Fu) << 12) |
                                   ((b2 & 0x3Fu) << 6) | (b3 & 0x3Fu);
                if (cp >= 0x10000 && cp <= 0x10FFFF) {
                    outCodepoint = cp;
                    outByteLen = 4;
                    return true;
                }
            }
        }
    }

    // Fallback for malformed UTF-8 bytes: consume 1 byte safely
    outCodepoint = b0;
    outByteLen = 1;
    return false;
}

std::size_t utf8CodepointLength(const std::string& s) noexcept {
    std::size_t offset = 0;
    std::size_t count = 0;
    while (offset < s.size()) {
        std::uint32_t cp = 0;
        std::size_t len = 0;
        utf8NextCodepoint(s, offset, cp, len);
        offset += (len > 0 ? len : 1);
        ++count;
    }
    return count;
}

bool utf8CodepointSpanAt(const std::string& s,
                         std::size_t charIndex,
                         std::size_t& outByteStart,
                         std::size_t& outByteLen) noexcept {
    std::size_t offset = 0;
    std::size_t count = 0;
    while (offset < s.size()) {
        std::uint32_t cp = 0;
        std::size_t len = 0;
        utf8NextCodepoint(s, offset, cp, len);
        std::size_t step = (len > 0 ? len : 1);
        if (count == charIndex) {
            outByteStart = offset;
            outByteLen = step;
            return true;
        }
        offset += step;
        ++count;
    }
    return false;
}

std::string utf8Slice(const std::string& s,
                      std::size_t startChar,
                      std::size_t endChar) {
    if (endChar <= startChar) {
        return "";
    }
    std::size_t offset = 0;
    std::size_t idx = 0;
    std::size_t byteStart = s.size();
    std::size_t byteEnd = s.size();
    bool foundStart = false;

    while (offset < s.size()) {
        if (idx == startChar) {
            byteStart = offset;
            foundStart = true;
        }
        if (idx == endChar) {
            byteEnd = offset;
            break;
        }
        std::uint32_t cp = 0;
        std::size_t len = 0;
        utf8NextCodepoint(s, offset, cp, len);
        offset += (len > 0 ? len : 1);
        ++idx;
    }
    if (!foundStart || byteEnd <= byteStart) {
        return "";
    }
    return s.substr(byteStart, byteEnd - byteStart);
}

std::string utf8Reverse(const std::string& s) {
    std::vector<std::pair<std::size_t, std::size_t>> spans;
    std::size_t offset = 0;
    while (offset < s.size()) {
        std::uint32_t cp = 0;
        std::size_t len = 0;
        utf8NextCodepoint(s, offset, cp, len);
        std::size_t step = (len > 0 ? len : 1);
        spans.emplace_back(offset, step);
        offset += step;
    }
    std::string out;
    out.reserve(s.size());
    for (auto it = spans.rbegin(); it != spans.rend(); ++it) {
        out.append(s, it->first, it->second);
    }
    return out;
}

std::vector<std::string> utf8SplitChars(const std::string& s) {
    std::vector<std::string> chars;
    std::size_t offset = 0;
    while (offset < s.size()) {
        std::uint32_t cp = 0;
        std::size_t len = 0;
        utf8NextCodepoint(s, offset, cp, len);
        std::size_t step = (len > 0 ? len : 1);
        chars.push_back(s.substr(offset, step));
        offset += step;
    }
    return chars;
}

bool utf8EncodeCodepoint(std::uint32_t cp, std::string& outBytes) {
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) {
        return false;
    }
    if (cp < 0x80) {
        outBytes.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        outBytes.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
        outBytes.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        outBytes.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
        outBytes.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        outBytes.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        outBytes.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
        outBytes.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        outBytes.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        outBytes.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
    return true;
}

bool utf8IsValid(const std::string& s) noexcept {
    std::size_t offset = 0;
    while (offset < s.size()) {
        std::uint32_t cp = 0;
        std::size_t len = 0;
        if (!utf8NextCodepoint(s, offset, cp, len)) {
            return false;
        }
        offset += len;
    }
    return true;
}

} // namespace muz
