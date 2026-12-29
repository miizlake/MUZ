#include "test_harness.hpp"

#include <iostream>

void registerLexerTests();
void registerParserTests();
void registerSemanticTests();
void registerVmTests();
void registerStdlibTests();
void registerStdlibExtTests();
void registerModuleTests();
void registerDiagnosticTests();
void registerTypeTests();
void registerPhase6Tests();
void registerPhase7Tests();
void registerPhase8Tests();
void registerPhase9Tests();

int main() {
    registerLexerTests();
    registerParserTests();
    registerSemanticTests();
    registerVmTests();
    registerStdlibTests();
    registerStdlibExtTests();
    registerModuleTests();
    registerDiagnosticTests();
    registerTypeTests();
    registerPhase6Tests();
    registerPhase7Tests();
    registerPhase8Tests();
    registerPhase9Tests();

    const auto& tests = muz::test::registry();
    int passed = 0;
    int failed = 0;

    for (const auto& t : tests) {
        try {
            t.fn();
            ++passed;
            std::cout << "[PASS] " << t.name << "\n";
        } catch (const std::exception& ex) {
            ++failed;
            std::cerr << "[FAIL] " << t.name << " -> " << ex.what() << "\n";
        }
    }

    std::cout << "\nMUZ Test Summary: " << passed << " passed, " << failed << " failed ("
              << tests.size() << " total)\n";
    return failed == 0 ? 0 : 1;
}
