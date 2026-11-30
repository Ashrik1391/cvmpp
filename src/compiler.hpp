#pragma once

#include "ast.hpp"
#include "chunk.hpp"
#include "optimizer.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cvm {

class Compiler {
public:
    Chunk compile(const std::vector<StmtPtr>& stmts, bool repl_print_expr = false,
                  bool enable_opt = true) {
        CompileCtx ctx = prepare_context(stmts, repl_print_expr, enable_opt);

        for (const auto& s : stmts) {
            if (auto* fn = std::get_if<FnDeclStmt>(&s->node)) {
                compile_function(*fn, s->line, ctx);
            }
        }

        Chunk entry;
        entry.replace_global_names(ctx.global_names);
        ScopeState top_scope{/*in_function=*/false, /*depth=*/0, {}};

        size_t non_fn_count = 0;
        for (const auto& s : stmts) {
            if (!std::holds_alternative<FnDeclStmt>(s->node)) ++non_fn_count;
        }

        for (const auto& s : stmts) {
            if (std::holds_alternative<FnDeclStmt>(s->node)) continue;
            bool auto_print = repl_print_expr && non_fn_count == 1 &&
                              std::holds_alternative<ExprStmt>(s->node);
            compile_stmt(*s, entry, ctx, top_scope, auto_print);
        }

        entry.replace_global_names(ctx.global_names);
        int last_line = stmts.empty() ? 1 : stmts.back()->line;
        entry.emit_op(OpCode::HALT, last_line);

        if (enable_opt) optimize_chunk(entry);

        for (auto& f : ctx.functions) f.chunk.replace_global_names(ctx.global_names);

        globals_ = std::move(ctx.globals);
        global_names_ = std::move(ctx.global_names);
        fn_table_ = std::move(ctx.fn_table);
        functions_ = std::move(ctx.functions);

        return entry;
    }

    // Full source pipeline: validate the original AST before eliminating dead
    // branches. compile() remains the lower-level bytecode codegen API.
    Chunk compile_program(std::vector<StmtPtr>& stmts, bool repl_print_expr = false,
                          bool enable_opt = true) {
        if (enable_opt) {
            validate_program(stmts, repl_print_expr);
            optimize_ast(stmts);
        }
        return compile(stmts, repl_print_expr, enable_opt);
    }

    const std::vector<Function>& functions() const { return functions_; }

    std::vector<std::string> function_names() const {
        std::vector<std::string> names;
        names.reserve(functions_.size());
        for (const auto& f : functions_) names.push_back(f.name);
        return names;
    }

    void reset() {
        globals_.clear();
        global_names_.clear();
        fn_table_.clear();
        functions_.clear();
    }

private:
    struct FnSig { uint16_t id; uint8_t arity; };
    struct Local { std::string name; int depth; };
    struct ScopeState { bool in_function = false; int depth = 0; std::vector<Local> locals; };

    struct CompileCtx {
        std::unordered_map<std::string, uint16_t> globals;
        std::vector<std::string> global_names;
        std::unordered_map<std::string, FnSig> fn_table;
        std::vector<Function> functions;
        bool enable_opt = true;
    };

    std::unordered_map<std::string, uint16_t> globals_;
    std::vector<std::string> global_names_;
    std::unordered_map<std::string, FnSig> fn_table_;
    std::vector<Function> functions_;

    CompileCtx prepare_context(const std::vector<StmtPtr>& stmts, bool repl_print_expr,
                               bool enable_opt) const {
        CompileCtx ctx;
        ctx.globals = globals_;
        ctx.global_names = global_names_;
        ctx.fn_table = fn_table_;
        ctx.functions = functions_;
        ctx.enable_opt = enable_opt;

        std::unordered_set<std::string> defined_in_unit;
        std::unordered_set<std::string> globals_in_unit;
        for (const auto& s : stmts) {
            if (auto* fn = std::get_if<FnDeclStmt>(&s->node)) {
                if (!defined_in_unit.insert(fn->name).second) {
                    throw std::runtime_error("[line " + std::to_string(s->line) +
                                             "] Compile error: duplicate function '" + fn->name + "'");
                }
                auto it = ctx.fn_table.find(fn->name);
                if (it != ctx.fn_table.end()) {
                    if (it->second.arity != fn->params.size()) {
                        throw std::runtime_error(
                            "[line " + std::to_string(s->line) +
                            "] Compile error: Cannot redefine function '" + fn->name +
                            "' with a different arity (expected " +
                            std::to_string(it->second.arity) + ", got " +
                            std::to_string(fn->params.size()) + ")");
                    }
                    uint16_t id = it->second.id;
                    it->second.arity = static_cast<uint8_t>(fn->params.size());
                    ctx.functions[id].arity = static_cast<uint8_t>(fn->params.size());
                } else {
                    if (ctx.functions.size() > UINT16_MAX) {
                        throw std::runtime_error("Function table overflow");
                    }
                    uint16_t id = static_cast<uint16_t>(ctx.functions.size());
                    ctx.fn_table[fn->name] = FnSig{id, static_cast<uint8_t>(fn->params.size())};
                    ctx.functions.push_back(Function{fn->name, static_cast<uint8_t>(fn->params.size()), Chunk{}});
                }
            } else if (auto* l = std::get_if<LetStmt>(&s->node)) {
                if (!globals_in_unit.insert(l->name).second ||
                    (!repl_print_expr && ctx.globals.count(l->name))) {
                    throw std::runtime_error("[line " + std::to_string(s->line) +
                                             "] Compile error: duplicate global variable '" + l->name + "'");
                }
                register_global(l->name, ctx);
            }
        }

        return ctx;
    }

    // Check name resolution, arity and lexical scope without emitting bytecode
    // or imposing code-size limits on code that may later be optimized away.
    void validate_expr(const Expr& e, const CompileCtx& ctx, const ScopeState& scope) const {
        std::visit(Overloaded{
            [&](const VarExpr& v) {
                if (!resolve_local(v.name, scope)) (void)resolve_global(v.name, e.line, ctx);
            },
            [&](const UnaryExpr& u) { validate_expr(*u.operand, ctx, scope); },
            [&](const BinaryExpr& b) {
                validate_expr(*b.left, ctx, scope);
                validate_expr(*b.right, ctx, scope);
            },
            [&](const CallExpr& c) {
                auto it = ctx.fn_table.find(c.callee);
                if (it == ctx.fn_table.end()) {
                    throw std::runtime_error("[line " + std::to_string(e.line) +
                                             "] Compile error: undefined function '" + c.callee + "'");
                }
                if (c.args.size() != it->second.arity) {
                    throw std::runtime_error("[line " + std::to_string(e.line) +
                                             "] Compile error: function '" + c.callee + "' expects " +
                                             std::to_string(it->second.arity) + " argument(s), got " +
                                             std::to_string(c.args.size()));
                }
                for (const auto& arg : c.args) validate_expr(*arg, ctx, scope);
            },
            [](const auto&) {}
        }, e.node);
    }

    void validate_stmt(const Stmt& s, const CompileCtx& ctx, ScopeState& scope) const {
        std::visit(Overloaded{
            [&](const FnDeclStmt&) {
                throw std::runtime_error("[line " + std::to_string(s.line) +
                                         "] Compile error: nested function declarations are not supported");
            },
            [&](const ReturnStmt& r) {
                if (!scope.in_function) throw std::runtime_error("[line " + std::to_string(s.line) +
                                          "] Compile error: cannot use 'return' outside a function");
                if (r.value) validate_expr(*r.value, ctx, scope);
            },
            [&](const LetStmt& l) {
                validate_expr(*l.init, ctx, scope);
                if (scope.depth > 0) declare_local(l.name, s.line, scope);
            },
            [&](const AssignStmt& a) {
                validate_expr(*a.value, ctx, scope);
                if (!resolve_local(a.name, scope)) (void)resolve_global(a.name, s.line, ctx);
            },
            [&](const PrintStmt& p) { validate_expr(*p.value, ctx, scope); },
            [&](const ExprStmt& e) { validate_expr(*e.expr, ctx, scope); },
            [&](const BlockStmt& b) {
                ++scope.depth;
                for (const auto& inner : b.stmts) validate_stmt(*inner, ctx, scope);
                while (!scope.locals.empty() && scope.locals.back().depth == scope.depth)
                    scope.locals.pop_back();
                --scope.depth;
            },
            [&](const IfStmt& i) {
                validate_expr(*i.cond, ctx, scope);
                validate_stmt(*i.then_branch, ctx, scope);
                if (i.else_branch) validate_stmt(*i.else_branch, ctx, scope);
            },
            [&](const WhileStmt& w) {
                validate_expr(*w.cond, ctx, scope);
                validate_stmt(*w.body, ctx, scope);
            }
        }, s.node);
    }

    void validate_program(const std::vector<StmtPtr>& stmts, bool repl_print_expr) const {
        auto ctx = prepare_context(stmts, repl_print_expr, true);
        for (const auto& s : stmts) {
            if (const auto* fn = std::get_if<FnDeclStmt>(&s->node)) {
                ScopeState scope{true, 1, {}};
                for (const auto& param : fn->params) declare_local(param, s->line, scope);
                const auto& body = std::get<BlockStmt>(fn->body->node);
                for (const auto& inner : body.stmts) validate_stmt(*inner, ctx, scope);
            }
        }
        ScopeState scope{false, 0, {}};
        for (const auto& s : stmts) {
            if (!std::holds_alternative<FnDeclStmt>(s->node)) validate_stmt(*s, ctx, scope);
        }
    }

    std::optional<uint16_t> resolve_local(const std::string& name, const ScopeState& scope) const {
        for (int i = static_cast<int>(scope.locals.size()) - 1; i >= 0; --i) {
            if (scope.locals[static_cast<size_t>(i)].name == name) {
                return static_cast<uint16_t>(i);
            }
        }
        return std::nullopt;
    }

    uint16_t resolve_global(const std::string& name, int line, const CompileCtx& ctx) const {
        auto it = ctx.globals.find(name);
        if (it == ctx.globals.end()) {
            throw std::runtime_error("[line " + std::to_string(line) +
                                     "] Compile error: undeclared variable '" + name + "'");
        }
        return it->second;
    }

    uint16_t register_global(const std::string& name, CompileCtx& ctx) const {
        auto it = ctx.globals.find(name);
        if (it != ctx.globals.end()) return it->second;
        if (ctx.global_names.size() > UINT16_MAX) {
            throw std::runtime_error("Global variable limit overflow");
        }
        uint16_t slot = static_cast<uint16_t>(ctx.global_names.size());
        ctx.globals[name] = slot;
        ctx.global_names.push_back(name);
        return slot;
    }

    uint16_t declare_global(const std::string& name, Chunk& chunk, CompileCtx& ctx) const {
        uint16_t slot = register_global(name, ctx);
        chunk.add_global(name);
        return slot;
    }

    void declare_local(const std::string& name, int line, ScopeState& scope) const {
        for (int i = static_cast<int>(scope.locals.size()) - 1; i >= 0; --i) {
            const auto& loc = scope.locals[static_cast<size_t>(i)];
            if (loc.depth < scope.depth) break;
            if (loc.name == name) {
                throw std::runtime_error("[line " + std::to_string(line) +
                                         "] Compile error: variable '" + name +
                                         "' already declared in this scope");
            }
        }
        if (scope.locals.size() > UINT16_MAX) {
            throw std::runtime_error("Too many local variables in function");
        }
        scope.locals.push_back(Local{name, scope.depth});
    }

    void end_scope(Chunk& chunk, ScopeState& scope, int line) const {
        while (!scope.locals.empty() && scope.locals.back().depth == scope.depth) {
            chunk.emit_op(OpCode::POP, line);
            scope.locals.pop_back();
        }
        --scope.depth;
    }

    void compile_function(const FnDeclStmt& fn, int line, CompileCtx& ctx) const {
        uint16_t id = ctx.fn_table.at(fn.name).id;
        Chunk fn_chunk;
        fn_chunk.replace_global_names(ctx.global_names);

        ScopeState scope{/*in_function=*/true, /*depth=*/1, {}};
        for (const auto& param : fn.params) declare_local(param, line, scope);

        const auto& body_block = std::get<BlockStmt>(fn.body->node);
        for (const auto& inner : body_block.stmts) {
            compile_stmt(*inner, fn_chunk, ctx, scope, false);
        }

        fn_chunk.emit_op(OpCode::NIL, line);
        fn_chunk.emit_op(OpCode::RET, line);
        if (ctx.enable_opt) optimize_chunk(fn_chunk);
        ctx.functions[id].chunk = std::move(fn_chunk);
    }

    void compile_expr(const Expr& e, Chunk& chunk, const CompileCtx& ctx,
                      const ScopeState& scope) const {
        std::visit(Overloaded{
            [&](const IntLit& n) {
                uint16_t idx = chunk.add_constant(Value::from_int(n.value), ctx.enable_opt);
                chunk.emit_op(OpCode::CONST, e.line);
                chunk.emit_u16(idx, e.line);
            },
            [&](const BoolLit& b) {
                chunk.emit_op(b.value ? OpCode::TRUE : OpCode::FALSE, e.line);
            },
            [&](const NilLit&) { chunk.emit_op(OpCode::NIL, e.line); },
            [&](const InputExpr&) { chunk.emit_op(OpCode::INPUT, e.line); },
            [&](const VarExpr& v) {
                if (auto slot = resolve_local(v.name, scope)) {
                    chunk.emit_op(OpCode::GET_LOCAL, e.line);
                    chunk.emit_u16(*slot, e.line);
                } else {
                    uint16_t gslot = resolve_global(v.name, e.line, ctx);
                    chunk.emit_op(OpCode::GET_GLOBAL, e.line);
                    chunk.emit_u16(gslot, e.line);
                }
            },
            [&](const UnaryExpr& u) {
                compile_expr(*u.operand, chunk, ctx, scope);
                if (u.op == TokenKind::Minus)     chunk.emit_op(OpCode::NEG, e.line);
                else if (u.op == TokenKind::Bang) chunk.emit_op(OpCode::NOT, e.line);
            },
            [&](const BinaryExpr& b) {
                compile_expr(*b.left, chunk, ctx, scope);
                compile_expr(*b.right, chunk, ctx, scope);
                switch (b.op) {
                    case TokenKind::Plus:         chunk.emit_op(OpCode::ADD, e.line); break;
                    case TokenKind::Minus:        chunk.emit_op(OpCode::SUB, e.line); break;
                    case TokenKind::Star:         chunk.emit_op(OpCode::MUL, e.line); break;
                    case TokenKind::Slash:        chunk.emit_op(OpCode::DIV, e.line); break;
                    case TokenKind::Percent:      chunk.emit_op(OpCode::MOD, e.line); break;
                    case TokenKind::EqualEqual:   chunk.emit_op(OpCode::EQ, e.line); break;
                    case TokenKind::BangEqual:
                        chunk.emit_op(OpCode::EQ, e.line);
                        chunk.emit_op(OpCode::NOT, e.line);
                        break;
                    case TokenKind::Less:         chunk.emit_op(OpCode::LT, e.line); break;
                    case TokenKind::LessEqual:
                        chunk.emit_op(OpCode::GT, e.line);
                        chunk.emit_op(OpCode::NOT, e.line);
                        break;
                    case TokenKind::Greater:      chunk.emit_op(OpCode::GT, e.line); break;
                    case TokenKind::GreaterEqual:
                        chunk.emit_op(OpCode::LT, e.line);
                        chunk.emit_op(OpCode::NOT, e.line);
                        break;
                    default:
                        throw std::runtime_error("[line " + std::to_string(e.line) +
                                                 "] Compile error: unsupported binary operator");
                }
            },
            [&](const CallExpr& c) {
                auto it = ctx.fn_table.find(c.callee);
                if (it == ctx.fn_table.end()) {
                    throw std::runtime_error("[line " + std::to_string(e.line) +
                                             "] Compile error: undefined function '" + c.callee + "'");
                }
                if (c.args.size() != it->second.arity) {
                    throw std::runtime_error("[line " + std::to_string(e.line) +
                                             "] Compile error: function '" + c.callee + "' expects " +
                                             std::to_string(it->second.arity) + " argument(s), got " +
                                             std::to_string(c.args.size()));
                }
                for (const auto& arg : c.args) compile_expr(*arg, chunk, ctx, scope);
                chunk.emit_op(OpCode::CALL, e.line);
                chunk.emit_u16(it->second.id, e.line);
                chunk.emit_u8(static_cast<uint8_t>(c.args.size()), e.line);
            }
        }, e.node);
    }

    void compile_stmt(const Stmt& s, Chunk& chunk, CompileCtx& ctx,
                      ScopeState& scope, bool auto_print) const {
        std::visit(Overloaded{
            [&](const FnDeclStmt&) {
                throw std::runtime_error("[line " + std::to_string(s.line) +
                                         "] Compile error: nested function declarations are not supported");
            },
            [&](const ReturnStmt& r) {
                if (!scope.in_function) {
                    throw std::runtime_error("[line " + std::to_string(s.line) +
                                             "] Compile error: cannot use 'return' outside a function");
                }
                if (r.value) compile_expr(*r.value, chunk, ctx, scope);
                else chunk.emit_op(OpCode::NIL, s.line);
                chunk.emit_op(OpCode::RET, s.line);
            },
            [&](const LetStmt& l) {
                compile_expr(*l.init, chunk, ctx, scope);
                if (scope.depth > 0) {
                    declare_local(l.name, s.line, scope);
                } else {
                    uint16_t slot = declare_global(l.name, chunk, ctx);
                    chunk.emit_op(OpCode::SET_GLOBAL, s.line);
                    chunk.emit_u16(slot, s.line);
                }
            },
            [&](const AssignStmt& a) {
                compile_expr(*a.value, chunk, ctx, scope);
                if (auto slot = resolve_local(a.name, scope)) {
                    chunk.emit_op(OpCode::SET_LOCAL, s.line);
                    chunk.emit_u16(*slot, s.line);
                } else {
                    uint16_t gslot = resolve_global(a.name, s.line, ctx);
                    chunk.emit_op(OpCode::SET_GLOBAL, s.line);
                    chunk.emit_u16(gslot, s.line);
                }
            },
            [&](const PrintStmt& p) {
                compile_expr(*p.value, chunk, ctx, scope);
                chunk.emit_op(OpCode::PRINT, s.line);
            },
            [&](const ExprStmt& es) {
                compile_expr(*es.expr, chunk, ctx, scope);
                chunk.emit_op(auto_print ? OpCode::PRINT : OpCode::POP, s.line);
            },
            [&](const BlockStmt& blk) {
                ++scope.depth;
                for (const auto& inner : blk.stmts) compile_stmt(*inner, chunk, ctx, scope, false);
                end_scope(chunk, scope, s.line);
            },
            [&](const IfStmt& ifs) {
                compile_expr(*ifs.cond, chunk, ctx, scope);
                size_t then_jmp = chunk.emit_jump(OpCode::JMP_IF_FALSE, s.line);
                compile_stmt(*ifs.then_branch, chunk, ctx, scope, false);
                if (ifs.else_branch) {
                    size_t else_jmp = chunk.emit_jump(OpCode::JMP, s.line);
                    chunk.patch_jump(then_jmp);
                    compile_stmt(*ifs.else_branch, chunk, ctx, scope, false);
                    chunk.patch_jump(else_jmp);
                } else {
                    chunk.patch_jump(then_jmp);
                }
            },
            [&](const WhileStmt& ws) {
                size_t loop_start = chunk.code.size();
                compile_expr(*ws.cond, chunk, ctx, scope);
                size_t exit_jmp = chunk.emit_jump(OpCode::JMP_IF_FALSE, s.line);
                compile_stmt(*ws.body, chunk, ctx, scope, false);
                chunk.emit_loop(loop_start, s.line);
                chunk.patch_jump(exit_jmp);
            }
        }, s.node);
    }
};

} // namespace cvm
