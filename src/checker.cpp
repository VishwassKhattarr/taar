#include <functional>
#include <unordered_map>

#include "ast.h"
#include "races.h"

std::string type_name(Type t) {
    switch (t) {
        case Type::Void: return "nothing";
        case Type::Int: return "int";
        case Type::Float: return "float";
        case Type::Bool: return "bool";
        case Type::IntArray: return "[int]";
        case Type::FloatArray: return "[float]";
        case Type::BoolArray: return "[bool]";
    }
    return "?";
}
bool is_array(Type t) { return t == Type::IntArray || t == Type::FloatArray || t == Type::BoolArray; }
Type element_of(Type a) {
    return a == Type::IntArray ? Type::Int : a == Type::FloatArray ? Type::Float : Type::Bool;
}
Type array_of(Type e) {
    return e == Type::Int ? Type::IntArray : e == Type::Float ? Type::FloatArray : Type::BoolArray;
}

namespace {

bool is_number(Type t) { return t == Type::Int || t == Type::Float; }
bool is_builtin(const std::string& n) {
    return n == "len" || n == "int" || n == "float" || n == "sqrt" || n == "min" || n == "max" ||
           n == "now" || n == "print";
}

// Resolves names and checks types. It also enforces the "one name per array"
// rule: two different names never refer to the same array. The race checker
// depends on this, and it lets the compiler free arrays without a garbage collector.
class Checker {
public:
    explicit Checker(Program& p) : program_(p) {}

    void run() {
        for (auto& f : program_.functions) {
            if (is_builtin(f->name)) throw CompileError(f->pos, "'" + f->name + "' is a builtin name");
            if (!functions_.emplace(f->name, f.get()).second)
                throw CompileError(f->pos, "function '" + f->name + "' is defined twice");
            f->writes_param.assign(f->params.size(), false);
        }
        const auto main = functions_.find("main");
        if (main == functions_.end()) throw CompileError({1, 1}, "the program needs a 'fn main()'");
        if (!main->second->params.empty() || main->second->result != Type::Void)
            throw CompileError(main->second->pos, "main takes no parameters and returns nothing");

        for (auto& f : program_.functions) function(*f);
        find_effects();
        for (auto& f : program_.functions) check_parallel(f->body);
    }

private:
    // ---- names ----
    Var* declare(std::unique_ptr<Var>& slot, const std::string& name, Type type, Pos pos) {
        for (const auto& scope : scopes_)
            if (scope.count(name)) throw CompileError(pos, "'" + name + "' is already declared");
        slot = std::make_unique<Var>();
        slot->name = name;
        slot->type = type;
        slot->pos = pos;
        slot->id = next_id_++;
        scopes_.back()[name] = slot.get();
        return slot.get();
    }
    Var* lookup(const std::string& name, Pos pos) {
        for (const auto& scope : scopes_) {
            const auto it = scope.find(name);
            if (it != scope.end()) return it->second;
        }
        throw CompileError(pos, "unknown variable '" + name + "'");
    }

    // ---- statements ----
    void function(Function& f) {
        current_ = &f;
        scopes_.assign(1, {});
        for (auto& p : f.params) declare(p.var, p.name, p.type, p.pos)->is_param = true;
        block(f.body);
        if (f.result != Type::Void && !always_returns(f.body))
            throw CompileError(f.pos, "'" + f.name + "' can end without returning a value");
    }

    void block(std::vector<StmtPtr>& body) {
        scopes_.emplace_back();
        for (auto& s : body) statement(*s);
        scopes_.pop_back();
    }

    void statement(Stmt& s) {
        switch (s.kind) {
            case Stmt::Let: {
                const Type t = initializer(*s.value);
                if (s.declared != Type::Void) require(s.declared, t, s.value->pos);
                if (t == Type::Void) throw CompileError(s.value->pos, "this gives no value to store");
                declare(s.var, s.name, t, s.pos)->init = s.value.get();
                break;
            }
            case Stmt::Assign: assign(s); break;
            case Stmt::If:
            case Stmt::While:
                require(Type::Bool, expr(*s.value), s.value->pos);
                block(s.body);
                block(s.otherwise);
                break;
            case Stmt::For: {
                require(Type::Int, expr(*s.lo), s.lo->pos);
                require(Type::Int, expr(*s.hi), s.hi->pos);
                for (auto& r : s.reductions) {
                    r.var = lookup(r.name, r.pos);
                    if (!is_number(r.var->type) || r.var->loop)
                        throw CompileError(r.pos, "'" + r.name + "' cannot be used in a reduction");
                    ++r.var->assignments;
                }
                for (std::size_t a = 0; a < s.reductions.size(); ++a)
                    for (std::size_t b = a + 1; b < s.reductions.size(); ++b)
                        if (s.reductions[a].var == s.reductions[b].var)
                            throw CompileError(s.reductions[b].pos, "'" + s.reductions[b].name + "' is reduced twice");
                scopes_.emplace_back();
                declare(s.var, s.name, Type::Int, s.pos)->loop = &s;
                block(s.body);
                scopes_.pop_back();
                break;
            }
            case Stmt::Return: {
                Type t = Type::Void;
                if (s.value) {
                    t = initializer(*s.value, true);
                    if (is_array(t) && s.value->kind == Expr::Name && s.value->var->is_param)
                        throw CompileError(s.value->pos, "a function cannot return its own array parameter",
                                           {"the caller would then have two names for one array"});
                }
                require(current_->result, t, s.pos);
                break;
            }
            case Stmt::ExprStmt:
                if (is_array(call(*s.value)))
                    throw CompileError(s.value->pos, "store this array with 'let'");
                break;
            case Stmt::Print:
                for (auto& a : s.args)
                    if (a->kind != Expr::StringLit) {
                        const Type t = expr(*a);
                        if (is_array(t) || t == Type::Void)
                            throw CompileError(a->pos, "cannot print " + type_name(t));
                    }
                break;
            case Stmt::Block: block(s.body); break;
        }
    }

    void assign(Stmt& s) {
        const Type target = expr(*s.target, true);
        if (s.target->kind == Expr::Name) {
            if (is_array(target))
                throw CompileError(s.pos, "an array variable cannot be replaced",
                                   {"each array has exactly one name; assign to its elements instead"});
            if (s.target->var->loop)
                throw CompileError(s.pos, "a loop variable cannot be changed");
            ++s.target->var->assignments;
        }
        require(target, expr(*s.value), s.value->pos);
        if (s.op != Tok::Assign && !is_number(target))
            throw CompileError(s.pos, "this operator needs int or float");
    }

    static bool always_returns(const std::vector<StmtPtr>& body) {
        for (const auto& s : body) {
            if (s->kind == Stmt::Return) return true;
            if (s->kind == Stmt::Block && always_returns(s->body)) return true;
            if (s->kind == Stmt::If && always_returns(s->body) && always_returns(s->otherwise)) return true;
        }
        return false;
    }

    // ---- expressions ----
    static void require(Type wanted, Type got, Pos pos) {
        if (wanted == got) return;
        std::vector<std::string> notes;
        if (is_number(wanted) && is_number(got))
            notes.push_back("convert it with " + type_name(wanted) + "(...)");
        throw CompileError(pos, "expected " + type_name(wanted) + ", found " + type_name(got), notes);
    }

    // The only places where a whole array may appear as a value.
    Type initializer(Expr& e, bool allow_name = false) {
        if (e.kind == Expr::NewArray) {
            const Type element = expr(*e.args[0]);
            if (is_array(element) || element == Type::Void)
                throw CompileError(e.pos, "array elements must be int, float or bool");
            require(Type::Int, expr(*e.args[1]), e.args[1]->pos);
            return e.type = array_of(element);
        }
        if (e.kind == Expr::Call) return call(e);
        const Type t = expr(e, true);
        if (is_array(t) && !allow_name)
            throw CompileError(e.pos, "an array cannot be given a second name",
                               {"two names for one array would hide data races from the compiler"});
        return t;
    }

    Type expr(Expr& e, bool allow_array = false) {
        switch (e.kind) {
            case Expr::IntLit: return e.type = Type::Int;
            case Expr::FloatLit: return e.type = Type::Float;
            case Expr::BoolLit: return e.type = Type::Bool;
            case Expr::StringLit: throw CompileError(e.pos, "text can only be used inside print");
            case Expr::NewArray: throw CompileError(e.pos, "store a new array with 'let'");
            case Expr::Name:
                e.var = lookup(e.text, e.pos);
                e.type = e.var->type;
                if (is_array(e.type) && !allow_array)
                    throw CompileError(e.pos, "a whole array cannot be used here");
                return e.type;
            case Expr::Index: {
                const Type t = e.args[0]->kind == Expr::Name ? expr(*e.args[0], true) : Type::Void;
                if (!is_array(t)) throw CompileError(e.pos, "only an array variable can be indexed");
                require(Type::Int, expr(*e.args[1]), e.args[1]->pos);
                return e.type = element_of(t);
            }
            case Expr::Unary: {
                const Type t = expr(*e.args[0]);
                if (e.op == Tok::Bang) require(Type::Bool, t, e.pos);
                else if (!is_number(t)) throw CompileError(e.pos, "'-' needs int or float");
                return e.type = t;
            }
            case Expr::Binary: return binary(e);
            case Expr::Call: {
                const Type t = call(e);
                if (is_array(t)) throw CompileError(e.pos, "store this array with 'let' first");
                return t;
            }
        }
        return Type::Void;
    }

    Type binary(Expr& e) {
        const Type a = expr(*e.args[0]);
        const Type b = expr(*e.args[1]);
        require(a, b, e.args[1]->pos);
        switch (e.op) {
            case Tok::AndAnd:
            case Tok::OrOr: require(Type::Bool, a, e.pos); return e.type = Type::Bool;
            case Tok::EqEq:
            case Tok::BangEq:
                if (a == Type::Void) throw CompileError(e.pos, "nothing to compare");
                return e.type = Type::Bool;
            case Tok::Percent: require(Type::Int, a, e.pos); return e.type = Type::Int;
            default: break;
        }
        if (!is_number(a)) throw CompileError(e.pos, "this operator needs int or float");
        const bool compares = e.op == Tok::Lt || e.op == Tok::LtEq || e.op == Tok::Gt || e.op == Tok::GtEq;
        return e.type = compares ? Type::Bool : a;
    }

    void count(const Expr& e, std::size_t n) {
        if (e.args.size() != n)
            throw CompileError(e.pos, "'" + e.text + "' takes " + std::to_string(n) + " argument(s), found " +
                                          std::to_string(e.args.size()));
    }

    Type call(Expr& e) {
        const std::string& n = e.text;
        if (n == "print") throw CompileError(e.pos, "print gives no value");
        if (n == "len") {
            count(e, 1);
            if (e.args[0]->kind != Expr::Name || !is_array(expr(*e.args[0], true)))
                throw CompileError(e.pos, "len needs an array variable");
            return e.type = Type::Int;
        }
        if (n == "int" || n == "float") {
            count(e, 1);
            if (!is_number(expr(*e.args[0]))) throw CompileError(e.pos, "only numbers can be converted");
            return e.type = n == "int" ? Type::Int : Type::Float;
        }
        if (n == "sqrt") {
            count(e, 1);
            require(Type::Float, expr(*e.args[0]), e.args[0]->pos);
            return e.type = Type::Float;
        }
        if (n == "min" || n == "max") {
            count(e, 2);
            const Type a = expr(*e.args[0]);
            if (!is_number(a)) throw CompileError(e.pos, "'" + n + "' needs int or float");
            require(a, expr(*e.args[1]), e.args[1]->pos);
            return e.type = a;
        }
        if (n == "now") {
            count(e, 0);
            return e.type = Type::Float;
        }

        const auto it = functions_.find(n);
        if (it == functions_.end()) throw CompileError(e.pos, "unknown function '" + n + "'");
        e.callee = it->second;
        count(e, e.callee->params.size());
        for (std::size_t i = 0; i < e.args.size(); ++i) {
            require(e.callee->params[i].type, expr(*e.args[i], true), e.args[i]->pos);
            for (std::size_t j = 0; j < i; ++j)
                if (is_array(e.args[i]->type) && e.args[i]->var == e.args[j]->var)
                    throw CompileError(e.args[i]->pos, "'" + e.args[i]->text + "' is passed twice",
                                       {"the function would have two names for one array"});
        }
        return e.type = e.callee->result;
    }

    // ---- effects: does a function print, or write to an array it was given? ----
    void visit(const Expr& e, const std::function<void(const Expr&)>& fn) {
        fn(e);
        for (const auto& a : e.args) visit(*a, fn);
    }
    void visit(const std::vector<StmtPtr>& body, const std::function<void(const Stmt&)>& on_stmt,
               const std::function<void(const Expr&)>& on_expr) {
        for (const auto& s : body) {
            on_stmt(*s);
            for (const Expr* e : {s->target.get(), s->value.get(), s->lo.get(), s->hi.get()})
                if (e) visit(*e, on_expr);
            for (const auto& a : s->args) visit(*a, on_expr);
            visit(s->body, on_stmt, on_expr);
            visit(s->otherwise, on_stmt, on_expr);
        }
    }

    // Functions can call each other, so repeat until nothing new is learned.
    void find_effects() {
        for (bool changed = true; changed;) {
            changed = false;
            for (auto& f : program_.functions) {
                auto set_prints = [&] { if (!f->prints) f->prints = changed = true; };
                auto set_writes = [&](const Var* v) {
                    for (std::size_t i = 0; i < f->params.size(); ++i)
                        if (f->params[i].var.get() == v && !f->writes_param[i]) f->writes_param[i] = changed = true;
                };
                visit(f->body,
                      [&](const Stmt& s) {
                          if (s.kind == Stmt::Print) set_prints();
                          if (s.kind == Stmt::Assign && s.target->kind == Expr::Index) set_writes(s.target->args[0]->var);
                      },
                      [&](const Expr& e) {
                          if (e.kind != Expr::Call || !e.callee) return;
                          if (e.callee->prints) set_prints();
                          for (std::size_t i = 0; i < e.args.size(); ++i)
                              if (e.callee->writes_param[i]) set_writes(e.args[i]->var);
                      });
            }
        }
    }

    void check_parallel(const std::vector<StmtPtr>& body) {
        visit(body,
              [](const Stmt& s) {
                  if (s.kind != Stmt::For || !s.parallel) return;
                  const auto issues = find_races(s);
                  if (!issues.empty()) throw CompileError(issues[0].pos, issues[0].message, issues[0].notes);
              },
              [](const Expr&) {});
    }

    Program& program_;
    std::unordered_map<std::string, Function*> functions_;
    std::vector<std::unordered_map<std::string, Var*>> scopes_;
    Function* current_ = nullptr;
    int next_id_ = 0;
};

}  // namespace

void check(Program& program) { Checker(program).run(); }
