@echo off
rem 静态库归档器：zig 自带的 LLVM ar。
python -m ziglang ar %*
