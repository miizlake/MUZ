#pragma once

#include "muz/value.hpp"

#include <cstddef>
#include <functional>
#include <string>

namespace muz {

struct JsonLimits {
    std::size_t maxDepth = 64;
    std::size_t maxBytes = 4ULL * 1024ULL * 1024ULL;
};

struct JsonAllocators {
    std::function<ArrayPtr(std::size_t)> makeArray;
    std::function<DictPtr()> makeDict;
    std::function<bool(std::size_t)> checkMemory;
};

bool parseJson(const std::string& input,
               Value& outValue,
               std::string& outError,
               const JsonLimits& limits = {},
               const JsonAllocators& allocators = {});

bool stringifyJson(const Value& value,
                   std::string& outJson,
                   std::string& outError,
                   bool pretty = false,
                   int indentSpaces = 2,
                   const JsonLimits& limits = {});

} // namespace muz
