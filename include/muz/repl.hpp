#pragma once

#include "muz/runtime_env.hpp"

#include <iostream>
#include <string>
#include <vector>

namespace muz {

struct ReplEvalResult {
    bool ok = true;
    bool exitRequested = false;
    std::string output;
    std::string error;
    std::string valueType;
};

class ReplSession {
public:
    ReplSession() = default;

    void setPolicy(RuntimePolicy policy) { policy_ = std::move(policy); }
    void reset();

    static bool isInputComplete(const std::string& buffer) noexcept;

    ReplEvalResult eval(const std::string& input);
    const std::vector<std::string>& history() const noexcept { return history_; }

    int runInteractive(std::istream& in = std::cin, std::ostream& out = std::cout);

private:
    std::vector<std::string> committedUnits_;
    std::vector<std::string> history_;
    RuntimePolicy policy_;
    std::size_t counter_ = 0;
};

} // namespace muz
