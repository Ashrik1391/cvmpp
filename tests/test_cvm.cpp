#include "../src/compiler.hpp"
#include "../src/lexer.hpp"
#include "../src/optimizer.hpp"
#include "../src/parser.hpp"
#include "../src/vm.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

struct TestRegistrar {
    TestRegistrar(const char* name, std::function<void()> fn) {
        registry().push_back(TestCase{name, std::move(fn)});
    }
};

#define CVM_CONCAT_IMPL(a, b) a##b
#define CVM_CONCAT(a, b) CVM_CONCAT_IMPL(a, b)
#define TEST(name)                                                               \
    static void CVM_CONCAT(test_fn_, __LINE__)();                                \
    static TestRegistrar CVM_CONCAT(test_reg_, __LINE__)(                        \
        name, CVM_CONCAT(test_fn_, __LINE__));                                   \
    static void CVM_CONCAT(test_fn_, __LINE__)()

[[noreturn]] void fail_test(const std::string& msg, const char* file, int line) {
    std::ostringstream oss;
    oss << file << ":" << line << ": " << msg;
    throw std::runtime_error(oss.str());
}

#define ASSERT_TRUE(cond)                                                        \
    do {                                                                         \
        if (!(cond)) fail_test("Assertion failed: " #cond, __FILE__, __LINE__);  \
    } while (0)

#define ASSERT_FALSE(cond) ASSERT_TRUE(!(cond))

#define ASSERT_EQ(actual, expected)                                              \
    do {                                                                         \
        auto&& cvm_act_ = (actual);                                              \
        auto&& cvm_exp_ = (expected);                                            \
        if (!(cvm_act_ == cvm_exp_)) {                                           \
            std::ostringstream cvm_oss_;                                         \
            cvm_oss_ << "Expected (" << #actual << ") == (" << #expected         \
                     << "), got [" << cvm_act_ << "] vs [" << cvm_exp_ << "]";   \
            fail_test(cvm_oss_.str(), __FILE__, __LINE__);                       \
        }                                                                        \
    } while (0)

#define ASSERT_THROWS_CONTAINS(expr, substr)                                     \
    do {                                                                         \
        bool cvm_threw_ = false;                                                 \
        std::string cvm_sub_(substr);                                            \
        try {                                                                    \
            (void)(expr);                                                        \
        } catch (const std::exception& cvm_ex_) {                                \
            cvm_threw_ = true;                                                   \
            std::string cvm_msg_ = cvm_ex_.what();                               \
            if (cvm_msg_.find(cvm_sub_) == std::string::npos) {                  \
                fail_test("Exception message '" + cvm_msg_ +                     \
                              "' did not contain '" + cvm_sub_ + "'",            \
                          __FILE__, __LINE__);                                   \
            }                                                                    \
        }                                                                        \
        if (!cvm_threw_) {                                                       \
            fail_test("Expected exception containing '" + cvm_sub_ +             \
                          "', but nothing was thrown",                           \
                      __FILE__, __LINE__);                                       \
        }                                                                        \
    } while (0)

std::string run_source(std::string_view src, cvm::DispatchMode mode, bool enable_opt,
                       std::string_view input_data = "", bool trace = false) {
    cvm::Lexer lexer(src);
    auto tokens = lexer.tokenize();

    cvm::Parser parser(tokens);
    auto ast = parser.parse();
    cvm::Compiler compiler;
    cvm::Chunk chunk = compiler.compile_program(ast, /*repl_print_expr=*/false, enable_opt);

    cvm::VM vm(trace, mode);
    std::istringstream in{std::string(input_data)};
    std::ostringstream out;
    vm.run(chunk, compiler.functions(), in, out);
    return out.str();
}

void assert_all_modes(std::string_view src, std::string_view expected_out,
                      std::string_view input_data = "") {
    for (bool opt : {false, true}) {
        for (auto mode : {cvm::DispatchMode::Switch, cvm::DispatchMode::Threaded}) {
            std::string actual = run_source(src, mode, opt, input_data);
            if (actual != expected_out) {
                std::ostringstream oss;
                oss << "Output mismatch (opt=" << (opt ? "on" : "off")
                    << ", dispatch=" << (mode == cvm::DispatchMode::Threaded ? "threaded" : "switch")
                    << "): expected [" << expected_out << "], got [" << actual << "]";
                throw std::runtime_error(oss.str());
            }
        }
    }
}

std::string read_example_file(const std::string& filename) {
    namespace fs = std::filesystem;
    std::vector<fs::path> candidates = {
        fs::path("examples") / filename,
        fs::path("..") / "examples" / filename,
    };
#ifdef CVM_SOURCE_DIR
    candidates.insert(candidates.begin(), fs::path(CVM_SOURCE_DIR) / "examples" / filename);
#endif
    for (const auto& p : candidates) {
        std::ifstream f(p);
        if (f) {
            std::ostringstream ss;
            ss << f.rdbuf();
            return ss.str();
        }
    }
    throw std::runtime_error("Could not locate example file: " + filename);
}

// ============================================================================
// Lexer Tests
// ============================================================================

TEST("lexer_tokens_keywords_and_comments") {
    const std::string src =
        "// leading comment\n"
        "let fn return if else while true false nil print input\n"
        "foo_1 0 42 9223372036854775807\n"
        "+ - * / % ! = == != < <= > >= ( ) { } , ;\n"
        "// trailing comment";

    cvm::Lexer lexer(src);
    auto tokens = lexer.tokenize();

    const std::vector<cvm::TokenKind> expected = {
        cvm::TokenKind::Let, cvm::TokenKind::Fn, cvm::TokenKind::Return,
        cvm::TokenKind::If, cvm::TokenKind::Else, cvm::TokenKind::While,
        cvm::TokenKind::True, cvm::TokenKind::False, cvm::TokenKind::Nil,
        cvm::TokenKind::Print, cvm::TokenKind::Input,
        cvm::TokenKind::Ident, cvm::TokenKind::Int, cvm::TokenKind::Int, cvm::TokenKind::Int,
        cvm::TokenKind::Plus, cvm::TokenKind::Minus, cvm::TokenKind::Star,
        cvm::TokenKind::Slash, cvm::TokenKind::Percent, cvm::TokenKind::Bang,
        cvm::TokenKind::Equal, cvm::TokenKind::EqualEqual, cvm::TokenKind::BangEqual,
        cvm::TokenKind::Less, cvm::TokenKind::LessEqual,
        cvm::TokenKind::Greater, cvm::TokenKind::GreaterEqual,
        cvm::TokenKind::LParen, cvm::TokenKind::RParen,
        cvm::TokenKind::LBrace, cvm::TokenKind::RBrace,
        cvm::TokenKind::Comma, cvm::TokenKind::Semicolon,
        cvm::TokenKind::Eof
    };

    ASSERT_EQ(tokens.size(), expected.size());
    for (size_t i = 0; i < expected.size(); ++i) {
        ASSERT_EQ(static_cast<int>(tokens[i].kind), static_cast<int>(expected[i]));
    }
    ASSERT_EQ(tokens[11].lexeme, std::string("foo_1"));
    ASSERT_EQ(tokens[12].int_value, int64_t{0});
    ASSERT_EQ(tokens[13].int_value, int64_t{42});
    ASSERT_EQ(tokens[14].int_value, std::numeric_limits<int64_t>::max());
    ASSERT_EQ(tokens[0].line, 2);
    ASSERT_EQ(tokens[0].col, 1);
}

TEST("lexer_errors") {
    ASSERT_THROWS_CONTAINS(cvm::Lexer("let x = @;").tokenize(), "Unexpected character '@'");
    ASSERT_THROWS_CONTAINS(cvm::Lexer("99999999999999999999999;").tokenize(),
                           "Integer literal out of 64-bit range");
}

// ============================================================================
// Parser Tests
// ============================================================================

TEST("parser_ast_and_precedence") {
    cvm::Lexer lexer("let x = 1 + 2 * 3 == 7;");
    auto tokens = lexer.tokenize();
    cvm::Parser parser(tokens);
    auto ast = parser.parse();

    ASSERT_EQ(ast.size(), size_t{1});
    auto* let_stmt = std::get_if<cvm::LetStmt>(&ast[0]->node);
    ASSERT_TRUE(let_stmt != nullptr);
    ASSERT_EQ(let_stmt->name, std::string("x"));

    auto* eq = std::get_if<cvm::BinaryExpr>(&let_stmt->init->node);
    ASSERT_TRUE(eq != nullptr);
    ASSERT_EQ(static_cast<int>(eq->op), static_cast<int>(cvm::TokenKind::EqualEqual));

    auto* add = std::get_if<cvm::BinaryExpr>(&eq->left->node);
    ASSERT_TRUE(add != nullptr);
    ASSERT_EQ(static_cast<int>(add->op), static_cast<int>(cvm::TokenKind::Plus));

    auto* mul = std::get_if<cvm::BinaryExpr>(&add->right->node);
    ASSERT_TRUE(mul != nullptr);
    ASSERT_EQ(static_cast<int>(mul->op), static_cast<int>(cvm::TokenKind::Star));
}

TEST("parser_errors") {
    auto parse_src = [](std::string_view src) {
        auto tokens = cvm::Lexer(src).tokenize();
        return cvm::Parser(tokens).parse();
    };
    ASSERT_THROWS_CONTAINS(parse_src("let x = 1"), "Expected ';'");
    ASSERT_THROWS_CONTAINS(parse_src("if (true { print 1; }"), "Expected ')'");
    ASSERT_THROWS_CONTAINS(parse_src("{ print 1;"), "Expected '}'");
    ASSERT_THROWS_CONTAINS(parse_src("let x = ;"), "Expected expression");

    std::string deep = std::string(600, '(') + "1" + std::string(600, ')') + ";";
    ASSERT_THROWS_CONTAINS(parse_src(deep), "Maximum nesting depth exceeded");

    std::string deep_elseif = "if (false) { print 0; }";
    for (int i = 0; i < 520; ++i) {
        deep_elseif += " else if (false) { print 0; }";
    }
    deep_elseif += " else { print 1; }";
    ASSERT_THROWS_CONTAINS(parse_src(deep_elseif), "Maximum nesting depth exceeded");

    std::string deep_arith = "1";
    for (int i = 0; i < 600; ++i) {
        deep_arith += " + 1";
    }
    deep_arith += ";";
    ASSERT_THROWS_CONTAINS(parse_src(deep_arith), "Maximum nesting depth exceeded");

    std::string deep_mul = "1";
    for (int i = 0; i < 600; ++i) {
        deep_mul += " * 1";
    }
    deep_mul += ";";
    ASSERT_THROWS_CONTAINS(parse_src(deep_mul), "Maximum nesting depth exceeded");
}

TEST("parser_and_compiler_moderate_chains_all_modes") {
    std::string chain_elseif = "let x = 25;\n if (x == 0) { print 0; }";
    for (int i = 1; i <= 50; ++i) {
        chain_elseif += " else if (x == " + std::to_string(i) + ") { print " + std::to_string(i) + "; }";
    }
    chain_elseif += " else { print -1; }\n";
    assert_all_modes(chain_elseif, "25\n");

    std::string chain_arith = "print 1";
    for (int i = 0; i < 300; ++i) {
        chain_arith += " + 1";
    }
    chain_arith += ";\n";
    assert_all_modes(chain_arith, "301\n");
}

// ============================================================================
// Optimizer Tests
// ============================================================================

TEST("optimizer_ast_constant_folding_and_dead_branches") {
    const std::string src =
        "let x = (2 + 3) * 4 - 10 % 3;\n"
        "if (false) { print 1; } else { print x; }\n"
        "if (true) { print 2; } else { print 99; }\n"
        "while (false) { print 3; }\n"
        "print !(10 < 5);\n"
        "print (true == false);\n";

    auto tokens = cvm::Lexer(src).tokenize();
    auto ast = cvm::Parser(tokens).parse();
    cvm::optimize_ast(ast);

    // Check let x folded to 19
    auto* let_x = std::get_if<cvm::LetStmt>(&ast[0]->node);
    ASSERT_TRUE(let_x != nullptr);
    auto* folded_x = std::get_if<cvm::IntLit>(&let_x->init->node);
    ASSERT_TRUE(folded_x != nullptr);
    ASSERT_EQ(folded_x->value, int64_t{19});

    // if (false) replaced with else branch block
    ASSERT_TRUE(std::holds_alternative<cvm::BlockStmt>(ast[1]->node));
    // if (true) replaced with then branch block
    ASSERT_TRUE(std::holds_alternative<cvm::BlockStmt>(ast[2]->node));
    // while (false) replaced with empty block
    auto* empty_blk = std::get_if<cvm::BlockStmt>(&ast[3]->node);
    ASSERT_TRUE(empty_blk != nullptr);
    ASSERT_EQ(empty_blk->stmts.size(), size_t{0});

    // !(10 < 5) -> true
    auto* p4 = std::get_if<cvm::PrintStmt>(&ast[4]->node);
    ASSERT_TRUE(p4 != nullptr);
    auto* b4 = std::get_if<cvm::BoolLit>(&p4->value->node);
    ASSERT_TRUE(b4 != nullptr);
    ASSERT_TRUE(b4->value);

    // (true == false) -> false
    auto* p5 = std::get_if<cvm::PrintStmt>(&ast[5]->node);
    ASSERT_TRUE(p5 != nullptr);
    auto* b5 = std::get_if<cvm::BoolLit>(&p5->value->node);
    ASSERT_TRUE(b5 != nullptr);
    ASSERT_FALSE(b5->value);
}

TEST("optimizer_overflow_and_divzero_guards") {
    // Must not trigger signed overflow UB or crash during constant folding
    const std::string src =
        "let a = 9223372036854775807 + 1;\n"
        "let b = -9223372036854775807 - 2;\n"
        "let c = 9223372036854775807 * 2;\n"
        "let d = 1 / 0;\n"
        "let e = 1 % 0;\n"
        "let f = (-9223372036854775807 - 1) / -1;\n"
        "let g = (-9223372036854775807 - 1) % -1;\n";

    auto tokens = cvm::Lexer(src).tokenize();
    auto ast = cvm::Parser(tokens).parse();
    cvm::optimize_ast(ast);

    // None of these should fold into IntLit
    for (size_t i = 0; i < ast.size(); ++i) {
        auto* l = std::get_if<cvm::LetStmt>(&ast[i]->node);
        ASSERT_TRUE(l != nullptr);
        ASSERT_FALSE(std::holds_alternative<cvm::IntLit>(l->init->node));
    }
}

TEST("optimizer_peephole_bytecode_reduction") {
    const std::string opt_demo = read_example_file("opt_demo.cvm");

    auto compile_only = [&](bool enable_opt) {
        auto tokens = cvm::Lexer(opt_demo).tokenize();
        auto ast = cvm::Parser(tokens).parse();
        cvm::Compiler compiler;
        return compiler.compile_program(ast, false, enable_opt);
    };

    cvm::Chunk unopt = compile_only(false);
    cvm::Chunk opt = compile_only(true);

    ASSERT_EQ(unopt.code.size(), size_t{66});
    ASSERT_EQ(opt.code.size(), size_t{19});

    // Verify fused LE and absence of NOT/JMP in optimized chunk
    bool saw_le = false;
    for (size_t off = 0; off < opt.code.size();) {
        auto op = static_cast<cvm::OpCode>(opt.code[off]);
        if (op == cvm::OpCode::LE) saw_le = true;
        ASSERT_TRUE(op != cvm::OpCode::NOT);
        ASSERT_TRUE(op != cvm::OpCode::JMP);
        ASSERT_TRUE(op != cvm::OpCode::JMP_IF_FALSE);
        off += cvm::opcode_size(op);
    }
    ASSERT_TRUE(saw_le);

    assert_all_modes(opt_demo, "40\ntrue\n");
}

TEST("optimizer_peephole_unreachable_and_pure_pop") {
    const std::string src =
        "fn f() {\n"
        "    return 7;\n"
        "    print 999;\n"
        "}\n"
        "123;\n"
        "true;\n"
        "nil;\n"
        "print f();\n";

    auto tokens = cvm::Lexer(src).tokenize();
    auto ast = cvm::Parser(tokens).parse();
    cvm::Compiler compiler;
    cvm::Chunk entry = compiler.compile_program(ast, false, true);

    // Pure pushes followed by POP (123;, true;, nil;) should be removed
    for (size_t off = 0; off < entry.code.size();) {
        auto op = static_cast<cvm::OpCode>(entry.code[off]);
        ASSERT_TRUE(op != cvm::OpCode::POP);
        off += cvm::opcode_size(op);
    }

    // Unreachable print 999 and trailing NIL+RET after return 7 should be removed
    const auto& fn_chunk = compiler.functions().at(0).chunk;
    for (size_t off = 0; off < fn_chunk.code.size();) {
        auto op = static_cast<cvm::OpCode>(fn_chunk.code[off]);
        ASSERT_TRUE(op != cvm::OpCode::PRINT);
        off += cvm::opcode_size(op);
    }

    // Unreferenced constants (123 in entry, 999 in f) should be compacted away
    ASSERT_EQ(entry.constants().size(), size_t{0});
    ASSERT_EQ(fn_chunk.constants().size(), size_t{1});
    ASSERT_EQ(fn_chunk.constants()[0].as_int(), int64_t{7});

    assert_all_modes(src, "7\n");
}

// ============================================================================
// VM Execution & Language Feature Tests
// ============================================================================

TEST("vm_arithmetic_comparisons_and_equality") {
    const std::string src =
        "print 1 + 2 * 3 - 4 / 2 + 7 % 3;\n"
        "print -(-5);\n"
        "print !false;\n"
        "print 3 < 4;\n"
        "print 4 <= 4;\n"
        "print 5 > 5;\n"
        "print 5 >= 5;\n"
        "print nil == nil;\n"
        "print true == 1;\n"
        "print true != false;\n";

    assert_all_modes(src, "6\n5\ntrue\ntrue\ntrue\nfalse\ntrue\ntrue\nfalse\ntrue\n");
}

TEST("vm_locals_scoping_and_shadowing") {
    const std::string src =
        "let x = 10;\n"
        "{\n"
        "    let x = 20;\n"
        "    let y = 5;\n"
        "    print x + y;\n"
        "    x = 30;\n"
        "    print x;\n"
        "}\n"
        "print x;\n";

    assert_all_modes(src, "25\n30\n10\n");
}

TEST("vm_control_flow_if_else_while") {
    const std::string src =
        "let i = 0;\n"
        "let acc = 0;\n"
        "while (i < 5) {\n"
        "    if (i == 0) {\n"
        "        acc = acc + 100;\n"
        "    } else if (i % 2 == 0) {\n"
        "        acc = acc + i * 10;\n"
        "    } else {\n"
        "        acc = acc + i;\n"
        "    }\n"
        "    i = i + 1;\n"
        "}\n"
        "print acc;\n";

    // i=0: +100; i=1: +1; i=2: +20; i=3: +3; i=4: +40 => 164
    assert_all_modes(src, "164\n");
}

TEST("vm_functions_recursion_and_implicit_returns") {
    const std::string src =
        "fn empty() {\n"
        "    let local_a = 42;\n"
        "}\n"
        "fn bare_ret(x) {\n"
        "    if (x > 0) { return; }\n"
        "    return x;\n"
        "}\n"
        "fn ack_like(a, b, c) {\n"
        "    let tmp = a + b;\n"
        "    return tmp * c;\n"
        "}\n"
        "print empty();\n"
        "print bare_ret(1);\n"
        "print bare_ret(-3);\n"
        "print ack_like(2, 3, 4);\n"
        "ack_like(1, 1, 1);\n";

    assert_all_modes(src, "nil\nnil\n-3\n20\n");
}

TEST("vm_functions_read_and_mutate_top_level_globals") {
    const std::string src =
        "fn get_late() { return late_g; }\n"
        "fn bump_late(d) { late_g = late_g + d; return late_g; }\n"
        "let counter = 10;\n"
        "let late_g = 100;\n"
        "fn inc_counter() {\n"
        "    counter = counter + 1;\n"
        "    return counter;\n"
        "}\n"
        "fn shadow_param(counter) {\n"
        "    counter = counter + 50;\n"
        "    return counter;\n"
        "}\n"
        "print inc_counter();\n"
        "print inc_counter();\n"
        "print counter;\n"
        "print get_late();\n"
        "print bump_late(25);\n"
        "print late_g;\n"
        "print shadow_param(5);\n"
        "print counter;\n";

    assert_all_modes(src, "11\n12\n12\n100\n125\n125\n55\n12\n");
}

TEST("vm_examples_end_to_end") {
    assert_all_modes(read_example_file("opt_demo.cvm"), "40\ntrue\n");
    assert_all_modes(read_example_file("rec_fib.cvm"), "55\n6765\n");
    assert_all_modes(read_example_file("gcd.cvm"), "6\n6\ntrue\nfalse\n");
    assert_all_modes(read_example_file("fib.cvm"),
                     "0\n1\n1\n2\n3\n5\n8\n13\n21\n34\n55\n89\n144\n233\n377\n");
    assert_all_modes(read_example_file("sum.cvm"), "55\n", "10\n");
    assert_all_modes(read_example_file("prime.cvm"), "true\n", "97\n");
    assert_all_modes(read_example_file("prime.cvm"), "false\n", "91\n");
    assert_all_modes(read_example_file("prime.cvm"), "false\n", "1\n");
}

TEST("vm_repl_incremental_state") {
    cvm::Compiler compiler;
    cvm::VM vm(false, cvm::DispatchMode::Threaded);

    auto eval_line = [&](std::string_view line) {
        auto tokens = cvm::Lexer(line).tokenize();
        auto ast = cvm::Parser(tokens).parse();
        cvm::Chunk chunk = compiler.compile_program(ast, /*repl_print_expr=*/true, /*enable_opt=*/true);
        std::istringstream in;
        std::ostringstream out;
        vm.run(chunk, compiler.functions(), in, out, /*reset_globals=*/false);
        return out.str();
    };

    ASSERT_EQ(eval_line("let x = 10;"), std::string(""));
    ASSERT_EQ(eval_line("x + 5;"), std::string("15\n"));
    ASSERT_EQ(eval_line("fn inc(n) { return n + 1; }"), std::string(""));
    ASSERT_EQ(eval_line("inc(x);"), std::string("11\n"));
    ASSERT_EQ(eval_line("x = inc(x);"), std::string(""));
    ASSERT_EQ(eval_line("x;"), std::string("11\n"));
    ASSERT_EQ(eval_line("let x = 99;"), std::string(""));
    ASSERT_EQ(eval_line("x;"), std::string("99\n"));
}

TEST("vm_repl_function_redefinition_arity_protection") {
    for (bool opt : {false, true}) {
        for (auto mode : {cvm::DispatchMode::Switch, cvm::DispatchMode::Threaded}) {
            cvm::Compiler compiler;
            cvm::VM vm(false, mode);

            auto eval_line = [&](std::string_view line) {
                auto tokens = cvm::Lexer(line).tokenize();
                auto ast = cvm::Parser(tokens).parse();
                cvm::Chunk chunk = compiler.compile_program(ast, /*repl_print_expr=*/true, opt);
                std::istringstream in;
                std::ostringstream out;
                vm.run(chunk, compiler.functions(), in, out, /*reset_globals=*/false);
                return out.str();
            };

            ASSERT_EQ(eval_line("fn f(x) { return x; }"), std::string(""));
            ASSERT_EQ(eval_line("fn g() { let local = 99; let z = f(1); return local + z; }"),
                      std::string(""));
            ASSERT_EQ(eval_line("g();"), std::string("100\n"));

            // Redefining with different arity must be rejected without corrupting state
            ASSERT_THROWS_CONTAINS(eval_line("fn f(x, y) { return x + y; }"),
                                   "Cannot redefine function 'f' with a different arity");
            ASSERT_EQ(eval_line("g();"), std::string("100\n"));

            // Redefining with the same arity is allowed and updates callers
            ASSERT_EQ(eval_line("fn f(x) { return x * 10; }"), std::string(""));
            ASSERT_EQ(eval_line("g();"), std::string("109\n"));
        }
    }
}

TEST("vm_trace_and_disassemble_output") {
    std::string out = run_source("let a = 3; print a + 4;", cvm::DispatchMode::Switch,
                                 /*enable_opt=*/false, "", /*trace=*/true);
    ASSERT_TRUE(out.find("OP_CONST") != std::string::npos);
    ASSERT_TRUE(out.find("OP_SET_GLOBAL") != std::string::npos);
    ASSERT_TRUE(out.find("7\n") != std::string::npos);
}

// ============================================================================
// Compile & Runtime Error Tests
// ============================================================================

TEST("compile_errors") {
    auto compile_src = [](std::string_view src) {
        auto tokens = cvm::Lexer(src).tokenize();
        auto ast = cvm::Parser(tokens).parse();
        cvm::Compiler compiler;
        return compiler.compile_program(ast, false, true);
    };

    ASSERT_THROWS_CONTAINS(compile_src("fn f() {} fn f() {}"), "duplicate function 'f'");
    ASSERT_THROWS_CONTAINS(compile_src("fn f() { fn g() {} }"), "nested function declarations");
    ASSERT_THROWS_CONTAINS(compile_src("return 1;"), "outside a function");
    ASSERT_THROWS_CONTAINS(compile_src("print missing;"), "undeclared variable 'missing'");
    ASSERT_THROWS_CONTAINS(compile_src("missing = 1;"), "undeclared variable 'missing'");
    ASSERT_THROWS_CONTAINS(compile_src("let a = 1; let a = 2;"), "duplicate global variable 'a'");
    ASSERT_THROWS_CONTAINS(compile_src("{ let a = 1; let a = 2; }"), "already declared in this scope");
    ASSERT_THROWS_CONTAINS(compile_src("nope(1);"), "undefined function 'nope'");
    ASSERT_THROWS_CONTAINS(compile_src("fn f(a, b) { return a + b; } print f(1);"),
                           "expects 2 argument(s), got 1");
}

TEST("runtime_errors_both_dispatch_modes") {
    auto assert_runtime_err = [](std::string_view src, std::string_view expected_substr,
                                 std::string_view input_data = "") {
        for (bool opt : {false, true}) {
            for (auto mode : {cvm::DispatchMode::Switch, cvm::DispatchMode::Threaded}) {
                ASSERT_THROWS_CONTAINS(run_source(src, mode, opt, input_data), expected_substr);
            }
        }
    };

    assert_runtime_err("let z = 0; print 10 / z;", "Division by zero");
    assert_runtime_err("let z = 0; print 10 % z;", "Modulo by zero");
    assert_runtime_err("let m = -9223372036854775807 - 1; let k = -1; print m / k;",
                       "Integer division overflow");
    assert_runtime_err("let m = -9223372036854775807 - 1; let k = -1; print m % k;",
                       "Integer modulo overflow");
    assert_runtime_err("let a = 9223372036854775807; print a + 1;", "Integer overflow");
    assert_runtime_err("let a = -9223372036854775807 - 1; print a + (-1);", "Integer overflow");
    assert_runtime_err("print 9223372036854775807 + 1;", "Integer overflow");
    assert_runtime_err("let a = -9223372036854775807 - 1; print a - 1;", "Integer overflow");
    assert_runtime_err("let a = -9223372036854775807 - 1; print 0 - a;", "Integer overflow");
    assert_runtime_err("let a = 9223372036854775807; print a - (-1);", "Integer overflow");
    assert_runtime_err("let a = 9223372036854775807; print a * 2;", "Integer overflow");
    assert_runtime_err("let a = -9223372036854775807 - 1; let b = -1; print a * b;",
                       "Integer overflow");
    assert_runtime_err("let a = -9223372036854775807 - 1; print a * 2;", "Integer overflow");
    assert_runtime_err("let a = -9223372036854775807 - 1; print -a;", "Integer overflow");
    assert_runtime_err("print -(-9223372036854775807 - 1);", "Integer overflow");
    assert_runtime_err("print 1 + true;", "Type error: expected integer");
    assert_runtime_err("print !1;", "Type error: expected boolean");
    assert_runtime_err("print !!1;", "Type error: expected boolean");
    assert_runtime_err("let x = 1; print !!x;", "Type error: expected boolean");
    assert_runtime_err("print !!nil;", "Type error: expected boolean");
    assert_runtime_err("if (1) { print 1; }", "Type error: expected boolean");
    assert_runtime_err("print input;", "Invalid integer input", "not_a_number");
    assert_runtime_err("fn inf(n) { return inf(n + 1); } print inf(0);",
                       "max call depth exceeded");
}

TEST("vm_int64_boundary_operations_without_overflow") {
    const std::string src =
        "let minv = -9223372036854775807 - 1;\n"
        "let maxv = 9223372036854775807;\n"
        "print (-1) - minv;\n"
        "print minv + maxv;\n"
        "print minv * 0;\n"
        "print minv * 1;\n"
        "print -(minv + 1);\n";
    assert_all_modes(src, "9223372036854775807\n-1\n0\n-9223372036854775808\n9223372036854775807\n");
}

TEST("vm_loop_bounds_and_missing_halt_both_modes") {
    for (auto mode : {cvm::DispatchMode::Switch, cvm::DispatchMode::Threaded}) {
        cvm::Chunk bad_loop;
        bad_loop.emit_op(cvm::OpCode::LOOP, 1);
        bad_loop.emit_u16(4, 1); // ip == 3 after reading u16, so off (4) > ip (3)
        bad_loop.emit_op(cvm::OpCode::HALT, 1);

        cvm::VM vm(false, mode);
        std::istringstream in;
        std::ostringstream out;
        ASSERT_THROWS_CONTAINS(vm.run(bad_loop, {}, in, out), "Invalid loop offset");

        cvm::Chunk no_halt;
        uint16_t idx = no_halt.add_constant(cvm::Value::from_int(42));
        no_halt.emit_op(cvm::OpCode::CONST, 1);
        no_halt.emit_u16(idx, 1);
        no_halt.emit_op(cvm::OpCode::PRINT, 1);
        std::ostringstream out2;
        vm.run(no_halt, {}, in, out2);
        ASSERT_EQ(out2.str(), std::string("42\n"));

        cvm::Chunk empty;
        std::ostringstream out3;
        vm.run(empty, {}, in, out3);
        ASSERT_EQ(out3.str(), std::string(""));
    }
}

TEST("vm_operand_and_jump_bounds_checks_both_modes") {
    for (auto mode : {cvm::DispatchMode::Switch, cvm::DispatchMode::Threaded}) {
        auto expect_err = [&](const cvm::Chunk& c, std::string_view substr) {
            cvm::VM vm(false, mode);
            std::istringstream in;
            std::ostringstream out;
            ASSERT_THROWS_CONTAINS(vm.run(c, {}, in, out), substr);
        };

        {
            cvm::Chunk c;
            c.emit_op(cvm::OpCode::CONST, 1);
            c.emit_u16(0, 1);
            expect_err(c, "Constant index out of bounds");
        }
        {
            cvm::Chunk c;
            c.emit_op(cvm::OpCode::GET_LOCAL, 1);
            c.emit_u16(0, 1);
            expect_err(c, "Local slot out of bounds");
        }
        {
            cvm::Chunk c;
            c.emit_op(cvm::OpCode::TRUE, 1);
            c.emit_op(cvm::OpCode::SET_LOCAL, 1);
            c.emit_u16(0, 1);
            expect_err(c, "Local slot out of bounds");
        }
        {
            cvm::Chunk c;
            c.emit_op(cvm::OpCode::GET_GLOBAL, 1);
            c.emit_u16(0, 1);
            expect_err(c, "Global slot out of bounds");
        }
        {
            cvm::Chunk c;
            c.emit_op(cvm::OpCode::TRUE, 1);
            c.emit_op(cvm::OpCode::SET_GLOBAL, 1);
            c.emit_u16(0, 1);
            expect_err(c, "Global slot out of bounds");
        }
        {
            cvm::Chunk c;
            c.emit_op(cvm::OpCode::JMP, 1);
            c.emit_u16(10, 1);
            expect_err(c, "Jump target out of bounds");
        }
        {
            cvm::Chunk c;
            c.emit_op(cvm::OpCode::FALSE, 1);
            c.emit_op(cvm::OpCode::JMP_IF_FALSE, 1);
            c.emit_u16(10, 1);
            expect_err(c, "Jump target out of bounds");
        }
        {
            cvm::Chunk c;
            c.emit_u8(255, 1);
            expect_err(c, "Unknown opcode");
        }
        {
            cvm::Chunk c;
            c.emit_op(cvm::OpCode::CALL, 1);
            c.emit_u16(0, 1);
            c.emit_u8(0, 1);
            expect_err(c, "Invalid function id");
        }
        {
            cvm::Function callee{"f", 1, cvm::Chunk{}};
            callee.chunk.emit_op(cvm::OpCode::GET_LOCAL, 1);
            callee.chunk.emit_u16(0, 1);
            callee.chunk.emit_op(cvm::OpCode::RET, 1);

            cvm::Chunk entry;
            entry.emit_op(cvm::OpCode::TRUE, 1);
            entry.emit_op(cvm::OpCode::CALL, 1);
            entry.emit_u16(0, 1);
            entry.emit_u8(2, 1); // argc=2 != callee.arity=1

            cvm::VM vm(false, mode);
            std::istringstream in;
            std::ostringstream out;
            ASSERT_THROWS_CONTAINS(vm.run(entry, {callee}, in, out),
                                   "Function call arity mismatch");
        }
        {
            // Callee frame must not consume values below its own frame->base
            cvm::Function target{"target", 1, cvm::Chunk{}};
            target.chunk.emit_op(cvm::OpCode::GET_LOCAL, 1);
            target.chunk.emit_u16(0, 1);
            target.chunk.emit_op(cvm::OpCode::RET, 1);

            cvm::Function caller{"caller", 0, cvm::Chunk{}};
            // Push nothing in caller frame, then call target(argc=1)
            caller.chunk.emit_op(cvm::OpCode::CALL, 1);
            caller.chunk.emit_u16(0, 1);
            caller.chunk.emit_u8(1, 1);
            caller.chunk.emit_op(cvm::OpCode::RET, 1);

            cvm::Chunk entry;
            // Push two values onto script frame before calling caller()
            entry.emit_op(cvm::OpCode::TRUE, 1);
            entry.emit_op(cvm::OpCode::TRUE, 1);
            entry.emit_op(cvm::OpCode::CALL, 1);
            entry.emit_u16(1, 1);
            entry.emit_u8(0, 1);
            entry.emit_op(cvm::OpCode::HALT, 1);

            cvm::VM vm(false, mode);
            std::istringstream in;
            std::ostringstream out;
            ASSERT_THROWS_CONTAINS(vm.run(entry, {target, caller}, in, out),
                                   "Stack underflow on call");
        }
    }
}

TEST("chunk_table_65536_capacity_bounds") {
    cvm::Chunk c;
    for (int i = 0; i < 65536; ++i) {
        uint16_t idx = c.add_constant(cvm::Value::from_int(i));
        ASSERT_EQ(idx, static_cast<uint16_t>(i));
    }
    ASSERT_THROWS_CONTAINS(c.add_constant(cvm::Value::from_int(65536)),
                           "Constant pool overflow");

    for (int i = 0; i < 65536; ++i) {
        uint16_t slot = c.add_global("g" + std::to_string(i));
        ASSERT_EQ(slot, static_cast<uint16_t>(i));
    }
    ASSERT_THROWS_CONTAINS(c.add_global("g_overflow"),
                           "Global variable limit overflow");
}

TEST("optimizer_double_negation_on_comparisons_preserved") {
    const std::string src =
        "let x = 5;\n"
        "print !!(x < 10);\n"
        "print !!(x <= 5);\n"
        "print !!(x > 10);\n"
        "print !!(x >= 5);\n"
        "print !!(x == 5);\n"
        "print !!(x != 5);\n";
    assert_all_modes(src, "true\ntrue\nfalse\ntrue\ntrue\nfalse\n");
}

TEST("semantic_errors_survive_dead_branch_elimination") {
    for (bool opt : {false, true}) {
        auto compile_src = [&](std::string_view src) {
            auto ast = cvm::Parser(cvm::Lexer(src).tokenize()).parse();
            cvm::Compiler compiler;
            return compiler.compile_program(ast, false, opt);
        };
        ASSERT_THROWS_CONTAINS(compile_src("if(false){ print missing; }"), "undeclared variable");
        ASSERT_THROWS_CONTAINS(compile_src("while(false){ missing(); }"), "undefined function");
        ASSERT_THROWS_CONTAINS(compile_src("if(false){ return 1; }"), "outside a function");
        ASSERT_THROWS_CONTAINS(compile_src("if(false){ let x=1; let x=2; }"), "already declared");
        ASSERT_THROWS_CONTAINS(compile_src("if(true){} else { fn f(){} }"), "nested function");
        ASSERT_THROWS_CONTAINS(compile_src("fn f(x){} if(false){ f(); }"), "expects 1 argument");
        ASSERT_THROWS_CONTAINS(compile_src("fn f(x,x){}"), "already declared");
    }
    assert_all_modes("if(false){ print 1/0; } else { print 42; }", "42\n");
}

TEST("uninitialized_globals_and_strict_input") {
    for (bool opt : {false, true}) {
        for (auto mode : {cvm::DispatchMode::Switch, cvm::DispatchMode::Threaded}) {
            ASSERT_THROWS_CONTAINS(run_source("print x; let x=1;", mode, opt), "uninitialized global");
            ASSERT_THROWS_CONTAINS(run_source("let x=x;", mode, opt), "uninitialized global");
            ASSERT_THROWS_CONTAINS(run_source("x; let x=1;", mode, opt), "uninitialized global");
            ASSERT_THROWS_CONTAINS(run_source("print input;", mode, opt, "123abc"), "Invalid integer input");
            ASSERT_THROWS_CONTAINS(run_source("print input;", mode, opt, "+-1"), "Invalid integer input");
            ASSERT_THROWS_CONTAINS(run_source("print input;", mode, opt, "9223372036854775808"), "Invalid integer input");
            cvm::Compiler compiler;
            cvm::VM vm(false, mode);
            auto eval = [&](std::string_view src) {
                auto ast = cvm::Parser(cvm::Lexer(src).tokenize()).parse();
                auto entry = compiler.compile_program(ast, true, opt);
                std::istringstream in;
                std::ostringstream out;
                vm.run(entry, compiler.functions(), in, out, false);
                return out.str();
            };
            ASSERT_THROWS_CONTAINS(eval("let x=1/0;"), "Division by zero");
            ASSERT_THROWS_CONTAINS(eval("print x;"), "uninitialized global");
            ASSERT_EQ(eval("let x=nil;"), std::string(""));
            ASSERT_EQ(eval("print x;"), std::string("nil\n"));
            ASSERT_EQ(eval("let x=5;"), std::string(""));
            ASSERT_THROWS_CONTAINS(eval("let x=1/0;"), "Division by zero");
            ASSERT_EQ(eval("print x;"), std::string("5\n"));
        }
    }
    assert_all_modes("print input; print input;", "42\n-9223372036854775808\n", "+42 -9223372036854775808");
}

TEST("malformed_bytecode_validation_and_trace") {
    cvm::Chunk truncated;
    truncated.emit_op(cvm::OpCode::CONST, 1);
    ASSERT_THROWS_CONTAINS(cvm::optimize_chunk(truncated), "Truncated u16");
    std::ostringstream out;
    ASSERT_THROWS_CONTAINS(truncated.disassemble_instruction(0, out), "Truncated u16");
    cvm::Chunk bad_const;
    bad_const.emit_op(cvm::OpCode::CONST, 1);
    bad_const.emit_u16(500, 1);
    ASSERT_THROWS_CONTAINS(bad_const.disassemble_instruction(0, out), "Constant index out of bounds");
    cvm::VM trace(true, cvm::DispatchMode::Switch);
    std::istringstream in;
    ASSERT_THROWS_CONTAINS(trace.run(bad_const, {}, in, out), "Constant index out of bounds");

    cvm::Chunk bad_jump;
    bad_jump.emit_op(cvm::OpCode::JMP, 1);
    bad_jump.emit_u16(1, 1);
    bad_jump.emit_op(cvm::OpCode::CONST, 1);
    bad_jump.emit_u16(bad_jump.add_constant(cvm::Value::from_int(1)), 1);
    bad_jump.emit_op(cvm::OpCode::HALT, 1);
    ASSERT_THROWS_CONTAINS(cvm::optimize_chunk(bad_jump), "instruction boundary");
    for (auto mode : {cvm::DispatchMode::Switch, cvm::DispatchMode::Threaded}) {
        cvm::VM vm(false, mode);
        ASSERT_THROWS_CONTAINS(vm.run(bad_jump, {}, in, out), "instruction boundary");
        cvm::Chunk entry;
        entry.emit_op(cvm::OpCode::CALL, 1);
        entry.emit_u16(0, 1);
        entry.emit_u8(0, 1);
        entry.emit_op(cvm::OpCode::HALT, 1);
        cvm::Function fn{"bad", 0, {}};
        ASSERT_THROWS_CONTAINS(vm.run(entry, {fn}, in, out), "Function ended without RET");
        fn.chunk.emit_op(cvm::OpCode::HALT, 1);
        ASSERT_THROWS_CONTAINS(vm.run(entry, {fn}, in, out), "HALT inside a function");
    }
}

TEST("cache_replacement_and_token_stream_validation") {
    cvm::Chunk c;
    c.add_constant(cvm::Value::from_int(10));
    c.replace_constants({cvm::Value::from_int(20)});
    ASSERT_EQ(c.add_constant(cvm::Value::from_int(10)), uint16_t{1});
    ASSERT_EQ(c.constants()[1].as_int(), int64_t{10});
    c.add_global("old");
    c.replace_global_names({"new"});
    ASSERT_EQ(c.add_global("old"), uint16_t{1});
    ASSERT_EQ(c.global_names()[1], std::string("old"));
    std::vector<cvm::Token> empty;
    ASSERT_THROWS_CONTAINS(cvm::Parser(empty), "missing EOF");
    auto tokens = cvm::Lexer("print 1;").tokenize();
    tokens.pop_back();
    ASSERT_THROWS_CONTAINS(cvm::Parser(tokens), "missing EOF");
    auto ast = cvm::Parser(cvm::Lexer("print 1;").tokenize()).parse();
    ASSERT_EQ(ast.size(), size_t{1});
}

} // namespace

int main() {
    int passed = 0;
    int failed = 0;

    for (const auto& tc : registry()) {
        try {
            tc.fn();
            std::cout << "[PASS] " << tc.name << "\n";
            ++passed;
        } catch (const std::exception& ex) {
            std::cerr << "[FAIL] " << tc.name << ": " << ex.what() << "\n";
            ++failed;
        }
    }

    std::cout << "\n" << passed << " passed, " << failed << " failed ("
              << registry().size() << " total)\n";
    return failed == 0 ? 0 : 1;
}
