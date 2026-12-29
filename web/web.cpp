// Lets the playground call the compiler: the same main(), with program.taar as its input.
#define main taarc_main
#include "../src/main.cpp"
#undef main

extern "C" int taar_run(const char* mode) {
    std::string args[] = {"taarc", "program.taar", mode};
    char* argv[] = {args[0].data(), args[1].data(), args[2].data(), nullptr};
    const int code = taarc_main(3, argv);
    std::cout.flush();
    return code;
}
