#include <cctype>
#include <unordered_map>

#include "token.h"

namespace {

const std::unordered_map<std::string, Tok> kKeywords = {
    {"fn", Tok::Fn},       {"let", Tok::Let},     {"if", Tok::If},
    {"else", Tok::Else},   {"while", Tok::While}, {"for", Tok::For},
    {"in", Tok::In},       {"parallel", Tok::Parallel}, {"reduce", Tok::Reduce},
    {"return", Tok::Return}, {"true", Tok::True}, {"false", Tok::False}};

// A cursor that only moves forward through the text.
class Lexer {
public:
    explicit Lexer(const std::string& s) : s_(s) {}

    std::vector<Token> run() {
        std::vector<Token> out;
        while (true) {
            skip_space();
            const Pos p{line_, col_};
            if (at_end()) {
                out.push_back({Tok::End, "end of file", p});
                return out;
            }
            out.push_back(next(p));
        }
    }

private:
    bool at_end() const { return i_ >= s_.size(); }
    char peek(int ahead = 0) const { return i_ + ahead < s_.size() ? s_[i_ + ahead] : '\0'; }
    static bool digit(char c) { return std::isdigit(static_cast<unsigned char>(c)); }
    static bool word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

    char advance() {
        const char c = s_[i_++];
        if (c == '\n') { ++line_; col_ = 1; } else { ++col_; }
        return c;
    }
    bool match(char expected) {
        if (peek() != expected) return false;
        advance();
        return true;
    }

    void skip_space() {
        while (!at_end()) {
            if (std::isspace(static_cast<unsigned char>(peek()))) advance();
            else if (peek() == '/' && peek(1) == '/') while (!at_end() && peek() != '\n') advance();
            else return;
        }
    }

    Token next(Pos p) {
        const std::size_t start = i_;
        auto text = [&] { return s_.substr(start, i_ - start); };
        const char c = advance();

        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            while (word(peek())) advance();
            const auto kw = kKeywords.find(text());
            return {kw == kKeywords.end() ? Tok::Ident : kw->second, text(), p};
        }
        if (digit(c)) {
            Tok kind = Tok::Int;
            while (digit(peek())) advance();
            // "1.5" is a float, but in "0..n" the dots are the range operator
            if (peek() == '.' && digit(peek(1))) {
                kind = Tok::Float;
                advance();
                while (digit(peek())) advance();
            }
            if (word(peek())) throw CompileError(p, "invalid number");
            return {kind, text(), p};
        }
        if (c == '"') {
            std::string value;
            while (peek() != '"') {
                if (at_end() || peek() == '\n') throw CompileError(p, "string is never closed");
                value += advance();
            }
            advance();
            return {Tok::String, value, p};
        }

        auto tok = [&](Tok k) { return Token{k, text(), p}; };
        switch (c) {
            case '(': return tok(Tok::LParen);
            case ')': return tok(Tok::RParen);
            case '{': return tok(Tok::LBrace);
            case '}': return tok(Tok::RBrace);
            case '[': return tok(Tok::LBracket);
            case ']': return tok(Tok::RBracket);
            case ',': return tok(Tok::Comma);
            case ';': return tok(Tok::Semi);
            case ':': return tok(Tok::Colon);
            case '%': return tok(Tok::Percent);
            case '/': return tok(Tok::Slash);
            case '+': return tok(match('=') ? Tok::PlusEq : Tok::Plus);
            case '*': return tok(match('=') ? Tok::StarEq : Tok::Star);
            case '-': return tok(match('=') ? Tok::MinusEq : match('>') ? Tok::Arrow : Tok::Minus);
            case '=': return tok(match('=') ? Tok::EqEq : Tok::Assign);
            case '!': return tok(match('=') ? Tok::BangEq : Tok::Bang);
            case '<': return tok(match('=') ? Tok::LtEq : Tok::Lt);
            case '>': return tok(match('=') ? Tok::GtEq : Tok::Gt);
            case '&': if (match('&')) return tok(Tok::AndAnd); break;
            case '|': if (match('|')) return tok(Tok::OrOr); break;
            case '.': if (match('.')) return tok(Tok::DotDot); break;
        }
        throw CompileError(p, std::string("unexpected character '") + c + "'");
    }

    const std::string& s_;
    std::size_t i_ = 0;
    int line_ = 1, col_ = 1;
};

}  // namespace

std::vector<Token> lex(const std::string& source) { return Lexer(source).run(); }
