# Taar

A small compiled language that **refuses to compile data races**. Written in C++17, it generates LLVM IR and produces native programs.

*Taar* (तार) means *thread* or *wire* in Hindi.

**[Try it in your browser](https://vishwasskhattarr.github.io/taar/)**

```
parallel for i in 1..n {
  a[i] = a[i - 1] + 1;
}
```
```
error: data race on 'a'
 --> examples/race.taar:6:5
  |
6 |     a[i] = a[i - 1] + 1;
  |     ^
  = one iteration writes a[i], and the iteration 1 step away reads the same element through a[i - 1] on line 6
  = help: write the results to a second array
```

In C with OpenMP, the same loop compiles without a warning and can give wrong answers.

## What it does

- **`parallel for`** splits a loop across threads, but only after the compiler proves that the iterations cannot affect each other
- **`reduce(+: total)`** combines results safely, with `+`, `*`, `min` or `max`
- **Same answer every time:** results do not depend on the number of threads, even for floats
- **`--suggest`** finds ordinary loops that could safely be parallel, and explains what stops the others
- **No garbage collector:** every array has exactly one name, so the compiler knows when to free it
- Array bounds and division by zero are checked while the program runs

## Example

```
fn main() {
  let n = 1000000;
  let squares = [0; n];
  let total = 0;
  parallel for i in 0..n reduce(+: total) {
    squares[i] = i * i % 7;
    total += squares[i];
  }
  print("total:", total);
}
```

The language has `int`, `float`, `bool`, arrays, functions with recursion, `if`, `while`, `for`, and the builtins `print`, `len`, `min`, `max`, `sqrt`, `int`, `float` and `now`.

## Run it

Needs CMake, a C++17 compiler and clang 15 or newer. On Windows, use WSL.

```bash
sudo apt install build-essential cmake clang
cmake -S . -B build && cmake --build build
./build/taarc examples/mandelbrot.taar -o mandelbrot && ./mandelbrot
./build/taarc examples/race.taar                  # refuses to compile
./build/taarc examples/matrix.taar --suggest
TAAR_THREADS=1 ./mandelbrot                       # choose the number of threads
```

The browser playground is in `web/`. `web/build.sh` compiles the whole compiler to WebAssembly.

## How it works

```
source ─▶ lexer ─▶ parser ─▶ type checker ─▶ race checker ─▶ LLVM IR ─▶ clang ─▶ program
          tokens    syntax     names, types,    is every         text       + runtime.c
                    tree       array rules      loop safe?                  (thread pool)
```

For each array, the race checker writes every index as `stride * i + rest`. Two different iterations can only meet if the stride divides the difference between the two `rest` parts. It also understands `y * width + x` with an inner loop over `x`. Anything it cannot prove is rejected.

## Testing

```bash
tests/run.sh build/taarc                   # 23 programs, each run with 1, 2 and 7 threads
python3 tests/fuzz_races.py build/taarc    # random loops, checked by brute force
```

The fuzzer generates random loops and simulates every loop the compiler accepts, looking for a real conflict. Across 60,000 loops, it found no unsafe loop that had been accepted. This is evidence and not a proof.

## Speed

Median times on 2 CPU cores. The C version was built with `clang -O2`.

| Program | C, 1 thread | Taar, 1 thread | Taar, 2 threads |
|---|---|---|---|
| Mandelbrot, 1200 x 800 | 0.60 s | 0.61 s | 0.33 s |
| Matrix multiply, 700 x 700 | not measured | 0.110 s | 0.077 s |

## Limits

- Some safe loops are refused, for example `a[k * step]` when `step` is not known to be non-zero
- No structs, arrays of arrays or text variables
- Integer overflow wraps around
- The compiler stops at the first error
