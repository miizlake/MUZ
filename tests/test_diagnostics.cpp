#include "test_harness.hpp"
#include "muz/engine.hpp"
#include "muz/platform.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#if defined(__unix__) || defined(__APPLE__) || defined(__ANDROID__)
#include <sys/wait.h>
#endif

void registerDiagnosticTests() {}

namespace {

int normalizeExitCode(int rawStatus) {
#if defined(__unix__) || defined(__APPLE__) || defined(__ANDROID__)
    if (WIFEXITED(rawStatus)) {
        return WEXITSTATUS(rawStatus);
    }
    return -1;
#else
    return rawStatus;
#endif
}

std::string findCliBinary() {
    namespace fs = std::filesystem;
    std::string exeName =
#if defined(_WIN32)
        "muz.exe";
#else
        "muz";
#endif
    std::string exeDir = muz::currentExecutableDir();
    if (!exeDir.empty()) {
        fs::path sibling = fs::path(exeDir) / exeName;
        if (fs::exists(sibling)) {
            return fs::absolute(sibling).string();
        }
    }
    for (const std::string& cand : {std::string("build/") + exeName, exeName}) {
        if (fs::exists(cand)) {
            return fs::absolute(cand).string();
        }
    }
    return "";
}

std::string readTextFile(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string text = oss.str();
#if defined(_WIN32)
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
#endif
    return text;
}

std::string shellQuote(const std::string& s) {
#if defined(_WIN32)
    std::string out = "\"";
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
#else
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out.push_back(c);
        }
    }
    out.push_back('\'');
    return out;
#endif
}

MUZ_TEST(diagnostics_exact_format_syntax_semantic_runtime) {
    muz::MuzEngine engine;

    // 1. Syntax Error formatting
    {
        muz::DiagnosticEngine diag;
        std::string src = "let a = 1\nlet b = 2\nlet c = +";
        engine.check(src, "example.muz", diag);
        MUZ_ASSERT(diag.hasErrors());
        std::string formatted = diag.diagnostics()[0].format();
        MUZ_ASSERT_CONTAINS(formatted, "example.muz:3:");
        MUZ_ASSERT_CONTAINS(formatted, "Syntax Error: Expected an expression.");
    }

    // 2. Semantic Error formatting
    {
        muz::DiagnosticEngine diag;
        std::string src = "let a = 1\nlet b = 2\nlet c = 3\nlet d = 4\nsay(total)";
        engine.check(src, "example.muz", diag);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_EQ(diag.diagnostics()[0].format(),
                      std::string("example.muz:5:5: Semantic Error: Undefined variable 'total'."));
    }

    // 3. Runtime Error formatting
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        std::string src = "let a = 10\nlet b = 0\nlet c = a / b";
        int code = engine.run(src, "example.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "example.muz:3:");
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Runtime Error: Division by zero.");
    }
}

MUZ_TEST(cli_numeric_validation_and_directory_rejection) {
    namespace fs = std::filesystem;
    std::string bin = findCliBinary();
    MUZ_ASSERT(!bin.empty());

    fs::path tmpDir = fs::temp_directory_path() / "muz_cli_regression_test";
    std::error_code ec;
    fs::remove_all(tmpDir, ec);
    fs::create_directories(tmpDir, ec);
    MUZ_ASSERT(!ec);

    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code e;
            fs::remove_all(dir, e);
        }
    } cleanup{tmpDir};

    fs::path okFile = tmpDir / "ok.muz";
    {
        std::ofstream ofs(okFile, std::ios::binary);
        ofs << "say(42)\n";
    }
    fs::path emptyFile = tmpDir / "empty.muz";
    {
        std::ofstream ofs(emptyFile, std::ios::binary);
    }
    fs::path subDir = tmpDir / "dir_as_source";
    fs::create_directory(subDir, ec);
    MUZ_ASSERT(!ec);

    fs::path outFile = tmpDir / "stdout.txt";
    fs::path errFile = tmpDir / "stderr.txt";

    auto runCli = [&](const std::string& args) {
        std::string prefix;
        if (const char* runner = std::getenv("MUZ_CLI_RUNNER"); runner && *runner) {
            prefix = std::string(runner) + " ";
        }
#if defined(_WIN32)
        std::string binArg = fs::path(bin).make_preferred().string();
        std::string outArg = fs::path(outFile).make_preferred().string();
        std::string errArg = fs::path(errFile).make_preferred().string();
        std::string cmd = prefix + shellQuote(binArg) + " " + args +
                          " > " + shellQuote(outArg) +
                          " 2> " + shellQuote(errArg);
        // Windows cmd.exe /c strips the first and last quote when a command begins with '"'.
        cmd = "\"" + cmd + "\"";
#else
        std::string cmd = prefix + shellQuote(bin) + " " + args +
                          " > " + shellQuote(outFile.string()) +
                          " 2> " + shellQuote(errFile.string());
#endif
        int status = std::system(cmd.c_str());
        return normalizeExitCode(status);
    };

    // Valid numeric flags & file succeed
    MUZ_ASSERT_EQ(runCli("run --max-steps 50000 --max-call-depth 64 --max-memory 1048576 " + shellQuote(okFile.string())), 0);
    MUZ_ASSERT_EQ(readTextFile(outFile), std::string("42\n"));

    // Empty regular file still succeeds cleanly
    MUZ_ASSERT_EQ(runCli("run " + shellQuote(emptyFile.string())), 0);

    // Negative, sign-prefixed, non-numeric, and overflowing numeric options are rejected with exit 1
    const char* badArgs[] = {
        "--max-steps -1",
        "--max-steps +10",
        "--max-steps 12abc",
        "--max-steps 99999999999999999999999999999999",
        "--max-call-depth -5",
        "--max-call-depth +8",
        "--max-call-depth abc",
        "--max-call-depth 99999999999999999999999999999999",
        "--max-memory -100",
        "--max-memory +100",
        "--max-memory 10m",
        "--max-memory 99999999999999999999999999999999"
    };
    for (const char* bad : badArgs) {
        int code = runCli(std::string("run ") + bad + " " + shellQuote(okFile.string()));
        MUZ_ASSERT_EQ(code, 1);
        MUZ_ASSERT_CONTAINS(readTextFile(errFile), "Invalid --max-");
    }

    // Directory path is rejected with exit 1 and clear error message
    MUZ_ASSERT_EQ(runCli("run " + shellQuote(subDir.string())), 1);
    MUZ_ASSERT_CONTAINS(readTextFile(errFile), "is a directory");

    // Missing file still reports exit 1 with standard open error
    MUZ_ASSERT_EQ(runCli("run " + shellQuote((tmpDir / "missing.muz").string())), 1);
    MUZ_ASSERT_CONTAINS(readTextFile(errFile), "Could not open file");
}

} // namespace

