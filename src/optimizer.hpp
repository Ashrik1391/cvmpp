#pragma once

#include "ast.hpp"

#include <limits>
#include <vector>

namespace cvm {

namespace detail {

inline bool safe_add(int64_t a, int64_t b, int64_t& out) {
    if ((b > 0 && a > std::numeric_limits<int64_t>::max() - b) ||
        (b < 0 && a < std::numeric_limits<int64_t>::min() - b)) return false;
    out = a + b;
    return true;
}

inline bool safe_sub(int64_t a, int64_t b, int64_t& out) {
    if ((b < 0 && a > std::numeric_limits<int64_t>::max() + b) ||
        (b > 0 && a < std::numeric_limits<int64_t>::min() + b)) return false;
    out = a - b;
    return true;
}

inline bool safe_mul(int64_t a, int64_t b, int64_t& out) {
    if (a == 0 || b == 0) { out = 0; return true; }
    if ((a == -1 && b == std::numeric_limits<int64_t>::min()) ||
        (b == -1 && a == std::numeric_limits<int64_t>::min())) return false;
    int64_t limit = ((a > 0) == (b > 0)) ? std::numeric_limits<int64_t>::max()
                                         : std::numeric_limits<int64_t>::min();
    if (a > 0) {
        if (b > 0 ? (a > limit / b) : (b < limit / a)) return false;
    } else {
        if (a < limit / b) return false;
    }
    out = a * b;
    return true;
}

inline void fold_expr(ExprPtr& expr) {
    if (!expr) return;
    int line = expr->line;

    if (auto* u = std::get_if<UnaryExpr>(&expr->node)) {
        fold_expr(u->operand);
        if (u->op == TokenKind::Minus) {
            if (auto* n = std::get_if<IntLit>(&u->operand->node)) {
                if (n->value != std::numeric_limits<int64_t>::min()) {
                    expr = std::make_unique<Expr>(Expr{line, IntLit{-n->value}});
                }
            }
        } else if (u->op == TokenKind::Bang) {
            if (auto* b = std::get_if<BoolLit>(&u->operand->node)) {
                expr = std::make_unique<Expr>(Expr{line, BoolLit{!b->value}});
            }
        }
        return;
    }

    if (auto* b = std::get_if<BinaryExpr>(&expr->node)) {
        fold_expr(b->left);
        fold_expr(b->right);

        if (auto* lhs = std::get_if<IntLit>(&b->left->node)) {
            if (auto* rhs = std::get_if<IntLit>(&b->right->node)) {
                int64_t a = lhs->value;
                int64_t c = rhs->value;
                int64_t res = 0;
                switch (b->op) {
                    case TokenKind::Plus:
                        if (safe_add(a, c, res)) expr = std::make_unique<Expr>(Expr{line, IntLit{res}});
                        return;
                    case TokenKind::Minus:
                        if (safe_sub(a, c, res)) expr = std::make_unique<Expr>(Expr{line, IntLit{res}});
                        return;
                    case TokenKind::Star:
                        if (safe_mul(a, c, res)) expr = std::make_unique<Expr>(Expr{line, IntLit{res}});
                        return;
                    case TokenKind::Slash:
                        if (c != 0 && !(a == std::numeric_limits<int64_t>::min() && c == -1)) {
                            expr = std::make_unique<Expr>(Expr{line, IntLit{a / c}});
                        }
                        return;
                    case TokenKind::Percent:
                        if (c != 0 && !(a == std::numeric_limits<int64_t>::min() && c == -1)) {
                            expr = std::make_unique<Expr>(Expr{line, IntLit{a % c}});
                        }
                        return;
                    case TokenKind::EqualEqual:   expr = std::make_unique<Expr>(Expr{line, BoolLit{a == c}}); return;
                    case TokenKind::BangEqual:    expr = std::make_unique<Expr>(Expr{line, BoolLit{a != c}}); return;
                    case TokenKind::Less:         expr = std::make_unique<Expr>(Expr{line, BoolLit{a < c}});  return;
                    case TokenKind::LessEqual:    expr = std::make_unique<Expr>(Expr{line, BoolLit{a <= c}}); return;
                    case TokenKind::Greater:      expr = std::make_unique<Expr>(Expr{line, BoolLit{a > c}});  return;
                    case TokenKind::GreaterEqual: expr = std::make_unique<Expr>(Expr{line, BoolLit{a >= c}}); return;
                    default: return;
                }
            }
        }

        if (auto* lhs = std::get_if<BoolLit>(&b->left->node)) {
            if (auto* rhs = std::get_if<BoolLit>(&b->right->node)) {
                if (b->op == TokenKind::EqualEqual) {
                    expr = std::make_unique<Expr>(Expr{line, BoolLit{lhs->value == rhs->value}});
                } else if (b->op == TokenKind::BangEqual) {
                    expr = std::make_unique<Expr>(Expr{line, BoolLit{lhs->value != rhs->value}});
                }
            }
        }
        return;
    }

    if (auto* c = std::get_if<CallExpr>(&expr->node)) {
        for (auto& arg : c->args) fold_expr(arg);
    }
}

inline void fold_stmt(StmtPtr& stmt) {
    if (!stmt) return;

    if (auto* l = std::get_if<LetStmt>(&stmt->node)) {
        fold_expr(l->init);
    } else if (auto* a = std::get_if<AssignStmt>(&stmt->node)) {
        fold_expr(a->value);
    } else if (auto* p = std::get_if<PrintStmt>(&stmt->node)) {
        fold_expr(p->value);
    } else if (auto* es = std::get_if<ExprStmt>(&stmt->node)) {
        fold_expr(es->expr);
    } else if (auto* r = std::get_if<ReturnStmt>(&stmt->node)) {
        fold_expr(r->value);
    } else if (auto* blk = std::get_if<BlockStmt>(&stmt->node)) {
        for (auto& inner : blk->stmts) fold_stmt(inner);
    } else if (auto* fn = std::get_if<FnDeclStmt>(&stmt->node)) {
        fold_stmt(fn->body);
    } else if (auto* ifs = std::get_if<IfStmt>(&stmt->node)) {
        fold_expr(ifs->cond);
        fold_stmt(ifs->then_branch);
        fold_stmt(ifs->else_branch);
    } else if (auto* ws = std::get_if<WhileStmt>(&stmt->node)) {
        fold_expr(ws->cond);
        fold_stmt(ws->body);
    }
}

} // namespace detail

inline void optimize_ast(std::vector<StmtPtr>& program) {
    for (auto& s : program) detail::fold_stmt(s);
}

} // namespace cvm
