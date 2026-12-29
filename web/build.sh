#!/bin/sh
# Builds the playground into web/dist: the whole compiler, as it is, in WebAssembly.
# Needs Emscripten (sudo apt install emscripten).
#   web/build.sh && python3 -m http.server -d web/dist
set -e
cd "$(dirname "$0")"
mkdir -p dist
em++ -std=c++17 -O2 -fexceptions web.cpp ../src/lexer.cpp ../src/parser.cpp ../src/checker.cpp ../src/races.cpp ../src/codegen.cpp \
  -o dist/taarc.js \
  -sMODULARIZE -sEXPORT_NAME=createTaar -sALLOW_MEMORY_GROWTH -sTOTAL_STACK=4MB -sEXPORTED_FUNCTIONS=_taar_run \
  -sEXPORTED_RUNTIME_METHODS=FS,ccall
cp index.html dist/
touch dist/.nojekyll
