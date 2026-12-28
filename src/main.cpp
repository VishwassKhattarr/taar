#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <sstream>

#include "ast.h"
#include "races.h"

#ifndef TAAR_RUNTIME
#define TAAR_RUNTIME "runtime/runtime.c"
#endif

static void report(const std::string& kind, const std::string& path, const std::string& source, Pos pos,
                   const std::string& message, const std::vector<std::string>& notes) {
    std::istringstream lines(source);
    std::string text;
    for (int i = 0; i < pos.line; ++i) std::getline(lines, text);
    const std::string number = std::to_string(pos.line);
    const std::string margin(number.size(), ' ');
    std::cerr << kind << ": " << message << "\n"
              << margin << "--> " << path << ":" << pos.line << ":" << pos.col << "\n"
              << margin << " |\n" << number << " | " << text << "\n"
              << margin << " | " << std::string(pos.col > 0 ? pos.col - 1 : 0, ' ') << "^\n";
    for (const auto& n : notes) std::cerr << margin << " = " << n << "\n";
}

// --suggest: which ordinary loops could be made parallel, and what stops the rest?
static void suggest(const Program& program, const std::string& path) {
    std::function<void(const std::vector<StmtPtr>&)> visit = [&](const std::vector<StmtPtr>& body) {
        for (const auto& s : body) {
            if (s->kind == Stmt::For && !s->parallel) {
                const auto issues = find_races(*s);
                std::cout << path << ":" << s->pos.line << ": for " << s->name << ": ";
                if (issues.empty()) std::cout << "safe to make parallel\n";
                else {
                    std::cout << "not safe, line " << issues[0].pos.line << ": " << issues[0].message << "\n";
                    if (!issues[0].notes.empty()) std::cout << "    " << issues[0].notes.back() << "\n";
                }
            }
            visit(s->body);
            visit(s->otherwise);
        }
    };
    for (const auto& f : program.functions) visit(f->body);
}

static std::string quote(const std::string& s) {   // for the shell
    std::string out = "'";
    for (char c : s) out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return out + "'";
}

static int usage() {
    std::cerr << "usage: taarc file.taar [-o program]   compile\n"
                 "       taarc file.taar --check        only look for errors\n"
                 "       taarc file.taar --suggest      find loops that could be parallel\n"
                 "       taarc file.taar --tokens       print the lexer's output\n"
                 "       taarc file.taar --ir           print the LLVM IR\n";
    return 2;
}

int main(int argc, char** argv) {
    std::string input, output = "a.out", mode;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) output = argv[++i];
        else if (a == "--check" || a == "--suggest" || a == "--tokens" || a == "--ir") mode = a;
        else if (input.empty() && a[0] != '-') input = a;
        else return usage();
    }
    if (input.empty()) return usage();

    std::ifstream file(input);
    if (!file) {
        std::cerr << "error: cannot open " << input << "\n";
        return 1;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::string source = buffer.str();

    try {
        const auto tokens = lex(source);
        if (mode == "--tokens") {
            for (const auto& t : tokens) std::cout << t.pos.line << ":" << t.pos.col << "  " << t.text << "\n";
            return 0;
        }
        Program program = parse(tokens);
        check(program);
        if (mode == "--check") return 0;
        if (mode == "--suggest") {
            suggest(program, input);
            return 0;
        }
        const std::string ir = generate(program);
        if (mode == "--ir") {
            std::cout << ir;
            return 0;
        }

        const std::string ir_path = output + ".ll";
        std::ofstream(ir_path) << ir;
        const char* clang = std::getenv("TAAR_CLANG");
        const char* flags = std::getenv("TAAR_CFLAGS");
        const std::string command = std::string(clang ? clang : "clang") + " -O2 -Wno-override-module " +
                                    (flags ? flags : "") + " " + quote(ir_path) + " " + quote(TAAR_RUNTIME) +
                                    " -o " + quote(output) + " -pthread -lm";
        const int status = std::system(command.c_str());
        std::remove(ir_path.c_str());
        if (status != 0) {
            std::cerr << "error: clang could not build the program\n";
            return 1;
        }
    } catch (const CompileError& e) {
        report("error", input, source, e.pos, e.what(), e.notes);
        return 1;
    }
}
