#include <cerrno>
#include <cstdlib>

#include "ast.h"

namespace {

// Recursive descent: one function per grammar rule. For operators it uses
// precedence climbing, so "2 + 3 * 4" groups as 2 + (3 * 4).
class Parser {
public:
    explicit Parser(const std::vector<Token>& t) : t_(t) {}

    Program run() {
        Program p;
        while (!at(Tok::End)) p.functions.push_back(function());
        return p;
    }

private:
    const Token& cur() const { return t_[i_]; }
    bool at(Tok k) const { return cur().kind == k; }
    const Token& take() { return t_[at(Tok::End) ? i_ : i_++]; }
    bool accept(Tok k) {
        if (!at(k)) return false;
        take();
        return true;
    }
    const Token& expect(Tok k, const std::string& what) {
        if (!at(k)) throw CompileError(cur().pos, "expected " + what + ", found '" + cur().text + "'");
        return take();
    }

    static ExprPtr make(Expr::Kind k, Pos p) {
        auto e = std::make_unique<Expr>();
        e->kind = k;
        e->pos = p;
        return e;
    }
    static StmtPtr make(Stmt::Kind k, Pos p) {
        auto s = std::make_unique<Stmt>();
        s->kind = k;
        s->pos = p;
        return s;
    }

    Type type() {
        if (accept(Tok::LBracket)) {
            const Type element = type();
            if (is_array(element)) throw CompileError(cur().pos, "arrays of arrays are not supported");
            expect(Tok::RBracket, "']'");
            return array_of(element);
        }
        const Token& t = expect(Tok::Ident, "a type");
        if (t.text == "int") return Type::Int;
        if (t.text == "float") return Type::Float;
        if (t.text == "bool") return Type::Bool;
        throw CompileError(t.pos, "unknown type '" + t.text + "'");
    }

    std::unique_ptr<Function> function() {
        auto f = std::make_unique<Function>();
        expect(Tok::Fn, "'fn'");
        const Token& name = expect(Tok::Ident, "a function name");
        f->name = name.text;
        f->pos = name.pos;
        expect(Tok::LParen, "'('");
        while (!at(Tok::RParen)) {
            const Token& p = expect(Tok::Ident, "a parameter name");
            expect(Tok::Colon, "':' and a type");
            f->params.push_back({p.text, type(), p.pos, nullptr});
            if (!accept(Tok::Comma)) break;
        }
        expect(Tok::RParen, "')'");
        if (accept(Tok::Arrow)) f->result = type();
        f->body = block();
        return f;
    }

    std::vector<StmtPtr> block() {
        std::vector<StmtPtr> out;
        expect(Tok::LBrace, "'{'");
        while (!at(Tok::RBrace)) {
            if (at(Tok::End)) throw CompileError(cur().pos, "expected '}' before the end of the file");
            out.push_back(statement());
        }
        take();
        return out;
    }

    StmtPtr statement() {
        const Pos p = cur().pos;
        switch (cur().kind) {
            case Tok::LBrace: {
                auto s = make(Stmt::Block, p);
                s->body = block();
                return s;
            }
            case Tok::Let: {
                take();
                auto s = make(Stmt::Let, p);
                const Token& name = expect(Tok::Ident, "a variable name");
                s->name = name.text;
                s->pos = name.pos;
                if (accept(Tok::Colon)) s->declared = type();
                expect(Tok::Assign, "'='");
                s->value = expr();
                expect(Tok::Semi, "';'");
                return s;
            }
            case Tok::If: {
                take();
                auto s = make(Stmt::If, p);
                s->value = expr();
                s->body = block();
                if (accept(Tok::Else)) {
                    if (at(Tok::If)) s->otherwise.push_back(statement());
                    else s->otherwise = block();
                }
                return s;
            }
            case Tok::While: {
                take();
                auto s = make(Stmt::While, p);
                s->value = expr();
                s->body = block();
                return s;
            }
            case Tok::Parallel:
            case Tok::For: return for_loop(p);
            case Tok::Return: {
                take();
                auto s = make(Stmt::Return, p);
                if (!at(Tok::Semi)) s->value = expr();
                expect(Tok::Semi, "';'");
                return s;
            }
            default: return simple(p);
        }
    }

    StmtPtr for_loop(Pos p) {
        auto s = make(Stmt::For, p);
        s->parallel = accept(Tok::Parallel);
        expect(Tok::For, "'for'");
        s->name = expect(Tok::Ident, "a loop variable").text;
        expect(Tok::In, "'in'");
        s->lo = expr();
        expect(Tok::DotDot, "'..'");
        s->hi = expr();
        if (at(Tok::Reduce)) {
            if (!s->parallel) throw CompileError(cur().pos, "'reduce' only works with 'parallel for'");
            take();
            expect(Tok::LParen, "'('");
            do {
                Reduction r;
                r.pos = cur().pos;
                r.op = take().text;
                if (r.op != "+" && r.op != "*" && r.op != "min" && r.op != "max")
                    throw CompileError(r.pos, "a reduction must be +, *, min or max");
                expect(Tok::Colon, "':'");
                r.name = expect(Tok::Ident, "a variable name").text;
                s->reductions.push_back(r);
            } while (accept(Tok::Comma));
            expect(Tok::RParen, "')'");
        }
        s->body = block();
        return s;
    }

    // print(...), a call, or an assignment
    StmtPtr simple(Pos p) {
        if (at(Tok::Ident) && cur().text == "print") {
            take();
            auto s = make(Stmt::Print, p);
            expect(Tok::LParen, "'('");
            while (!at(Tok::RParen)) {
                s->args.push_back(expr());
                if (!accept(Tok::Comma)) break;
            }
            expect(Tok::RParen, "')'");
            expect(Tok::Semi, "';'");
            return s;
        }
        ExprPtr left = expr();
        if (at(Tok::Assign) || at(Tok::PlusEq) || at(Tok::MinusEq) || at(Tok::StarEq)) {
            if (left->kind != Expr::Name && left->kind != Expr::Index)
                throw CompileError(left->pos, "only a variable or an array element can be assigned to");
            auto s = make(Stmt::Assign, p);
            s->op = take().kind;
            s->target = std::move(left);
            s->value = expr();
            expect(Tok::Semi, "';'");
            return s;
        }
        if (left->kind != Expr::Call) throw CompileError(left->pos, "this statement does nothing");
        auto s = make(Stmt::ExprStmt, p);
        s->value = std::move(left);
        expect(Tok::Semi, "';'");
        return s;
    }

    static int precedence(Tok k) {
        switch (k) {
            case Tok::OrOr: return 1;
            case Tok::AndAnd: return 2;
            case Tok::EqEq: case Tok::BangEq: return 3;
            case Tok::Lt: case Tok::LtEq: case Tok::Gt: case Tok::GtEq: return 4;
            case Tok::Plus: case Tok::Minus: return 5;
            case Tok::Star: case Tok::Slash: case Tok::Percent: return 6;
            default: return 0;
        }
    }

    // Parses operators that bind at least as tightly as min_prec.
    ExprPtr expr(int min_prec = 1) {
        ExprPtr left = unary();
        while (precedence(cur().kind) >= min_prec) {
            const Token& op = take();
            auto e = make(Expr::Binary, op.pos);
            e->op = op.kind;
            e->args.push_back(std::move(left));
            e->args.push_back(expr(precedence(op.kind) + 1));   // +1: left-associative
            left = std::move(e);
        }
        return left;
    }

    ExprPtr unary() {
        if (at(Tok::Minus) || at(Tok::Bang)) {
            const Token& op = take();
            auto e = make(Expr::Unary, op.pos);
            e->op = op.kind;
            e->args.push_back(unary());
            return e;
        }
        ExprPtr e = primary();
        while (at(Tok::LBracket)) {
            take();
            auto index = make(Expr::Index, e->pos);
            index->args.push_back(std::move(e));
            index->args.push_back(expr());
            expect(Tok::RBracket, "']'");
            e = std::move(index);
        }
        return e;
    }

    ExprPtr primary() {
        const Token& t = take();
        switch (t.kind) {
            case Tok::Int: {
                auto e = make(Expr::IntLit, t.pos);
                errno = 0;
                e->int_value = std::strtoll(t.text.c_str(), nullptr, 10);
                if (errno) throw CompileError(t.pos, "number is too large for int");
                return e;
            }
            case Tok::Float: {
                auto e = make(Expr::FloatLit, t.pos);
                e->float_value = std::strtod(t.text.c_str(), nullptr);
                return e;
            }
            case Tok::True:
            case Tok::False: {
                auto e = make(Expr::BoolLit, t.pos);
                e->bool_value = t.kind == Tok::True;
                return e;
            }
            case Tok::String: {
                auto e = make(Expr::StringLit, t.pos);
                e->text = t.text;
                return e;
            }
            case Tok::LParen: {
                auto e = expr();
                expect(Tok::RParen, "')'");
                return e;
            }
            case Tok::LBracket: {   // [value; length]
                auto e = make(Expr::NewArray, t.pos);
                e->args.push_back(expr());
                expect(Tok::Semi, "';' and a length");
                e->args.push_back(expr());
                expect(Tok::RBracket, "']'");
                return e;
            }
            case Tok::Ident: {
                auto e = make(at(Tok::LParen) ? Expr::Call : Expr::Name, t.pos);
                e->text = t.text;
                if (accept(Tok::LParen)) {
                    while (!at(Tok::RParen)) {
                        e->args.push_back(expr());
                        if (!accept(Tok::Comma)) break;
                    }
                    expect(Tok::RParen, "')'");
                }
                return e;
            }
            default: throw CompileError(t.pos, "expected an expression, found '" + t.text + "'");
        }
    }

    const std::vector<Token>& t_;
    std::size_t i_ = 0;
};

}  // namespace

Program parse(const std::vector<Token>& tokens) { return Parser(tokens).run(); }
