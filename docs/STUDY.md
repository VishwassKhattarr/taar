# Study guide: Taar

About 2,150 lines of C++ and C. Read them in the order the compiler runs.

| Order | File | What it does | Rewrite it? |
|---|---|---|---|
| 1 | `src/lexer.cpp` | text to tokens | **Yes, all of it** |
| 2 | `src/parser.cpp` | tokens to a tree | **Yes, `expr`, `unary` and `primary`** |
| 3 | `src/checker.cpp` | names and types | `binary`, `assign` and `find_effects` |
| 4 | `src/races.cpp` | is this loop safe? | **Yes, `shape` and `compare`** |
| 5 | `src/codegen.cpp` | tree to LLVM IR | `loop`, `If` and `parallel` |
| 6 | `runtime/runtime.c` | thread pool | `work` and `worker` |

See each stage for yourself: `--tokens`, `--check` and `--ir`.

To practise, delete a function body, write your own, and run `tests/run.sh build/taarc`.

## The one idea to remember

Two iterations `i` and `j` touch the same element when

```
stride * i + rest1 == stride * j + rest2
stride * (i - j)   == rest2 - rest1
```

Work through these by hand, then check with the compiler:

| Loop body | stride | rest | Safe? |
|---|---|---|---|
| `a[i] = a[i-1]` | 1 | 0 and -1 | No: 1 divides -1 |
| `a[2*i] = a[2*i+1]` | 2 | 0 and 1 | Yes: 2 does not divide 1 |
| `a[2*i] = a[2*i+4]` | 2 | 0 and 4 | No: two steps apart |
| `a[3] = i` | 0 | 3 | No: everyone writes `a[3]` |

## Why each choice, and what else was possible

**Hand-written lexer and parser.** Clear error messages and nothing hidden. *Alternative:* Flex and Bison, which need less code but give worse errors.

**Precedence climbing.** `expr(min_prec)` parses only operators that bind at least that tightly. The `+ 1` on the right side makes `10 - 4 - 3` mean `(10 - 4) - 3`. *Alternative:* one function per precedence level.

**One name per array.** If `a` and `b` could be the same array, `a[i] = b[i-1]` could be a race that nobody can see. So a second name is not allowed, and an array cannot be passed twice in one call. *Alternative:* tracking ownership and borrowing like Rust, which is more flexible and far more complex.

**Say no when unsure.** Deciding exactly which loops are safe is impossible in general. A safe loop refused is annoying; an unsafe loop accepted is a wrong answer.

**LLVM IR as text.** You can read exactly what comes out, and it needs only clang. *Alternative:* LLVM's C++ API, which real compilers use. It checks the IR as you build it but changes between versions.

**Variables in stack slots.** `alloca`, `load` and `store` are easy to generate, and LLVM's *mem2reg* pass turns them into SSA registers.

**Fixed chunks, combined in order.** Float addition gives slightly different results in a different order. The chunks depend only on the loop length, so 1 thread and 7 threads give the same answer.

**A pool instead of new threads.** Starting a thread costs far more than waking one that already exists.

## The performance bug, a good interview story

The first parallel matrix multiply was **slower** than the ordinary loop.

1. **First guess: the arrays might overlap.** I told LLVM that they never do. No improvement, so I removed that code.
2. **Looked at the optimized IR.** The ordinary loop had vector instructions and no bounds checks. The parallel one had the opposite.
3. **Cause:** a parallel body becomes its own function, so LLVM no longer saw that `n` was 700 and could not prove that the indexes were in range.
4. **Fix:** pass known constants into the body (`with_constants`) and state that `i` stays inside the loop's range (`assume`).
5. **Result:** 1 thread now matches the ordinary loop, and 2 threads take 0.077 s instead of 0.110 s.

*Lesson:* measure and look before guessing. To see it again, make `with_constants` return `loaded` and run `examples/matrix.taar`.

## Questions an interviewer may ask

1. Why must variables be `alloca`'d in the entry block?
2. What breaks if `let b = a` is allowed for arrays?
3. Why does `a[y * w + x]` need the inner loop to be exactly `0..w`?
4. Why does each chunk's result get its own 64-byte cache line? *(Look up false sharing.)*
5. What happens to a `parallel for` inside another one, and why?
6. The fuzzer found no unsafe loops. Does that prove the checker is correct?

## Make it yours

- **Easy:** add `/=`, or a `%` example to `--suggest`
- **Medium:** add `break`, and decide what it should mean in a parallel loop
- **Hard:** accept `a[k * step]` when an `if step > 0` surrounds the loop
