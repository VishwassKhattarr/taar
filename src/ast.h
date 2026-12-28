#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "token.h"

enum class Type { Void, Int, Float, Bool, IntArray, FloatArray, BoolArray };

std::string type_name(Type t);
bool is_array(Type t);
Type element_of(Type array);
Type array_of(Type element);

struct Expr;
struct Stmt;
struct Function;
using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;

// One declared variable. The checker creates it, and every use points to it,
// so later stages never have to look names up again.
struct Var {
    std::string name;
    Type type = Type::Void;
    Pos pos;
    int id = 0;
    bool is_param = false;
    int assignments = 0;          // writes after the declaration
    const Expr* init = nullptr;   // for "let"
    const Stmt* loop = nullptr;   // the loop, if this is a loop variable
};

struct Expr {
    enum Kind { IntLit, FloatLit, BoolLit, StringLit, Name, Unary, Binary, Call, Index, NewArray };
    Kind kind;
    Pos pos;

    std::int64_t int_value = 0;
    double float_value = 0;
    bool bool_value = false;
    std::string text;              // name, string contents, or called function
    Tok op = Tok::End;             // Unary, Binary
    std::vector<ExprPtr> args;     // operands / call arguments
                                   // Index: {array, index}   NewArray: {value, length}

    // filled in by the checker
    Type type = Type::Void;
    Var* var = nullptr;            // Name
    Function* callee = nullptr;    // Call, null for builtins
};

struct Reduction {
    std::string op;                // "+", "*", "min" or "max"
    std::string name;
    Pos pos;
    Var* var = nullptr;
};

struct Stmt {
    enum Kind { Let, Assign, If, While, For, Return, ExprStmt, Print, Block };
    Kind kind;
    Pos pos;

    std::string name;              // Let, For
    Type declared = Type::Void;    // Let with a type
    Tok op = Tok::Assign;          // Assign: =, +=, -=, *=
    ExprPtr target;                // Assign: a Name or an Index
    ExprPtr value;                 // Let, Assign, Return, ExprStmt, If/While condition
    ExprPtr lo, hi;                // For
    std::vector<ExprPtr> args;     // Print
    std::vector<StmtPtr> body;     // If, While, For, Block
    std::vector<StmtPtr> otherwise;
    bool parallel = false;
    std::vector<Reduction> reductions;

    std::unique_ptr<Var> var;      // Let, For (owned here)
};

struct Param {
    std::string name;
    Type type;
    Pos pos;
    std::unique_ptr<Var> var;
};

struct Function {
    std::string name;
    Pos pos;
    std::vector<Param> params;
    Type result = Type::Void;
    std::vector<StmtPtr> body;

    // effects, used by the race checker
    bool prints = false;
    std::vector<bool> writes_param;
};

struct Program {
    std::vector<std::unique_ptr<Function>> functions;
};

Program parse(const std::vector<Token>& tokens);
void check(Program& program);
std::string generate(const Program& program);
