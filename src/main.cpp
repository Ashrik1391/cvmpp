#include "compiler.hpp"
#include "lexer.hpp"
#include "optimizer.hpp"
#include "parser.hpp"
#include "vm.hpp"

#include <chrono>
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
              << "  --bench              Print VM execution time (ms) to stderr\n"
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
        if (flags.enable_opt) cvm::optimize_ast(ast);
        if (flags.show_ast) cvm::print_ast(ast);

        cvm::Compiler compiler;
        cvm::Chunk chunk = compiler.compile(ast, /*repl_print_expr=*/false, flags.enable_opt);
        if (flags.show_disasm) disassemble_all(chunk, compiler, flags.file_path);

        cvm::VM vm(flags.trace_vm, flags.dispatch);
        auto t0 = std::chrono::steady_clock::now();
        vm.run(chunk, compiler.functions());
        auto t1 = std::chrono::steady_clock::now();

        if (flags.bench) {
            double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            std::cerr << "[bench] dispatch="
                      << (flags.dispatch == cvm::DispatchMode::Threaded ? "threaded" : "switch")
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

    while (true) {
        std::cout << (buffer.empty() ? "cvm> " : "...  ") << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) {
            std::cout << "\n";
            break;
        }

        if (buffer.empty()) {
            if (line == ":quit" || line == ":exit") break;
            if (line == ":help") {
                std::cout << "Commands: :tokens :ast :disasm :trace :opt :reset :quit\n";
                continue;
            }
            if (line == ":tokens") { flags.show_tokens = !flags.show_tokens; std::cout << "tokens=" << flags.show_tokens << "\n"; continue; }
            if (line == ":ast")    { flags.show_ast = !flags.show_ast;       std::cout << "ast=" << flags.show_ast << "\n"; continue; }
            if (line == ":disasm") { flags.show_disasm = !flags.show_disasm; std::cout << "disasm=" << flags.show_disasm << "\n"; continue; }
            if (line == ":trace")  { flags.trace_vm = !flags.trace_vm; vm.set_trace(flags.trace_vm); std::cout << "trace=" << flags.trace_vm << "\n"; continue; }
            if (line == ":opt")    { flags.enable_opt = !flags.enable_opt;   std::cout << "opt=" << flags.enable_opt << "\n"; continue; }
            if (line == ":reset")  { compiler.reset(); vm.reset(); std::cout << "State reset.\n"; continue; }
            if (line.empty()) continue;
        }

        for (size_t i = 0; i < line.size(); ++i) {
            if (line[i] == '/' && i + 1 < line.size() && line[i + 1] == '/') break;
            if (line[i] == '{') ++brace_depth;
            else if (line[i] == '}' && brace_depth > 0) --brace_depth;
        }
        buffer += line + "\n";
        if (brace_depth > 0) continue;
        brace_depth = 0;

        try {
            cvm::Lexer lexer(buffer);
            auto tokens = lexer.tokenize();
            if (flags.show_tokens) {
                for (const auto& t : tokens) std::cout << t << "\n";
            }

            cvm::Parser parser(tokens);
            auto ast = parser.parse();
            if (flags.enable_opt) cvm::optimize_ast(ast);
            if (flags.show_ast) cvm::print_ast(ast);

            cvm::Chunk chunk = compiler.compile(ast, /*repl_print_expr=*/true, flags.enable_opt);
            if (flags.show_disasm) disassemble_all(chunk, compiler, "repl");

            vm.run(chunk, compiler.functions(), std::cin, std::cout, /*reset_globals=*/false);
        } catch (const std::exception& ex) {
            std::cerr << ex.what() << "\n";
        }
        buffer.clear();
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
#if !defined(__GNUC__) && !defined(__clang__)
            std::cerr << "Warning: threaded dispatch unsupported on this compiler; using switch\n";
#endif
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
            flags.file_path = arg;
        }
    }

    return flags.file_path.empty() ? run_repl(flags) : run_file(flags);
}
