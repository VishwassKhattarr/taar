#pragma once
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

struct Pos {
    int line = 0;
    int col = 0;
};

enum class Tok {
    // keywords
    Fn, Let, If, Else, While, For, In, Parallel, Reduce, Return, True, False,
    // things with a value
    Ident, Int, Float, String,
    // operators
    Plus, Minus, Star, Slash, Percent, Assign, PlusEq, MinusEq, StarEq,
    EqEq, BangEq, Lt, LtEq, Gt, GtEq, AndAnd, OrOr, Bang,
    // punctuation
    LParen, RParen, LBrace, RBrace, LBracket, RBracket,
    Comma, Semi, Colon, Arrow, DotDot, End
};

struct Token {
    Tok kind;
    std::string text;
    Pos pos;
};

// Every stage reports problems by throwing this. main() prints it.
struct CompileError : std::runtime_error {
    Pos pos;
    std::vector<std::string> notes;
    CompileError(Pos p, const std::string& message, std::vector<std::string> n = {})
        : std::runtime_error(message), pos(p), notes(std::move(n)) {}
};

std::vector<Token> lex(const std::string& source);
