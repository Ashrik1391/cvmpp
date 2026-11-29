#pragma once

#include <cstdint>
#include <ostream>
#include <string>
#include <string_view>

namespace cvm {

enum class TokenKind : uint8_t {
    Int, Ident,
    Let, Fn, Return, If, Else, While, True, False, Nil, Print, Input,
    Plus, Minus, Star, Slash, Percent,
    Bang, Equal, EqualEqual, BangEqual,
    Less, LessEqual, Greater, GreaterEqual,
    LParen, RParen, LBrace, RBrace, Comma, Semicolon,
    Eof
};

struct Token {
    TokenKind kind;
    std::string lexeme;
    int64_t int_value = 0;
    int line = 1;
    int col = 1;
};

inline std::string_view token_kind_name(TokenKind k) {
    switch (k) {
        case TokenKind::Int:          return "INT";
        case TokenKind::Ident:        return "IDENT";
        case TokenKind::Let:          return "LET";
        case TokenKind::Fn:           return "FN";
        case TokenKind::Return:       return "RETURN";
        case TokenKind::If:           return "IF";
        case TokenKind::Else:         return "ELSE";
        case TokenKind::While:        return "WHILE";
        case TokenKind::True:         return "TRUE";
        case TokenKind::False:        return "FALSE";
        case TokenKind::Nil:          return "NIL";
        case TokenKind::Print:        return "PRINT";
        case TokenKind::Input:        return "INPUT";
        case TokenKind::Plus:         return "PLUS";
        case TokenKind::Minus:        return "MINUS";
        case TokenKind::Star:         return "STAR";
        case TokenKind::Slash:        return "SLASH";
        case TokenKind::Percent:      return "PERCENT";
        case TokenKind::Bang:         return "BANG";
        case TokenKind::Equal:        return "EQUAL";
        case TokenKind::EqualEqual:   return "EQ_EQ";
        case TokenKind::BangEqual:    return "BANG_EQ";
        case TokenKind::Less:         return "LESS";
        case TokenKind::LessEqual:    return "LESS_EQ";
        case TokenKind::Greater:      return "GREATER";
        case TokenKind::GreaterEqual: return "GREATER_EQ";
        case TokenKind::LParen:       return "LPAREN";
        case TokenKind::RParen:       return "RPAREN";
        case TokenKind::LBrace:       return "LBRACE";
        case TokenKind::RBrace:       return "RBRACE";
        case TokenKind::Comma:        return "COMMA";
        case TokenKind::Semicolon:    return "SEMICOLON";
        case TokenKind::Eof:          return "EOF";
    }
    return "UNKNOWN";
}

inline std::ostream& operator<<(std::ostream& os, const Token& t) {
    os << "[" << t.line << ":" << t.col << "] " << token_kind_name(t.kind);
    if (!t.lexeme.empty()) os << " '" << t.lexeme << "'";
    return os;
}

} // namespace cvm
