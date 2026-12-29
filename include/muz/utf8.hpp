#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace muz {

bool utf8NextCodepoint(const std::string& s,
                       std::size_t byteOffset,
                       std::uint32_t& outCodepoint,
                       std::size_t& outByteLen) noexcept;

std::size_t utf8CodepointLength(const std::string& s) noexcept;

bool utf8CodepointSpanAt(const std::string& s,
                         std::size_t charIndex,
                         std::size_t& outByteStart,
                         std::size_t& outByteLen) noexcept;

std::string utf8Slice(const std::string& s,
                      std::size_t startChar,
                      std::size_t endChar);

std::string utf8Reverse(const std::string& s);

std::vector<std::string> utf8SplitChars(const std::string& s);

bool utf8EncodeCodepoint(std::uint32_t codepoint, std::string& outBytes);

bool utf8IsValid(const std::string& s) noexcept;

} // namespace muz
