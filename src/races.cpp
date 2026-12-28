#include "races.h"

#include <algorithm>
#include <functional>
#include <map>
#include <optional>
#include <set>

// How it works
// ------------
// Two iterations race if they touch the same memory and at least one writes.
// There are three kinds of shared memory in a loop body:
//   1. outer variables   -> may only be changed through a reduction
//   2. outer arrays      -> every index must differ between iterations
//   3. called functions  -> looked up in the effects found by the checker
//
// For arrays, each index is written as   stride * i + rest   (i = loop variable).
// Iterations i and j collide when
//        stride * i + rest1 == stride * j + rest2
//   <=>  stride * (i - j)   == rest2 - rest1
// With a constant stride this has a solution with i != j only if the stride
// divides (rest2 - rest1) and the difference is not zero.
//
// Anything that cannot be written in this form is rejected. The checker may
// refuse a safe loop, but it must never accept an unsafe one.

namespace {

// A sum of products, e.g. 3*i*w + x + 2, as {[i,w]: 3, [x]: 1, []: 2}.
using Term = std::vector<const Var*>;
struct ById {
    bool operator()(const Term& a, const Term& b) const {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                            [](const Var* x, const Var* y) { return x->id < y->id; });
    }
};
using Poly = std::map<Term, std::int64_t, ById>;

// Keeps every number small, so index arithmetic cannot wrap around.
constexpr std::int64_t kLimit = std::int64_t{1} << 31;

bool add(Poly& to, const Term& term, std::int64_t k) {
    std::int64_t& slot = to[term];
    slot += k;
    if (slot > kLimit || slot < -kLimit) return false;
    if (slot == 0) to.erase(term);
    return true;
}
std::optional<Poly> combine(const Poly& a, const Poly& b, int sign) {
    Poly out = a;
    for (const auto& [t, k] : b)
        if (!add(out, t, sign * k)) return std::nullopt;
    return out;
}
std::optional<Poly> multiply(const Poly& a, const Poly& b) {
    Poly out;
    for (const auto& [ta, ka] : a)
        for (const auto& [tb, kb] : b) {
            Term t = ta;
            t.insert(t.end(), tb.begin(), tb.end());
            std::sort(t.begin(), t.end(), [](const Var* x, const Var* y) { return x->id < y->id; });
            std::int64_t k;
            if (__builtin_mul_overflow(ka, kb, &k) || k > kLimit || k < -kLimit || !add(out, t, k))
                return std::nullopt;
        }
    return out;
}
std::optional<std::int64_t> constant(const Poly& p) {
    if (p.empty()) return 0;
    if (p.size() == 1 && p.begin()->first.empty()) return p.begin()->second;
    return std::nullopt;
}

struct Access {
    const Var* array;
    const Expr* index;   // null: the whole array, through a function call
    bool write;
    Pos pos;
};

struct Shape {           // index = stride * i + rest
    Poly stride, rest;
};

std::string show(const Expr& e) {
    static const std::map<Tok, std::string> ops = {
        {Tok::Plus, " + "}, {Tok::Minus, " - "}, {Tok::Star, " * "}, {Tok::Slash, " / "}, {Tok::Percent, " % "}};
    switch (e.kind) {
        case Expr::IntLit: return std::to_string(e.int_value);
        case Expr::Name: return e.text;
        case Expr::Index: return show(*e.args[0]) + "[" + show(*e.args[1]) + "]";
        case Expr::Unary: return "-" + show(*e.args[0]);
        case Expr::Binary: {
            const auto it = ops.find(e.op);
            if (it == ops.end()) return "...";
            const bool tight = e.op == Tok::Star || e.op == Tok::Slash || e.op == Tok::Percent;
            auto side = [&](const Expr& x, bool right) {
                const bool wrap = x.kind == Expr::Binary && (tight || right);
                return wrap ? "(" + show(x) + ")" : show(x);
            };
            return side(*e.args[0], false) + it->second + side(*e.args[1], true);
        }
        case Expr::Call: return e.text + "(...)";
        default: return "...";
    }
}

class RaceFinder {
public:
    explicit RaceFinder(const Stmt& loop) : loop_(loop), i_(loop.var.get()) {}

    std::vector<RaceIssue> run() {
        collect_locals(loop_.body);
        statements(loop_.body);
        std::set<const Var*> done;
        for (const Access& a : accesses_)
            if (a.write && done.insert(a.array).second) check_array(a.array);
        std::stable_sort(issues_.begin(), issues_.end(), [](const RaceIssue& a, const RaceIssue& b) {
            return a.pos.line != b.pos.line ? a.pos.line < b.pos.line : a.pos.col < b.pos.col;
        });
        return issues_;
    }

private:
    void report(Pos p, std::string message, std::vector<std::string> notes) {
        issues_.push_back({p, std::move(message), std::move(notes)});
    }

    void collect_locals(const std::vector<StmtPtr>& body) {
        for (const auto& s : body) {
            if (s->var) locals_.insert(s->var.get());
            collect_locals(s->body);
            collect_locals(s->otherwise);
        }
    }
    bool outer(const Var* v) const { return v != i_ && !locals_.count(v); }
    const Reduction* reduction(const Var* v) const {
        for (const auto& r : loop_.reductions)
            if (r.var == v) return &r;
        return nullptr;
    }

    // ---- step 1: walk the body, noting what each iteration shares ----
    void statements(const std::vector<StmtPtr>& body) {
        for (const auto& s : body) {
            if (s->kind == Stmt::Assign) { assign(*s); continue; }
            if (s->kind == Stmt::Print)
                report(s->pos, "print cannot be used in a parallel loop",
                       {"iterations finish in any order, so the output would change between runs"});
            if (s->kind == Stmt::Return)
                report(s->pos, "a parallel loop cannot return", {"other iterations may still be running"});
            for (const Expr* e : {s->value.get(), s->lo.get(), s->hi.get()})
                if (e) reads(*e);
            for (const auto& a : s->args)
                if (a->kind != Expr::StringLit) reads(*a);
            statements(s->body);
            statements(s->otherwise);
        }
    }

    void assign(const Stmt& s) {
        const Expr& target = *s.target;
        if (target.kind == Expr::Index) {
            if (outer(target.args[0]->var)) accesses_.push_back({target.args[0]->var, target.args[1].get(), true, target.pos});
            reads(*target.args[1]);
            reads(*s.value);
            return;
        }
        const Var* v = target.var;
        if (!outer(v)) { reads(*s.value); return; }

        const Reduction* r = reduction(v);
        if (!r) {
            const std::string op = s.op == Tok::StarEq ? "*" : "+";
            std::vector<std::string> notes = {"'" + v->name + "' is shared by every iteration, so updates can be lost"};
            if (s.op == Tok::PlusEq || s.op == Tok::StarEq)
                notes.push_back("help: add reduce(" + op + ": " + v->name + ") after the loop range");
            else
                notes.push_back("help: declare it inside the loop if each iteration needs its own");
            report(s.pos, "data race on '" + v->name + "'", notes);
            reads(*s.value);
            return;
        }
        // Allowed: s += e, s *= e, s = min(s, e), s = max(s, e)
        const Expr& value = *s.value;
        if ((r->op == "+" && s.op == Tok::PlusEq) || (r->op == "*" && s.op == Tok::StarEq)) { reads(value); return; }
        if (s.op == Tok::Assign && value.kind == Expr::Call && !value.callee && value.text == r->op &&
            value.args[0]->kind == Expr::Name && value.args[0]->var == v) { reads(*value.args[1]); return; }
        const bool sum = r->op == "+" || r->op == "*";
        report(s.pos, "'" + v->name + "' is not updated the way its reduction says",
               {"use: " + v->name + (sum ? " " + r->op + "= ..." : " = " + r->op + "(" + v->name + ", ...)")});
    }

    void reads(const Expr& e) {
        if (e.kind == Expr::Name && reduction(e.var))
            report(e.pos, "'" + e.text + "' cannot be read inside the loop that reduces it",
                   {"each thread only has part of the result until the loop ends"});
        if (e.kind == Expr::Index && outer(e.args[0]->var))
            accesses_.push_back({e.args[0]->var, e.args[1].get(), false, e.pos});
        if (e.kind == Expr::Call && e.callee) {
            if (e.callee->prints)
                report(e.pos, "'" + e.text + "' prints, so it cannot run in a parallel loop",
                       {"iterations finish in any order, so the output would change between runs"});
            for (std::size_t k = 0; k < e.args.size(); ++k)
                if (is_array(e.args[k]->type) && outer(e.args[k]->var))
                    accesses_.push_back({e.args[k]->var, nullptr, e.callee->writes_param[k], e.args[k]->pos});
        }
        for (const auto& a : e.args) reads(*a);
    }

    // ---- step 2: turn an index into stride * i + rest ----
    std::optional<Poly> poly(const Expr& e) const {
        if (e.kind == Expr::IntLit) {
            Poly p;
            if (!add(p, {}, e.int_value)) return std::nullopt;
            return p;
        }
        if (e.kind == Expr::Name) {
            const Var* v = e.var;
            // A local that never changes stands for its initial value.
            if (locals_.count(v) && !v->loop) {
                if (v->assignments > 0 || !v->init) return std::nullopt;
                return poly(*v->init);
            }
            return Poly{{{v}, 1}};
        }
        if (e.kind == Expr::Unary && e.op == Tok::Minus) {
            const auto a = poly(*e.args[0]);
            return a ? combine({}, *a, -1) : std::nullopt;
        }
        if (e.kind == Expr::Binary) {
            if (e.op != Tok::Plus && e.op != Tok::Minus && e.op != Tok::Star) return std::nullopt;
            const auto a = poly(*e.args[0]), b = poly(*e.args[1]);
            if (!a || !b) return std::nullopt;
            return e.op == Tok::Star ? multiply(*a, *b) : combine(*a, *b, e.op == Tok::Plus ? 1 : -1);
        }
        return std::nullopt;
    }

    bool fixed(const Poly& p) const {   // same value in every iteration
        for (const auto& [term, k] : p)
            for (const Var* v : term)
                if (!outer(v)) return false;
        return true;
    }

    std::optional<Shape> shape(const Expr& index) const {
        const auto p = poly(index);
        if (!p) return std::nullopt;
        Shape s;
        for (const auto& [term, k] : *p) {
            const auto uses = std::count(term.begin(), term.end(), i_);
            if (uses > 1) return std::nullopt;   // i * i
            Term others;
            for (const Var* v : term)
                if (v != i_) others.push_back(v);
            (uses ? s.stride : s.rest)[others] = k;
        }
        if (!fixed(s.stride)) return std::nullopt;
        return s;
    }

    // Is 0 <= rest < stride? Then iteration i only touches its own block of
    // the array, from stride*i up to stride*(i+1). Covers a[y * width + x].
    bool inside_block(const Shape& s) const {
        const auto width = constant(s.stride);
        if (const auto c = constant(s.rest)) return width && *c >= 0 && *c < *width;
        if (s.rest.size() != 1) return false;
        const auto& [term, k] = *s.rest.begin();
        if (k != 1 || term.size() != 1 || !term[0]->loop) return false;
        const auto lo = poly(*term[0]->loop->lo), hi = poly(*term[0]->loop->hi);
        if (!lo || !hi || !constant(*lo) || *constant(*lo) < 0) return false;
        if (*hi == s.stride) return true;
        return width && constant(*hi) && *constant(*hi) <= *width;
    }

    // ---- step 3: compare every pair of accesses to one array ----
    void check_array(const Var* array) {
        std::vector<Access> all;
        for (const Access& a : accesses_)
            if (a.array == array) all.push_back(a);

        std::vector<Shape> shapes;
        for (const Access& a : all) {
            if (!a.index) {
                report(a.pos, "data race on '" + array->name + "'",
                       {a.write ? "this function writes to the array, and every iteration calls it"
                                : "this function may read any element while another iteration writes one"});
                return;
            }
            const auto s = shape(*a.index);
            if (!s) {
                report(a.pos, "cannot prove that '" + name(a) + "' is safe in parallel",
                       {"the index must look like  number * " + i_->name + " + something fixed,",
                        "or  " + i_->name + " * width + x  with an inner loop  for x in 0..width"});
                return;
            }
            shapes.push_back(*s);
        }

        const bool same_stride = std::all_of(shapes.begin(), shapes.end(),
                                             [&](const Shape& s) { return s.stride == shapes[0].stride; });
        if (same_stride && std::all_of(shapes.begin(), shapes.end(), [&](const Shape& s) { return inside_block(s); }))
            return;

        for (std::size_t w = 0; w < all.size(); ++w) {
            if (!all[w].write) continue;
            for (std::size_t o = 0; o < all.size(); ++o)
                if (!compare(all[w], shapes[w], all[o], shapes[o])) return;
        }
    }

    std::string name(const Access& a) const { return a.array->name + "[" + show(*a.index) + "]"; }

    bool compare(const Access& w, const Shape& ws, const Access& o, const Shape& os) {
        const std::string title = "data race on '" + w.array->name + "'";
        const std::string verb = o.write ? "writes" : "reads";
        if (ws.stride.empty()) {
            report(w.pos, title, {"every iteration writes " + name(w)});
            return false;
        }
        const auto diff = combine(ws.rest, os.rest, -1);
        const auto stride = constant(ws.stride);
        const auto distance = diff ? constant(*diff) : std::nullopt;
        if (!stride || !distance || !(ws.stride == os.stride) || !fixed(ws.rest) || !fixed(os.rest)) {
            report(w.pos, "cannot prove that '" + name(w) + "' is safe in parallel",
                   {"another iteration " + verb + " " + name(o) + " on line " + std::to_string(o.pos.line) +
                    ", and the two may overlap"});
            return false;
        }
        if (*distance == 0 || *distance % *stride != 0) return true;
        const std::int64_t gap = std::abs(*distance / *stride);
        report(w.pos, title,
               {"one iteration writes " + name(w) + ", and the iteration " + std::to_string(gap) +
                    (gap == 1 ? " step" : " steps") + " away " + verb + " the same element through " + name(o) +
                    " on line " + std::to_string(o.pos.line),
                o.write ? "help: make every iteration write to its own element"
                        : "help: write the results to a second array"});
        return false;
    }

    const Stmt& loop_;
    const Var* i_;
    std::set<const Var*> locals_;
    std::vector<Access> accesses_;
    std::vector<RaceIssue> issues_;
};

}  // namespace

std::vector<RaceIssue> find_races(const Stmt& loop) { return RaceFinder(loop).run(); }
