
#include "test_harness.hpp"

#include <exception>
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
    std::cerr << "[MUZ DIAGNOSTIC] Starting test registration\n" << std::flush;

    std::cerr << "[REGISTER] Lexer\n" << std::flush;
    registerLexerTests();

    std::cerr << "[REGISTER] Parser\n" << std::flush;
    registerParserTests();

    std::cerr << "[REGISTER] Semantic\n" << std::flush;
    registerSemanticTests();

    std::cerr << "[REGISTER] VM\n" << std::flush;
    registerVmTests();

    std::cerr << "[REGISTER] Standard Library\n" << std::flush;
    registerStdlibTests();

    std::cerr << "[REGISTER] Extended Standard Library\n" << std::flush;
    registerStdlibExtTests();

    std::cerr << "[REGISTER] Modules\n" << std::flush;
    registerModuleTests();

    std::cerr << "[REGISTER] Diagnostics\n" << std::flush;
    registerDiagnosticTests();

    std::cerr << "[REGISTER] Types\n" << std::flush;
    registerTypeTests();

    std::cerr << "[REGISTER] Phase 6\n" << std::flush;
    registerPhase6Tests();

    std::cerr << "[REGISTER] Phase 7\n" << std::flush;
    registerPhase7Tests();

    std::cerr << "[REGISTER] Phase 8\n" << std::flush;
    registerPhase8Tests();

    std::cerr << "[REGISTER] Phase 9\n" << std::flush;
    registerPhase9Tests();

    const auto& tests = muz::test::registry();

    int passed = 0;
    int failed = 0;

    std::cerr << "[MUZ DIAGNOSTIC] Registered "
              << tests.size() << " tests\n" << std::flush;

    for (const auto& t : tests) {
        std::cerr << "[RUN] " << t.name << "\n" << std::flush;

        try {
            t.fn();
            ++passed;
            std::cout << "[PASS] " << t.name << "\n" << std::flush;
        } catch (const std::exception& ex) {
            ++failed;
            std::cerr << "[FAIL] " << t.name
                      << " -> " << ex.what() << "\n" << std::flush;
        } catch (...) {
            ++failed;
            std::cerr << "[FAIL] " << t.name
                      << " -> Unknown C++ exception\n" << std::flush;
        }
    }

    std::cout << "\nMUZ Test Summary: "
              << passed << " passed, "
              << failed << " failed ("
              << tests.size() << " total)\n" << std::flush;

    return failed == 0 ? 0 : 1;
}
