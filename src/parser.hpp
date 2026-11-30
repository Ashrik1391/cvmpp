#pragma once

#include "ast.hpp"

#include <stdexcept>
#include <string>
#include <vector>
#include <utility>

namespace cvm {

class Parser {
public:
    static constexpr int MAX_PARSE_DEPTH = 512;

    explicit Parser(std::vector<Token> tokens) : tokens_(std::move(tokens)) {
        if (tokens_.empty() || tokens_.back().kind != TokenKind::Eof)
            throw std::runtime_error("Invalid token stream: missing EOF");
        for (size_t i = 0; i + 1 < tokens_.size(); ++i)
            if (tokens_[i].kind == TokenKind::Eof)
                throw std::runtime_error("Invalid token stream: premature EOF");
    }

    std::vector<StmtPtr> parse() {
        std::vector<StmtPtr> stmts;
        while (!is_at_end()) {
            stmts.push_back(parse_stmt());
        }
        return stmts;
    }

private:
    struct DepthGuard {
        int& depth;
        DepthGuard(int& d, const Token& tok, const Parser& p) : depth(d) {
            if (++depth > MAX_PARSE_DEPTH) {
                --depth;
                p.error(tok, "Maximum nesting depth exceeded");
            }
        }
        ~DepthGuard() { --depth; }
    };

    struct ChainDepthGuard {
        int& depth;
        int added = 0;
        explicit ChainDepthGuard(int& d) : depth(d) {}
        void step(const Token& tok, const Parser& p) {
            if (++depth > MAX_PARSE_DEPTH) {
                --depth;
                p.error(tok, "Maximum nesting depth exceeded");
            }
            ++added;
        }
        ~ChainDepthGuard() { depth -= added; }
    };

    std::vector<Token> tokens_;
    size_t current_ = 0;
    int depth_ = 0;

    const Token& peek() const { return tokens_[current_]; }
    const Token& peek_next() const {
        return (current_ + 1 < tokens_.size()) ? tokens_[current_ + 1] : tokens_.back();
    }
    const Token& previous() const { return tokens_[current_ - 1]; }
    bool is_at_end() const { return peek().kind == TokenKind::Eof; }
    bool check(TokenKind k) const { return !is_at_end() && peek().kind == k; }

    const Token& advance() {
        if (!is_at_end()) ++current_;
        return previous();
    }

    bool match(TokenKind k) {
        if (!check(k)) return false;
        advance();
        return true;
    }

    const Token& consume(TokenKind k, const std::string& msg) {
        if (check(k)) return advance();
        error(peek(), msg);
    }

    [[noreturn]] void error(const Token& tok, const std::string& msg) const {
        throw std::runtime_error("[" + std::to_string(tok.line) + ":" +
                                 std::to_string(tok.col) + "] Parse error near '" +
                                 tok.lexeme + "': " + msg);
    }

    StmtPtr parse_stmt() {
        DepthGuard guard(depth_, peek(), *this);
        if (match(TokenKind::Fn))     return parse_fn_decl();
        if (match(TokenKind::Let))    return parse_let();
        if (match(TokenKind::Return)) return parse_return();
        if (match(TokenKind::Print))  return parse_print();
        if (match(TokenKind::If))     return parse_if();
        if (match(TokenKind::While))  return parse_while();
        if (check(TokenKind::LBrace)) return parse_block();
        if (check(TokenKind::Ident) && peek_next().kind == TokenKind::Equal) {
            return parse_assign();
        }
        return parse_expr_stmt();
    }

    StmtPtr parse_fn_decl() {
        int line = previous().line;
        const Token& name = consume(TokenKind::Ident, "Expected function name after 'fn'");
        consume(TokenKind::LParen, "Expected '(' after function name");
        std::vector<std::string> params;
        if (!check(TokenKind::RParen)) {
            do {
                if (params.size() >= 255) error(peek(), "Function cannot have more than 255 parameters");
                params.push_back(consume(TokenKind::Ident, "Expected parameter name").lexeme);
            } while (match(TokenKind::Comma));
        }
        consume(TokenKind::RParen, "Expected ')' after parameters");
        StmtPtr body = parse_block();
        return std::make_unique<Stmt>(Stmt{line, FnDeclStmt{name.lexeme, std::move(params), std::move(body)}});
    }

    StmtPtr parse_return() {
        int line = previous().line;
        ExprPtr val = nullptr;
        if (!check(TokenKind::Semicolon)) {
            val = parse_expr();
        }
        consume(TokenKind::Semicolon, "Expected ';' after return statement");
        return std::make_unique<Stmt>(Stmt{line, ReturnStmt{std::move(val)}});
    }

    StmtPtr parse_let() {
        int line = previous().line;
        const Token& name = consume(TokenKind::Ident, "Expected variable name after 'let'");
        consume(TokenKind::Equal, "Expected '=' after variable name");
        ExprPtr init = parse_expr();
        consume(TokenKind::Semicolon, "Expected ';' after variable declaration");
        return std::make_unique<Stmt>(Stmt{line, LetStmt{name.lexeme, std::move(init)}});
    }

    StmtPtr parse_assign() {
        const Token& name = advance();
        consume(TokenKind::Equal, "Expected '='");
        ExprPtr val = parse_expr();
        consume(TokenKind::Semicolon, "Expected ';' after assignment");
        return std::make_unique<Stmt>(Stmt{name.line, AssignStmt{name.lexeme, std::move(val)}});
    }

    StmtPtr parse_print() {
        int line = previous().line;
        ExprPtr val = parse_expr();
        consume(TokenKind::Semicolon, "Expected ';' after print expression");
        return std::make_unique<Stmt>(Stmt{line, PrintStmt{std::move(val)}});
    }

    StmtPtr parse_block() {
        const Token& brace = consume(TokenKind::LBrace, "Expected '{'");
        std::vector<StmtPtr> stmts;
        while (!check(TokenKind::RBrace) && !is_at_end()) {
            stmts.push_back(parse_stmt());
        }
        consume(TokenKind::RBrace, "Expected '}' after block");
        return std::make_unique<Stmt>(Stmt{brace.line, BlockStmt{std::move(stmts)}});
    }

    StmtPtr parse_if() {
        int line = previous().line;
        consume(TokenKind::LParen, "Expected '(' after 'if'");
        ExprPtr cond = parse_expr();
        consume(TokenKind::RParen, "Expected ')' after if condition");
        StmtPtr then_branch = parse_block();
        StmtPtr else_branch = nullptr;
        if (match(TokenKind::Else)) {
            if (match(TokenKind::If)) {
                DepthGuard guard(depth_, previous(), *this);
                else_branch = parse_if();
            } else {
                else_branch = parse_block();
            }
        }
        return std::make_unique<Stmt>(
            Stmt{line, IfStmt{std::move(cond), std::move(then_branch), std::move(else_branch)}});
    }

    StmtPtr parse_while() {
        int line = previous().line;
        consume(TokenKind::LParen, "Expected '(' after 'while'");
        ExprPtr cond = parse_expr();
        consume(TokenKind::RParen, "Expected ')' after while condition");
        StmtPtr body = parse_block();
        return std::make_unique<Stmt>(Stmt{line, WhileStmt{std::move(cond), std::move(body)}});
    }

    StmtPtr parse_expr_stmt() {
        int line = peek().line;
        ExprPtr expr = parse_expr();
        consume(TokenKind::Semicolon, "Expected ';' after expression");
        return std::make_unique<Stmt>(Stmt{line, ExprStmt{std::move(expr)}});
    }

    ExprPtr parse_expr() {
        DepthGuard guard(depth_, peek(), *this);
        return parse_equality();
    }

    ExprPtr parse_equality() {
        ChainDepthGuard chain(depth_);
        ExprPtr expr = parse_comparison();
        while (match(TokenKind::EqualEqual) || match(TokenKind::BangEqual)) {
            Token op = previous();
            chain.step(op, *this);
            ExprPtr right = parse_comparison();
            expr = std::make_unique<Expr>(Expr{op.line, BinaryExpr{op.kind, std::move(expr), std::move(right)}});
        }
        return expr;
    }

    ExprPtr parse_comparison() {
        ChainDepthGuard chain(depth_);
        ExprPtr expr = parse_term();
        while (match(TokenKind::Less) || match(TokenKind::LessEqual) ||
               match(TokenKind::Greater) || match(TokenKind::GreaterEqual)) {
            Token op = previous();
            chain.step(op, *this);
            ExprPtr right = parse_term();
            expr = std::make_unique<Expr>(Expr{op.line, BinaryExpr{op.kind, std::move(expr), std::move(right)}});
        }
        return expr;
    }

    ExprPtr parse_term() {
        ChainDepthGuard chain(depth_);
        ExprPtr expr = parse_factor();
        while (match(TokenKind::Plus) || match(TokenKind::Minus)) {
            Token op = previous();
            chain.step(op, *this);
            ExprPtr right = parse_factor();
            expr = std::make_unique<Expr>(Expr{op.line, BinaryExpr{op.kind, std::move(expr), std::move(right)}});
        }
        return expr;
    }

    ExprPtr parse_factor() {
        ChainDepthGuard chain(depth_);
        ExprPtr expr = parse_unary();
        while (match(TokenKind::Star) || match(TokenKind::Slash) || match(TokenKind::Percent)) {
            Token op = previous();
            chain.step(op, *this);
            ExprPtr right = parse_unary();
            expr = std::make_unique<Expr>(Expr{op.line, BinaryExpr{op.kind, std::move(expr), std::move(right)}});
        }
        return expr;
    }

    ExprPtr parse_unary() {
        if (match(TokenKind::Minus) || match(TokenKind::Bang)) {
            Token op = previous();
            DepthGuard guard(depth_, op, *this);
            ExprPtr right = parse_unary();
            return std::make_unique<Expr>(Expr{op.line, UnaryExpr{op.kind, std::move(right)}});
        }
        return parse_primary();
    }

    ExprPtr parse_primary() {
        if (match(TokenKind::Int)) {
            const Token& t = previous();
            return std::make_unique<Expr>(Expr{t.line, IntLit{t.int_value}});
        }
        if (match(TokenKind::True)) {
            return std::make_unique<Expr>(Expr{previous().line, BoolLit{true}});
        }
        if (match(TokenKind::False)) {
            return std::make_unique<Expr>(Expr{previous().line, BoolLit{false}});
        }
        if (match(TokenKind::Nil)) {
            return std::make_unique<Expr>(Expr{previous().line, NilLit{}});
        }
        if (match(TokenKind::Input)) {
            return std::make_unique<Expr>(Expr{previous().line, InputExpr{}});
        }
        if (match(TokenKind::Ident)) {
            const Token& t = previous();
            if (match(TokenKind::LParen)) {
                std::vector<ExprPtr> args;
                if (!check(TokenKind::RParen)) {
                    do {
                        if (args.size() >= 255) error(peek(), "Cannot pass more than 255 arguments");
                        args.push_back(parse_expr());
                    } while (match(TokenKind::Comma));
                }
                consume(TokenKind::RParen, "Expected ')' after arguments");
                return std::make_unique<Expr>(Expr{t.line, CallExpr{t.lexeme, std::move(args)}});
            }
            return std::make_unique<Expr>(Expr{t.line, VarExpr{t.lexeme}});
        }
        if (match(TokenKind::LParen)) {
            ExprPtr expr = parse_expr();
            consume(TokenKind::RParen, "Expected ')' after expression");
            return expr;
        }
        error(peek(), "Expected expression");
    }
};

} // namespace cvm
