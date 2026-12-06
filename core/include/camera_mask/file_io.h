// 文件读写辅助（工具与测试使用，不属于效果流水线）。
// 路径按 UTF-8 解释；Windows 下先按 UTF-8 转宽字符用 _wfopen 打开，
// 失败再按本机 ANSI 代码页用 fopen 打开（命令行 argv 通常是 ANSI）。
// 不使用 std::filesystem 与 locale，避免不同工具链的本地化差异。
#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace camera_mask {

struct FileCloser {
  void operator()(std::FILE* f) const {
    if (f) std::fclose(f);
  }
};

using FilePtr = std::unique_ptr<std::FILE, FileCloser>;

FilePtr openFileRead(const std::string& path);
FilePtr openFileWrite(const std::string& path);

bool readTextFile(const std::string& path, std::string& out, std::string* error = nullptr);
bool writeTextFile(const std::string& path, const std::string& text, std::string* error = nullptr);
bool readBinaryFile(const std::string& path, std::vector<uint8_t>& out,
                    std::string* error = nullptr);

}  // namespace camera_mask
