@echo off
rem 本机没有 MSVC 时，用 zig 自带的 clang 充当 C++ 编译器（通过 pip 安装的 ziglang）。
python -m ziglang c++ %*
