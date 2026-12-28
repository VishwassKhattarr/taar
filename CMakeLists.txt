cmake_minimum_required(VERSION 3.14)
project(taar CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_executable(taarc src/main.cpp src/lexer.cpp src/parser.cpp src/checker.cpp src/races.cpp src/codegen.cpp)
target_compile_options(taarc PRIVATE -Wall -Wextra)
target_compile_definitions(taarc PRIVATE TAAR_RUNTIME="${CMAKE_SOURCE_DIR}/runtime/runtime.c")

enable_testing()
add_test(NAME programs COMMAND ${CMAKE_SOURCE_DIR}/tests/run.sh $<TARGET_FILE:taarc>)
