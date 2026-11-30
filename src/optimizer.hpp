#pragma once

#include "ast.hpp"
#include "chunk.hpp"

#include <limits>
#include <unordered_map>
#include <unordered_set>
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
    int line = stmt->line;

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
        if (auto* b = std::get_if<BoolLit>(&ifs->cond->node)) {
            if (b->value) {
                auto replacement = std::move(ifs->then_branch);
                stmt = std::move(replacement);
            } else if (ifs->else_branch) {
                auto replacement = std::move(ifs->else_branch);
                stmt = std::move(replacement);
            } else {
                stmt = std::make_unique<Stmt>(Stmt{line, BlockStmt{{}}});
            }
        }
    } else if (auto* ws = std::get_if<WhileStmt>(&stmt->node)) {
        fold_expr(ws->cond);
        fold_stmt(ws->body);
        if (auto* b = std::get_if<BoolLit>(&ws->cond->node)) {
            if (!b->value) {
                stmt = std::make_unique<Stmt>(Stmt{line, BlockStmt{{}}});
            }
        }
    }
}

inline bool is_pure_push(OpCode op) {
    return op == OpCode::CONST || op == OpCode::TRUE || op == OpCode::FALSE ||
           op == OpCode::NIL; // Loads can trap, so they are not removable.
}

inline bool peephole_pass(Chunk& chunk) {
    if (chunk.code.empty()) return false;

    std::unordered_set<size_t> targets;
    for (size_t off = 0; off < chunk.code.size();) {
        auto op = static_cast<OpCode>(chunk.code[off]);
        size_t sz = opcode_size(op);
        if (op == OpCode::JMP || op == OpCode::JMP_IF_FALSE) {
            uint16_t dist = chunk.read_u16(off + 1);
            targets.insert(off + 3 + dist);
        } else if (op == OpCode::LOOP) {
            uint16_t dist = chunk.read_u16(off + 1);
            targets.insert(off + 3 - dist);
        }
        off += sz;
    }

    struct JumpFixup { size_t new_operand_off; size_t old_target; OpCode op; };

    Chunk out;
    out.replace_constants(chunk.constants());
    out.replace_global_names(chunk.global_names());

    std::unordered_map<size_t, size_t> old_to_new;
    std::vector<JumpFixup> fixups;

    bool changed = false;
    bool unreachable = false;

    for (size_t off = 0; off < chunk.code.size();) {
        if (targets.count(off)) unreachable = false;
        old_to_new[off] = out.code.size();

        auto op = static_cast<OpCode>(chunk.code[off]);
        size_t sz = opcode_size(op);
        int line = chunk.lines[off];

        if (unreachable) {
            changed = true;
            off += sz;
            continue;
        }

        size_t next_off = off + sz;
        bool has_next = (next_off < chunk.code.size()) && (targets.count(next_off) == 0);
        OpCode next_op = has_next ? static_cast<OpCode>(chunk.code[next_off]) : OpCode::HALT;

        if (has_next && next_op == OpCode::NOT) {
            if (op == OpCode::GT)  { out.emit_op(OpCode::LE, line);  changed = true; off = next_off + 1; continue; }
            if (op == OpCode::LE)  { out.emit_op(OpCode::GT, line);  changed = true; off = next_off + 1; continue; }
            if (op == OpCode::LT)  { out.emit_op(OpCode::GE, line);  changed = true; off = next_off + 1; continue; }
            if (op == OpCode::GE)  { out.emit_op(OpCode::LT, line);  changed = true; off = next_off + 1; continue; }
            if (op == OpCode::EQ)  { out.emit_op(OpCode::NEQ, line); changed = true; off = next_off + 1; continue; }
            if (op == OpCode::NEQ) { out.emit_op(OpCode::EQ, line);  changed = true; off = next_off + 1; continue; }
        }

        if (has_next && is_pure_push(op) && next_op == OpCode::POP) {
            changed = true;
            off = next_off + 1;
            continue;
        }

        if (op == OpCode::JMP || op == OpCode::JMP_IF_FALSE || op == OpCode::LOOP) {
            uint16_t dist = chunk.read_u16(off + 1);
            size_t old_target = (op == OpCode::LOOP) ? (off + 3 - dist) : (off + 3 + dist);
            out.emit_op(op, line);
            size_t new_op_off = out.code.size();
            out.emit_u16(0, line);
            fixups.push_back(JumpFixup{new_op_off, old_target, op});
        } else {
            out.emit_op(op, line);
            for (size_t i = 1; i < sz; ++i) {
                out.emit_u8(chunk.code[off + i], line);
            }
        }

        if (op == OpCode::RET || op == OpCode::JMP || op == OpCode::HALT) unreachable = true;
        off += sz;
    }

    old_to_new[chunk.code.size()] = out.code.size();

    for (const auto& fx : fixups) {
        size_t new_target = old_to_new.at(fx.old_target);
        size_t dist = (fx.op == OpCode::LOOP)
                          ? ((fx.new_operand_off + 2) - new_target)
                          : (new_target - (fx.new_operand_off + 2));
        out.code[fx.new_operand_off]     = static_cast<uint8_t>((dist >> 8) & 0xFF);
        out.code[fx.new_operand_off + 1] = static_cast<uint8_t>(dist & 0xFF);
    }

    if (changed) chunk = std::move(out);
    return changed;
}

inline void compact_constants(Chunk& chunk) {
    if (chunk.constants().empty() || chunk.code.empty()) return;

    std::vector<bool> used(chunk.constants().size(), false);
    for (size_t off = 0; off < chunk.code.size();) {
        auto op = static_cast<OpCode>(chunk.code[off]);
        if (op == OpCode::CONST) {
            uint16_t idx = chunk.read_u16(off + 1);
            if (idx < used.size()) used[idx] = true;
        }
        off += opcode_size(op);
    }

    std::vector<uint16_t> remap(chunk.constants().size(), 0);
    std::vector<Value> compacted;
    compacted.reserve(chunk.constants().size());
    for (size_t i = 0; i < chunk.constants().size(); ++i) {
        if (used[i]) {
            remap[i] = static_cast<uint16_t>(compacted.size());
            compacted.push_back(chunk.constants()[i]);
        }
    }
    if (compacted.size() == chunk.constants().size()) return;

    for (size_t off = 0; off < chunk.code.size();) {
        auto op = static_cast<OpCode>(chunk.code[off]);
        if (op == OpCode::CONST) {
            uint16_t idx = chunk.read_u16(off + 1);
            if (idx < remap.size()) {
                uint16_t new_idx = remap[idx];
                chunk.code[off + 1] = static_cast<uint8_t>((new_idx >> 8) & 0xFF);
                chunk.code[off + 2] = static_cast<uint8_t>(new_idx & 0xFF);
            }
        }
        off += opcode_size(op);
    }
    chunk.replace_constants(std::move(compacted));
}

} // namespace detail

inline void optimize_ast(std::vector<StmtPtr>& program) {
    for (auto& s : program) detail::fold_stmt(s);
}

inline void optimize_chunk(Chunk& chunk) {
    chunk.validate_structure();
    for (int iter = 0; iter < 8; ++iter) {
        if (!detail::peephole_pass(chunk)) break;
    }
    detail::compact_constants(chunk);
    chunk.validate_structure();
}

} // namespace cvm
