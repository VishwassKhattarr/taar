#!/usr/bin/env bash
# tests/run/*.taar  must compile and print exactly what the .out file says,
#                   with 1, 2 and 7 threads
# tests/fail/*.taar must be refused with the text on their first line
set -u
taarc=$1; here=$(cd "$(dirname "$0")" && pwd); tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
passed=0; failed=0
bad() { echo "FAIL $1"; failed=$((failed + 1)); }
for t in "$here"/run/*.taar; do
  name=$(basename "$t" .taar)
  if ! "$taarc" "$t" -o "$tmp/p" 2>"$tmp/err"; then bad "$name: did not compile"; cat "$tmp/err"; continue; fi
  ok=1
  for threads in 1 2 7; do
    TAAR_THREADS=$threads "$tmp/p" >"$tmp/out" 2>&1
    if ! diff "$here/run/$name.out" "$tmp/out" >"$tmp/diff"; then bad "$name with $threads threads"; cat "$tmp/diff"; ok=0; break; fi
  done
  passed=$((passed + ok))
done
for t in "$here"/fail/*.taar; do
  name=$(basename "$t" .taar); want=$(head -1 "$t" | sed 's|^// ||')
  if "$taarc" "$t" --check 2>"$tmp/err"; then bad "$name: should not compile"
  elif ! grep -qF "$want" "$tmp/err"; then bad "$name: wrong message"; cat "$tmp/err"
  else passed=$((passed + 1)); fi
done
echo "$passed passed, $failed failed"
[ "$failed" = 0 ]
