#pragma once

#include "token.hpp"

#include <cctype>
#include <charconv>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace cvm {

class Lexer {
public:
    explicit Lexer(std::string_view source) : src_(source) {}

    std::vector<Token> tokenize() {
        std::vector<Token> tokens;
        while (!at_end()) {
            skip_whitespace_and_comments();
            if (at_end()) break;

            int start_line = line_;
            int start_col = col_;
            char c = advance();

            if (std::isdigit(static_cast<unsigned char>(c))) {
                tokens.push_back(scan_number(start_line, start_col));
            } else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
                tokens.push_back(scan_identifier(start_line, start_col));
            } else {
                tokens.push_back(scan_symbol(c, start_line, start_col));
            }
        }
        tokens.push_back(Token{TokenKind::Eof, "", 0, line_, col_});
        return tokens;
    }

private:
    std::string_view src_;
    size_t pos_ = 0;
    int line_ = 1;
    int col_ = 1;

    bool at_end() const { return pos_ >= src_.size(); }
    char peek() const { return at_end() ? '\0' : src_[pos_]; }
    char peek_next() const { return (pos_ + 1 >= src_.size()) ? '\0' : src_[pos_ + 1]; }

    char advance() {
        char c = src_[pos_++];
        if (c == '\n') { ++line_; col_ = 1; }
        else { ++col_; }
        return c;
    }

    bool match(char expected) {
        if (at_end() || src_[pos_] != expected) return false;
        advance();
        return true;
    }

    void skip_whitespace_and_comments() {
        while (!at_end()) {
            char c = peek();
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                advance();
            } else if (c == '/' && peek_next() == '/') {
                while (!at_end() && peek() != '\n') advance();
            } else {
                break;
            }
        }
    }

    Token scan_number(int start_line, int start_col) {
        size_t start = pos_ - 1;
        while (!at_end() && std::isdigit(static_cast<unsigned char>(peek()))) advance();
        std::string_view text = src_.substr(start, pos_ - start);

        int64_t val = 0;
        auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), val);
        if (ec != std::errc{} || ptr != text.data() + text.size()) {
            throw std::runtime_error("Integer literal out of 64-bit range at line " +
                                     std::to_string(start_line));
        }
        return Token{TokenKind::Int, std::string(text), val, start_line, start_col};
    }

    Token scan_identifier(int start_line, int start_col) {
        size_t start = pos_ - 1;
        while (!at_end() && (std::isalnum(static_cast<unsigned char>(peek())) || peek() == '_')) {
            advance();
        }
        std::string_view text = src_.substr(start, pos_ - start);

        TokenKind kind = TokenKind::Ident;
        if      (text == "let")    kind = TokenKind::Let;
        else if (text == "fn")     kind = TokenKind::Fn;
        else if (text == "return") kind = TokenKind::Return;
        else if (text == "if")     kind = TokenKind::If;
        else if (text == "else")   kind = TokenKind::Else;
        else if (text == "while")  kind = TokenKind::While;
        else if (text == "true")   kind = TokenKind::True;
        else if (text == "false")  kind = TokenKind::False;
        else if (text == "nil")    kind = TokenKind::Nil;
        else if (text == "print")  kind = TokenKind::Print;
        else if (text == "input")  kind = TokenKind::Input;

        return Token{kind, std::string(text), 0, start_line, start_col};
    }

    Token scan_symbol(char c, int start_line, int start_col) {
        auto make = [&](TokenKind k, std::string lex) {
            return Token{k, std::move(lex), 0, start_line, start_col};
        };
        switch (c) {
            case '+': return make(TokenKind::Plus, "+");
            case '-': return make(TokenKind::Minus, "-");
            case '*': return make(TokenKind::Star, "*");
            case '/': return make(TokenKind::Slash, "/");
            case '%': return make(TokenKind::Percent, "%");
            case '(': return make(TokenKind::LParen, "(");
            case ')': return make(TokenKind::RParen, ")");
            case '{': return make(TokenKind::LBrace, "{");
            case '}': return make(TokenKind::RBrace, "}");
            case ',': return make(TokenKind::Comma, ",");
            case ';': return make(TokenKind::Semicolon, ";");
            case '!': return match('=') ? make(TokenKind::BangEqual, "!=")
                                        : make(TokenKind::Bang, "!");
            case '=': return match('=') ? make(TokenKind::EqualEqual, "==")
                                        : make(TokenKind::Equal, "=");
            case '<': return match('=') ? make(TokenKind::LessEqual, "<=")
                                        : make(TokenKind::Less, "<");
            case '>': return match('=') ? make(TokenKind::GreaterEqual, ">=")
                                        : make(TokenKind::Greater, ">");
            default:
                throw std::runtime_error(
                    std::string("Unexpected character '") + c + "' at " +
                    std::to_string(start_line) + ":" + std::to_string(start_col));
        }
    }
};

} // namespace cvm
