#pragma once

#include "token.hpp"

#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace cvm {

struct Expr;
struct Stmt;

using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;

struct IntLit     { int64_t value; };
struct BoolLit    { bool value; };
struct NilLit     {};
struct InputExpr  {};
struct VarExpr    { std::string name; };
struct UnaryExpr  { TokenKind op; ExprPtr operand; };
struct BinaryExpr { TokenKind op; ExprPtr left; ExprPtr right; };
struct CallExpr   { std::string callee; std::vector<ExprPtr> args; };

struct Expr {
    int line;
    std::variant<IntLit, BoolLit, NilLit, InputExpr, VarExpr, UnaryExpr, BinaryExpr, CallExpr> node;
};

struct LetStmt    { std::string name; ExprPtr init; };
struct AssignStmt { std::string name; ExprPtr value; };
struct PrintStmt  { ExprPtr value; };
struct ExprStmt   { ExprPtr expr; };
struct BlockStmt  { std::vector<StmtPtr> stmts; };
struct IfStmt     { ExprPtr cond; StmtPtr then_branch; StmtPtr else_branch; };
struct WhileStmt  { ExprPtr cond; StmtPtr body; };
struct FnDeclStmt { std::string name; std::vector<std::string> params; StmtPtr body; };
struct ReturnStmt { ExprPtr value; };

struct Stmt {
    int line;
    std::variant<LetStmt, AssignStmt, PrintStmt, ExprStmt, BlockStmt,
                 IfStmt, WhileStmt, FnDeclStmt, ReturnStmt> node;
};

template <class... Ts> struct Overloaded : Ts... { using Ts::operator()...; };
template <class... Ts> Overloaded(Ts...) -> Overloaded<Ts...>;

inline void print_indent(std::ostream& os, int depth) {
    for (int i = 0; i < depth; ++i) os << "  ";
}

inline void print_expr(const Expr& e, std::ostream& os, int depth) {
    print_indent(os, depth);
    std::visit(Overloaded{
        [&](const IntLit& n)    { os << "Int(" << n.value << ")\n"; },
        [&](const BoolLit& b)   { os << "Bool(" << (b.value ? "true" : "false") << ")\n"; },
        [&](const NilLit&)      { os << "Nil\n"; },
        [&](const InputExpr&)   { os << "Input\n"; },
        [&](const VarExpr& v)   { os << "Var(" << v.name << ")\n"; },
        [&](const UnaryExpr& u) {
            os << "Unary(" << token_kind_name(u.op) << ")\n";
            print_expr(*u.operand, os, depth + 1);
        },
        [&](const BinaryExpr& b) {
            os << "Binary(" << token_kind_name(b.op) << ")\n";
            print_expr(*b.left, os, depth + 1);
            print_expr(*b.right, os, depth + 1);
        },
        [&](const CallExpr& c) {
            os << "Call(" << c.callee << ")\n";
            for (const auto& arg : c.args) print_expr(*arg, os, depth + 1);
        }
    }, e.node);
}

inline void print_stmt(const Stmt& s, std::ostream& os, int depth) {
    print_indent(os, depth);
    std::visit(Overloaded{
        [&](const LetStmt& l) {
            os << "Let(" << l.name << ")\n";
            print_expr(*l.init, os, depth + 1);
        },
        [&](const AssignStmt& a) {
            os << "Assign(" << a.name << ")\n";
            print_expr(*a.value, os, depth + 1);
        },
        [&](const PrintStmt& p) {
            os << "Print\n";
            print_expr(*p.value, os, depth + 1);
        },
        [&](const ExprStmt& es) {
            os << "ExprStmt\n";
            print_expr(*es.expr, os, depth + 1);
        },
        [&](const BlockStmt& blk) {
            os << "Block\n";
            for (const auto& inner : blk.stmts) print_stmt(*inner, os, depth + 1);
        },
        [&](const IfStmt& ifs) {
            os << "If\n";
            print_indent(os, depth + 1); os << "Cond:\n";
            print_expr(*ifs.cond, os, depth + 2);
            print_indent(os, depth + 1); os << "Then:\n";
            print_stmt(*ifs.then_branch, os, depth + 2);
            if (ifs.else_branch) {
                print_indent(os, depth + 1); os << "Else:\n";
                print_stmt(*ifs.else_branch, os, depth + 2);
            }
        },
        [&](const WhileStmt& ws) {
            os << "While\n";
            print_indent(os, depth + 1); os << "Cond:\n";
            print_expr(*ws.cond, os, depth + 2);
            print_indent(os, depth + 1); os << "Body:\n";
            print_stmt(*ws.body, os, depth + 2);
        },
        [&](const FnDeclStmt& fn) {
            os << "Fn(" << fn.name << "(";
            for (size_t i = 0; i < fn.params.size(); ++i) {
                if (i > 0) os << ", ";
                os << fn.params[i];
            }
            os << "))\n";
            print_stmt(*fn.body, os, depth + 1);
        },
        [&](const ReturnStmt& r) {
            os << "Return\n";
            if (r.value) print_expr(*r.value, os, depth + 1);
        }
    }, s.node);
}

inline void print_ast(const std::vector<StmtPtr>& program, std::ostream& os = std::cout) {
    os << "== AST ==\n";
    for (const auto& s : program) print_stmt(*s, os, 0);
}

} // namespace cvm
