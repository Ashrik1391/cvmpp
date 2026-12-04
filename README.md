# CVM++

A compact, header-only C++20 stack-based bytecode compiler and virtual machine with AST constant folding, peephole bytecode optimization, interactive REPL, disassembler, and both `switch`-based and computed-`goto` threaded dispatch.

## Features

- **Lexing & Recursive-Descent Parsing** into a `std::variant`-based AST ([lexer.hpp](src/lexer.hpp), [parser.hpp](src/parser.hpp), [ast.hpp](src/ast.hpp))
- **Two-Stage Optimizer** ([optimizer.hpp](src/optimizer.hpp)):
  - **AST pass**: overflow-safe 64-bit integer and boolean constant folding, plus dead `if`/`while` branch elimination
  - **Bytecode peephole pass** (up to 8 fixpoint iterations): negation fusion (`GT+NOT -> LE`, `LE+NOT -> GT`, `LT+NOT -> GE`, `GE+NOT -> LT`, `EQ+NOT -> NEQ`, `NEQ+NOT -> EQ`), pure-push + `POP` removal, unreachable code elimination after `RET`/`JMP`/`HALT`, jump target remapping, and unreferenced constant compaction (with hash-indexed constant-pool deduplication during codegen)
- **Stack VM** ([vm.hpp](src/vm.hpp)):
  - Tagged `Value` representation (`nil`, 64-bit signed `int`, `bool`)
  - First-order functions with call frames (`MAX_CALL_DEPTH = 1024`)
  - Dual dispatch loops: computed-`goto` threaded dispatch (`--dispatch=threaded`, default on GCC/Clang) and standard `switch` dispatch (`--dispatch=switch`)
  - Stack & instruction tracing (`--trace`), bytecode disassembly (`--disasm`), and interactive REPL

## Building & Testing

### Make

```sh
# Debug build with ASan + UBSan (-g -O1 -fsanitize=address,undefined)
make

# Release build (-O3 -DNDEBUG)
make release

# Build and run the C++ test suite under ASan + UBSan
make test

# Remove build artifacts
make clean
```

### CMake

```sh
# Standard build and CTest
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure

# With ASan + UBSan enabled
cmake -S . -B build -DCVM_ENABLE_SANITIZERS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

## Usage

```sh
./cvm [file.cvm] [options]
```

Running `./cvm` with no file argument starts the interactive REPL.

### CLI Options

| Flag | Description |
| --- | --- |
| `--tokens` | Print lexer token stream |
| `--ast` | Print Abstract Syntax Tree (after AST optimization, unless `--no-opt`) |
| `--disasm` | Print compiled bytecode disassembly for all functions and top-level chunk |
| `--trace` | Trace VM stack and instructions during execution (uses switch loop) |
| `--no-opt` | Disable AST constant folding, constant deduplication, and bytecode peephole pass |
| `--dispatch=threaded` | Use computed-`goto` VM dispatch (default on GCC/Clang; falls back to `switch` with a warning on other compilers) |
| `--dispatch=switch` | Use standard `switch`-case VM dispatch |
| `--bench` | Print VM run time (including bytecode validation and execution) in milliseconds to `stderr` |
| `-h`, `--help` | Show help message |

### REPL Commands

Inside the interactive REPL (`./cvm`), statements are semicolon-terminated and multi-line brace/parenthesis blocks are buffered automatically. A completed top-level `if` without a final `else` waits at the `else or blank>` prompt. Enter an `else` branch or submit a blank line to execute the pending conditional. A comment after a bare `else` is allowed, as are comments and blank lines before its block. Other nonblank lines at the pending prompt are rejected and must be re-entered after submission. Always submit the conditional before supplying runtime `input` or entering another statement.

- `:help` — list REPL commands
- `:tokens`, `:ast`, `:disasm`, `:trace`, `:opt` — toggle diagnostic/optimization flags
- `:reset` — clear compiler symbol tables and VM state
- `:quit` / `:exit` — exit the REPL

### Examples

```sh
# Compare unoptimized vs optimized bytecode on opt_demo.cvm
./cvm examples/opt_demo.cvm --no-opt --disasm
./cvm examples/opt_demo.cvm --disasm

# Run recursive Fibonacci and GCD/mutual-recursion examples
./cvm examples/rec_fib.cvm
./cvm examples/gcd.cvm

# Programs reading integer input from stdin
echo 97 | ./cvm examples/prime.cvm
echo 10 | ./cvm examples/sum.cvm
```

## Language Grammar

Comments begin with `//` and extend to the end of the line. Integer literals are signed 64-bit integers (`int64_t`), and identifiers match `[A-Za-z_][A-Za-z0-9_]*`.

Notes on language semantics:
- `INT64_MIN` (`-9223372036854775808`) cannot be written as a single literal because unary `-` is applied after lexing an unsigned literal capped at `INT64_MAX`; construct it as `-9223372036854775807 - 1`.
- `input` reads one complete whitespace-delimited signed 64-bit integer from `stdin`; malformed tokens are rejected without poisoning subsequent REPL input.
- Global names are registered before code generation to support forward references in function bodies. Reading a global before its first successful assignment raises a runtime error. In the REPL, earlier successful effects persist after runtime errors; a failed new declaration remains uninitialized, while a failed rebinding preserves the old value.
- Top-level `let` rejects duplicate declarations in source files, while allowing rebinding across interactive REPL inputs; block-scoped `let` always rejects duplicates in the same scope.

```ebnf
program     := stmt* EOF ;

stmt        := fn_decl
             | let_stmt
             | return_stmt
             | print_stmt
             | if_stmt
             | while_stmt
             | block
             | assign_stmt
             | expr_stmt ;

fn_decl     := "fn" IDENT "(" param_list? ")" block ;   (* top-level only, <= 255 params *)
param_list  := IDENT ( "," IDENT )* ;
let_stmt    := "let" IDENT "=" expr ";" ;
assign_stmt := IDENT "=" expr ";" ;
return_stmt := "return" expr? ";" ;
print_stmt  := "print" expr ";" ;
if_stmt     := "if" "(" expr ")" block ( "else" ( if_stmt | block ) )? ;
while_stmt  := "while" "(" expr ")" block ;
block       := "{" stmt* "}" ;
expr_stmt   := expr ";" ;

expr        := equality ;
equality    := comparison ( ( "==" | "!=" ) comparison )* ;
comparison  := term ( ( "<" | "<=" | ">" | ">=" ) term )* ;
term        := factor ( ( "+" | "-" ) factor )* ;
factor      := unary ( ( "*" | "/" | "%" ) unary )* ;
unary       := ( "-" | "!" ) unary | primary ;
primary     := INT
             | "true"
             | "false"
             | "nil"
             | "input"
             | IDENT ( "(" arg_list? ")" )?          (* <= 255 args *)
             | "(" expr ")" ;
arg_list    := expr ( "," expr )* ;
```

## C++ API invariants

Use `Compiler::compile_program(ast, repl, enable_opt)` for the complete source pipeline; it validates the original AST before branch elimination. `Compiler::compile` is the lower-level bytecode generation API and does not perform AST optimization. Chunk constant and global-name tables are read-only through `constants()` and `global_names()`; use `add_constant`, `add_global`, or the corresponding `replace_*` methods to update them safely. The VM, optimizer and disassembler validate bytecode structure; function frames must terminate with `RET`. Structural validation is not a complete control-flow or operand-stack verifier, so arbitrary bytecode should not be treated as trusted or sandboxed.

## Bytecode ISA

Multi-byte `u16` operands are encoded in big-endian order.

| Opcode | Byte | Disassembly | Size | Operands | Stack Effect & Semantics |
| --- | --- | --- | --- | --- | --- |
| `CONST` | `0x00` | `OP_CONST` | 3 B | `u16 idx` | `-> val`; pushes `constants[idx]` |
| `TRUE` | `0x01` | `OP_TRUE` | 1 B | — | `-> true` |
| `FALSE` | `0x02` | `OP_FALSE` | 1 B | — | `-> false` |
| `NIL` | `0x03` | `OP_NIL` | 1 B | — | `-> nil` |
| `POP` | `0x04` | `OP_POP` | 1 B | — | `v ->` |
| `GET_LOCAL` | `0x05` | `OP_GET_LOCAL` | 3 B | `u16 slot` | `-> stack[base + slot]` |
| `SET_LOCAL` | `0x06` | `OP_SET_LOCAL` | 3 B | `u16 slot` | `v ->`; stores `stack[base + slot] = v` |
| `GET_GLOBAL` | `0x07` | `OP_GET_GLOBAL` | 3 B | `u16 slot` | `-> globals[slot]` |
| `SET_GLOBAL` | `0x08` | `OP_SET_GLOBAL` | 3 B | `u16 slot` | `v ->`; stores `globals[slot] = v` |
| `ADD` | `0x09` | `OP_ADD` | 1 B | — | `a, b -> a + b` (int; traps signed overflow) |
| `SUB` | `0x0A` | `OP_SUB` | 1 B | — | `a, b -> a - b` (int; traps signed overflow) |
| `MUL` | `0x0B` | `OP_MUL` | 1 B | — | `a, b -> a * b` (int; traps signed overflow) |
| `DIV` | `0x0C` | `OP_DIV` | 1 B | — | `a, b -> a / b` (int; traps `/ 0` and `INT64_MIN / -1`) |
| `MOD` | `0x0D` | `OP_MOD` | 1 B | — | `a, b -> a % b` (int; traps `% 0` and `INT64_MIN % -1`) |
| `NEG` | `0x0E` | `OP_NEG` | 1 B | — | `a -> -a` (int; traps `-INT64_MIN` overflow) |
| `NOT` | `0x0F` | `OP_NOT` | 1 B | — | `a -> !a` (bool) |
| `EQ` | `0x10` | `OP_EQ` | 1 B | — | `a, b -> a == b` (any `Value`, kind + payload) |
| `NEQ` | `0x11` | `OP_NEQ` | 1 B | — | `a, b -> a != b` (any `Value`, kind + payload) |
| `LT` | `0x12` | `OP_LT` | 1 B | — | `a, b -> a < b` (int) |
| `LE` | `0x13` | `OP_LE` | 1 B | — | `a, b -> a <= b` (int) |
| `GT` | `0x14` | `OP_GT` | 1 B | — | `a, b -> a > b` (int) |
| `GE` | `0x15` | `OP_GE` | 1 B | — | `a, b -> a >= b` (int) |
| `JMP` | `0x16` | `OP_JMP` | 3 B | `u16 off` | `ip += off` |
| `JMP_IF_FALSE` | `0x17` | `OP_JMP_IF_FALSE` | 3 B | `u16 off` | `cond ->`; if `!cond` (bool), `ip += off` |
| `LOOP` | `0x18` | `OP_LOOP` | 3 B | `u16 off` | `ip -= off` |
| `CALL` | `0x19` | `OP_CALL` | 4 B | `u16 fn_id, u8 argc` | checks `argc == fn.arity`, pushes `CallFrame` for `functions[fn_id]` (`base = stack.size() - arity`) |
| `RET` | `0x1A` | `OP_RET` | 1 B | — | `v ->`; pops frame, resets stack to `base`, pushes `v` |
| `INPUT` | `0x1B` | `OP_INPUT` | 1 B | — | `-> int` read from input stream |
| `PRINT` | `0x1C` | `OP_PRINT` | 1 B | — | `v ->`; prints `v` followed by `\n` |
| `HALT` | `0x1D` | `OP_HALT` | 1 B | — | halts execution |

## Benchmarks

**Historical baseline:** the measurements below predate the correctness-audit changes. The current `--bench` timer includes bytecode validation, VM initialization, execution and cleanup; it excludes lexing, parsing and compilation. Re-run the measurements on the updated release build before quoting them as current results.

Measured on **Apple M4** (`Darwin arm64`), compiled with **Apple clang 21.0.0** (`make release`: `-std=c++20 -Wall -Wextra -Wpedantic -O3 -DNDEBUG`) running [examples/bench_fib.cvm](examples/bench_fib.cvm) (`fib(30) == 832040`), across 3 consecutive runs per configuration:

| Dispatch Mode | Optimizer | Run 1 (ms) | Run 2 (ms) | Run 3 (ms) | Median (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| `--dispatch=switch` | `--no-opt` (off) | 155.02 | 120.63 | 120.70 | **120.70** |
| `--dispatch=switch` | on (default) | 105.63 | 105.93 | 104.39 | **105.63** |
| `--dispatch=threaded` | `--no-opt` (off) | 92.42 | 93.64 | 92.58 | **92.58** |
| `--dispatch=threaded` | on (default) | 82.97 | 83.83 | 83.82 | **83.82** |

Peephole fusion (turning `n <= 1` from `OP_CONST 1; OP_GT; OP_NOT` into `OP_CONST 1; OP_LE`) and computed-`goto` threaded dispatch together reduce `fib(30)` runtime from `120.70 ms` median (`switch` + `--no-opt`) to `83.82 ms` median (`threaded` + optimizer enabled).

On [examples/opt_demo.cvm](examples/opt_demo.cvm), the optimizer shrinks the compiled top-level chunk from **66 bytes** (`--no-opt`) down to **19 bytes** (71.2% reduction).
