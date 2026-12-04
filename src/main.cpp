#include "compiler.hpp"
#include "lexer.hpp"
#include "optimizer.hpp"
#include "parser.hpp"
#include "vm.hpp"

#include <chrono>
#include <cctype>
#include <limits>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>

struct CliFlags {
    bool show_tokens = false;
    bool show_ast = false;
    bool show_disasm = false;
    bool trace_vm = false;
    bool enable_opt = true;
    bool bench = false;
    cvm::DispatchMode dispatch = cvm::DispatchMode::Threaded;
    std::string file_path;
};

static void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [file.cvm] [options]\n"
              << "  No file argument launches the interactive REPL.\n\n"
              << "Options:\n"
              << "  --tokens             Print lexer token stream\n"
              << "  --ast                Print Abstract Syntax Tree (after optimization)\n"
              << "  --disasm             Print compiled bytecode disassembly\n"
              << "  --trace              Trace VM stack & instructions during execution\n"
              << "  --no-opt             Disable AST constant folding & bytecode peephole pass\n"
              << "  --dispatch=threaded  Use computed-goto VM dispatch (default)\n"
              << "  --dispatch=switch    Use standard switch-case VM dispatch\n"
              << "  --bench              Print VM run time, including validation (ms), to stderr\n"
              << "  -h, --help           Show this help message\n";
}

static void disassemble_all(const cvm::Chunk& entry, const cvm::Compiler& compiler,
                            std::string_view entry_name) {
    auto fn_names = compiler.function_names();
    for (const auto& fn : compiler.functions()) {
        fn.chunk.disassemble("fn " + fn.name, std::cout, &fn_names);
    }
    entry.disassemble(entry_name, std::cout, &fn_names);
}

static int run_file(const CliFlags& flags) {
    std::ifstream file(flags.file_path);
    if (!file) {
        std::cerr << "Error: cannot open file '" << flags.file_path << "'\n";
        return 1;
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    std::string source = ss.str();

    try {
        cvm::Lexer lexer(source);
        auto tokens = lexer.tokenize();
        if (flags.show_tokens) {
            std::cout << "== Tokens ==\n";
            for (const auto& t : tokens) std::cout << t << "\n";
        }

        cvm::Parser parser(tokens);
        auto ast = parser.parse();
        cvm::Compiler compiler;
        cvm::Chunk chunk = compiler.compile_program(ast, /*repl_print_expr=*/false, flags.enable_opt);
        if (flags.show_ast) cvm::print_ast(ast);
        if (flags.show_disasm) disassemble_all(chunk, compiler, flags.file_path);

        cvm::VM vm(flags.trace_vm, flags.dispatch);
        auto t0 = std::chrono::steady_clock::now();
        vm.run(chunk, compiler.functions());
        auto t1 = std::chrono::steady_clock::now();

        if (flags.bench) {
            double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            std::cerr << "[bench] dispatch="
                      << (vm.effective_dispatch() == cvm::DispatchMode::Threaded ? "threaded" : "switch")
                      << " opt=" << (flags.enable_opt ? "on" : "off")
                      << " time=" << std::fixed << std::setprecision(2) << ms << " ms\n";
        }
    } catch (const std::exception& ex) {
        std::cerr << ex.what() << "\n";
        return 1;
    }
    return 0;
}

static int run_repl(CliFlags flags) {
    std::cout << "CVM++ REPL — type statements (semicolon-terminated), :help, or :quit\n";
    cvm::Compiler compiler;
    cvm::VM vm(flags.trace_vm, flags.dispatch);

    std::string buffer;
    int brace_depth = 0;
    int paren_depth = 0;
    bool pending_else = false;
    bool awaiting_else_block = false;

    auto execute_buffer = [&]() {
        if (buffer.empty()) return;
        try {
            cvm::Lexer lexer(buffer);
            auto tokens = lexer.tokenize();
            if (flags.show_tokens)
                for (const auto& t : tokens) std::cout << t << "\n";
            auto ast = cvm::Parser(std::move(tokens)).parse();
            auto chunk = compiler.compile_program(ast, true, flags.enable_opt);
            if (flags.show_ast) cvm::print_ast(ast);
            if (flags.show_disasm) disassemble_all(chunk, compiler, "repl");
            vm.run(chunk, compiler.functions(), std::cin, std::cout, false);
        } catch (const std::exception& ex) {
            std::cerr << ex.what() << "\n";
            if (std::cin.fail() && !std::cin.eof()) {
                std::cin.clear();
                std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
            }
        }
        buffer.clear();
        brace_depth = paren_depth = 0;
        pending_else = false;
        awaiting_else_block = false;
    };

    auto can_accept_else = [&]() {
        try {
            auto ast = cvm::Parser(cvm::Lexer(buffer).tokenize()).parse();
            if (ast.empty()) return false;
            const cvm::Stmt* stmt = ast.back().get();
            while (const auto* branch = std::get_if<cvm::IfStmt>(&stmt->node)) {
                if (!branch->else_branch) return true;
                stmt = branch->else_branch.get();
            }
        } catch (const std::exception&) {
            // Execute the buffer below to report the original parser error.
        }
        return false;
    };

    while (true) {
        std::cout << (pending_else ? "else or blank> " : (buffer.empty() ? "cvm> " : "...  ")) << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) {
            execute_buffer();
            std::cout << "\n";
            break;
        }
        auto first = line.find_first_not_of(" \t\r");
        bool blank = first == std::string::npos;
        bool comment = !blank && line.compare(first, 2, "//") == 0;
        bool starts_else = !blank && line.compare(first, 4, "else") == 0 &&
            (line.size() == first + 4 ||
             (!std::isalnum(static_cast<unsigned char>(line[first + 4])) && line[first + 4] != '_'));

        if (pending_else) {
            if (comment) continue;
            if (blank) {
                execute_buffer();
                continue;
            }
            if (!starts_else) {
                // Never use a runtime input line as implicit source submission.
                std::cerr << "Enter an else branch or a blank line to execute the pending if; line not submitted.\n";
                continue;
            }
            pending_else = false;
        }
        if (awaiting_else_block && (blank || comment)) continue;
        awaiting_else_block = false;

        if (buffer.empty()) {
            if (line == ":quit" || line == ":exit") break;
            if (line == ":help") {
                std::cout << "Commands: :tokens :ast :disasm :trace :opt :reset :quit\n"
                             "Enter an else branch or a blank line to execute a completed if.\n"
                             "Supply runtime input only after submitting the conditional.\n";
                continue;
            }
            if (line == ":tokens") { flags.show_tokens = !flags.show_tokens; std::cout << "tokens=" << flags.show_tokens << "\n"; continue; }
            if (line == ":ast")    { flags.show_ast = !flags.show_ast;       std::cout << "ast=" << flags.show_ast << "\n"; continue; }
            if (line == ":disasm") { flags.show_disasm = !flags.show_disasm; std::cout << "disasm=" << flags.show_disasm << "\n"; continue; }
            if (line == ":trace")  { flags.trace_vm = !flags.trace_vm; vm.set_trace(flags.trace_vm); std::cout << "trace=" << flags.trace_vm << "\n"; continue; }
            if (line == ":opt")    { flags.enable_opt = !flags.enable_opt;   std::cout << "opt=" << flags.enable_opt << "\n"; continue; }
            if (line == ":reset")  { compiler.reset(); vm.reset(); std::cout << "State reset.\n"; continue; }
            if (blank || comment) continue;
        }

        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '/' && i + 1 < line.size() && line[i + 1] == '/') break;
            if (line[i] == '{') ++brace_depth;
            else if (line[i] == '}') --brace_depth;
            else if (line[i] == '(') ++paren_depth;
            else if (line[i] == ')') --paren_depth;
        }
        buffer += line + "\n";
        if (brace_depth > 0 || paren_depth > 0) continue;
        // A bare 'else', including trailing line comments, awaits its block.
        const std::string code_line = line.substr(0, line.find("//"));
        if (starts_else && code_line.find_first_not_of(" \t\r", first + 4) == std::string::npos) {
            awaiting_else_block = true;
            continue;
        }
        if (can_accept_else()) { pending_else = true; continue; }
        execute_buffer();
    }
    return 0;
}

int main(int argc, char** argv) {
    CliFlags flags;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--tokens")                 flags.show_tokens = true;
        else if (arg == "--ast")               flags.show_ast = true;
        else if (arg == "--disasm")            flags.show_disasm = true;
        else if (arg == "--trace")             flags.trace_vm = true;
        else if (arg == "--no-opt")            flags.enable_opt = false;
        else if (arg == "--bench")             flags.bench = true;
        else if (arg == "--dispatch=threaded") {
            flags.dispatch = cvm::DispatchMode::Threaded;
        }
        else if (arg == "--dispatch=switch")   flags.dispatch = cvm::DispatchMode::Switch;
        else if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "Unknown option: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        } else {
            if (!flags.file_path.empty()) {
                std::cerr << "Error: only one source file may be supplied\n";
                return 1;
            }
            flags.file_path = arg;
        }
    }

#if !defined(__GNUC__) && !defined(__clang__)
    if (flags.dispatch == cvm::DispatchMode::Threaded)
        std::cerr << "Warning: threaded dispatch unsupported on this compiler; using switch\n";
#endif
    return flags.file_path.empty() ? run_repl(flags) : run_file(flags);
}
