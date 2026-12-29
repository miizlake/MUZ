#include "test_harness.hpp"
#include "muz/lexer.hpp"

void registerLexerTests() {}

namespace {

MUZ_TEST(lexer_basic_tokens_and_locations) {
    muz::DiagnosticEngine diag;
    muz::Lexer lexer("let age = 18\nsay(\"Hi\\n\") // comment\n", "test.muz", diag);
    auto tokens = lexer.tokenize();

    MUZ_ASSERT(!diag.hasErrors());
    // let(0), age(1), =(2), 18(3), say(4), ((5), "Hi\n"(6), )(7), Eof(8)
    MUZ_ASSERT_EQ(tokens.size(), 9u);
    MUZ_ASSERT(tokens[0].type == muz::TokenType::Let);
    MUZ_ASSERT_EQ(tokens[0].location.line, 1u);
    MUZ_ASSERT_EQ(tokens[0].location.column, 1u);

    MUZ_ASSERT(tokens[1].type == muz::TokenType::Identifier);
    MUZ_ASSERT_EQ(tokens[1].lexeme, std::string("age"));
    MUZ_ASSERT_EQ(tokens[1].location.column, 5u);

    MUZ_ASSERT(tokens[3].type == muz::TokenType::IntLiteral);
    MUZ_ASSERT_EQ(tokens[3].intValue, 18);

    MUZ_ASSERT(tokens[4].type == muz::TokenType::Identifier);
    MUZ_ASSERT_EQ(tokens[4].location.line, 2u);
    MUZ_ASSERT_EQ(tokens[4].location.column, 1u);

    MUZ_ASSERT(tokens[6].type == muz::TokenType::StringLiteral);
    MUZ_ASSERT_EQ(tokens[6].stringValue, std::string("Hi\n"));
    MUZ_ASSERT(tokens[8].type == muz::TokenType::Eof);
}

MUZ_TEST(lexer_numbers_operators_and_block_comments) {
    muz::DiagnosticEngine diag;
    std::string src = "/* multi\nline */ const pi = 3.14159\nx += 2 && !false || a <= b";
    muz::Lexer lexer(src, "math.muz", diag);
    auto tokens = lexer.tokenize();

    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT(tokens[0].type == muz::TokenType::Const);
    MUZ_ASSERT_EQ(tokens[0].location.line, 2u);
    MUZ_ASSERT(tokens[3].type == muz::TokenType::FloatLiteral);
    MUZ_ASSERT(tokens[3].floatValue > 3.14 && tokens[3].floatValue < 3.15);
    MUZ_ASSERT(tokens[5].type == muz::TokenType::PlusEqual);
    MUZ_ASSERT(tokens[7].type == muz::TokenType::AmpAmp);
    MUZ_ASSERT(tokens[8].type == muz::TokenType::Bang);
    MUZ_ASSERT(tokens[10].type == muz::TokenType::PipePipe);
    MUZ_ASSERT(tokens[12].type == muz::TokenType::LessEqual);
}

MUZ_TEST(lexer_reports_invalid_tokens_safely) {
    muz::DiagnosticEngine diag;
    muz::Lexer lexer("let x = \"unterminated\nlet y = @ & 12abc\n/* unclosed", "bad.muz", diag);
    auto tokens = lexer.tokenize();

    MUZ_ASSERT(diag.hasErrors());
    MUZ_ASSERT(diag.count() >= 4u);
    MUZ_ASSERT(!tokens.empty());
    MUZ_ASSERT(tokens.back().type == muz::TokenType::Eof);
}

MUZ_TEST(lexer_rejects_out_of_range_float_literal) {
    muz::DiagnosticEngine diag;
    std::string huge = "let x = 9" + std::string(400, '9') + ".0";
    muz::Lexer lexer(huge, "huge.muz", diag);
    auto tokens = lexer.tokenize();

    MUZ_ASSERT(diag.hasErrors());
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "out of range");
    MUZ_ASSERT(!tokens.empty());
    MUZ_ASSERT(tokens.back().type == muz::TokenType::Eof);
}

MUZ_TEST(lexer_try_catch_throw_dot_and_utf8_tokens) {
    muz::DiagnosticEngine diag;
    std::string src = "try { obj.name = \"café🚀\" } catch err { throw err }";
    muz::Lexer lexer(src, "phase3_lex.muz", diag);
    auto tokens = lexer.tokenize();

    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT(tokens[0].type == muz::TokenType::Try);
    MUZ_ASSERT(tokens[1].type == muz::TokenType::LBrace);
    MUZ_ASSERT(tokens[2].type == muz::TokenType::Identifier);
    MUZ_ASSERT(tokens[3].type == muz::TokenType::Dot);
    MUZ_ASSERT(tokens[4].type == muz::TokenType::Identifier);
    MUZ_ASSERT(tokens[5].type == muz::TokenType::Equal);
    MUZ_ASSERT(tokens[6].type == muz::TokenType::StringLiteral);
    MUZ_ASSERT_EQ(tokens[6].stringValue, std::string("café🚀"));
    MUZ_ASSERT(tokens[8].type == muz::TokenType::Catch);
    MUZ_ASSERT(tokens[9].type == muz::TokenType::Identifier);
    MUZ_ASSERT(tokens[11].type == muz::TokenType::Throw);
    MUZ_ASSERT(tokens.back().type == muz::TokenType::Eof);
}

MUZ_TEST(lexer_scientific_notation_and_invalid_exponents) {
    // Valid scientific notation (including subnormal and underflow to 0.0)
    {
        muz::DiagnosticEngine diag;
        std::string src = "1e5 1E5 1e+5 1e-5 1.5e2 3.14E-10 0e0 1e-320 1e-400";
        muz::Lexer lexer(src, "sci_ok.muz", diag);
        auto tokens = lexer.tokenize();

        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(tokens.size(), 10u);
        for (std::size_t i = 0; i < 9; ++i) {
            MUZ_ASSERT(tokens[i].type == muz::TokenType::FloatLiteral);
        }
        MUZ_ASSERT_EQ(tokens[0].floatValue, 1e5);
        MUZ_ASSERT_EQ(tokens[1].floatValue, 1E5);
        MUZ_ASSERT_EQ(tokens[2].floatValue, 1e+5);
        MUZ_ASSERT_EQ(tokens[3].floatValue, 1e-5);
        MUZ_ASSERT_EQ(tokens[4].floatValue, 1.5e2);
        MUZ_ASSERT_EQ(tokens[5].floatValue, 3.14E-10);
        MUZ_ASSERT_EQ(tokens[6].floatValue, 0.0);
        MUZ_ASSERT(tokens[7].floatValue > 0.0);
        MUZ_ASSERT_EQ(tokens[8].floatValue, 0.0);
    }

    // Invalid exponents and overflow must report lexical errors
    auto expectLexError = [](const std::string& src, const std::string& expectedSubstr) {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer(src, "sci_bad.muz", diag);
        auto tokens = lexer.tokenize();
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), expectedSubstr);
        MUZ_ASSERT(!tokens.empty());
        MUZ_ASSERT(tokens.back().type == muz::TokenType::Eof);
    };

    expectLexError("1e", "Invalid exponent");
    expectLexError("1e+", "Invalid exponent");
    expectLexError("1e-", "Invalid exponent");
    expectLexError("1.5e", "Invalid exponent");
    expectLexError("1e309", "out of range");
    expectLexError("1e2abc", "Invalid numeric literal");
}

MUZ_TEST(lexer_int64_min_magnitude_and_overflow) {
    {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer("9223372036854775808", "int64min.muz", diag);
        auto tokens = lexer.tokenize();

        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(tokens.size(), 2u);
        MUZ_ASSERT(tokens[0].type == muz::TokenType::IntLiteral);
        MUZ_ASSERT(tokens[0].isInt64MinMagnitude);
        MUZ_ASSERT_EQ(tokens[0].intValue, 0);
    }

    {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer("9223372036854775809", "int64ovf.muz", diag);
        auto tokens = lexer.tokenize();

        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "out of 64-bit range");
        MUZ_ASSERT(!tokens.empty());
        MUZ_ASSERT(tokens.back().type == muz::TokenType::Eof);
    }
}

} // namespace

