#include "camera_mask/file_io.h"

namespace camera_mask {
namespace {

#ifdef _WIN32
// 手写 UTF-8 -> UTF-16，避免依赖 locale / codecvt。
std::wstring utf8ToWide(const std::string& s) {
  std::wstring out;
  out.reserve(s.size());
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    unsigned int cp = 0;
    int extra = 0;
    if (c < 0x80) {
      cp = c;
      extra = 0;
    } else if ((c >> 5) == 0x6) {
      cp = c & 0x1Fu;
      extra = 1;
    } else if ((c >> 4) == 0xE) {
      cp = c & 0x0Fu;
      extra = 2;
    } else if ((c >> 3) == 0x1E) {
      cp = c & 0x07u;
      extra = 3;
    } else {
      cp = 0xFFFDu;
      extra = 0;
    }
    ++i;
    for (int k = 0; k < extra && i < s.size(); ++k, ++i) {
      const unsigned char cc = static_cast<unsigned char>(s[i]);
      if ((cc & 0xC0u) != 0x80u) {
        cp = 0xFFFDu;
        break;
      }
      cp = (cp << 6) | (cc & 0x3Fu);
    }
    if (cp >= 0x10000u) {
      cp -= 0x10000u;
      out.push_back(static_cast<wchar_t>(0xD800u + (cp >> 10)));
      out.push_back(static_cast<wchar_t>(0xDC00u + (cp & 0x3FFu)));
    } else {
      out.push_back(static_cast<wchar_t>(cp));
    }
  }
  return out;
}

std::FILE* openWide(const std::string& path, const wchar_t* mode) {
  if (path.empty()) return nullptr;
  const std::wstring w = utf8ToWide(path);
  if (w.empty()) return nullptr;
  return _wfopen(w.c_str(), mode);
}
#endif

std::FILE* openNarrow(const std::string& path, const char* mode) {
  if (path.empty()) return nullptr;
  return std::fopen(path.c_str(), mode);
}

}  // namespace

FilePtr openFileRead(const std::string& path) {
#ifdef _WIN32
  if (std::FILE* f = openWide(path, L"rb")) return FilePtr(f);
#endif
  return FilePtr(openNarrow(path, "rb"));
}

FilePtr openFileWrite(const std::string& path) {
#ifdef _WIN32
  if (std::FILE* f = openWide(path, L"wb")) return FilePtr(f);
#endif
  return FilePtr(openNarrow(path, "wb"));
}

bool readTextFile(const std::string& path, std::string& out, std::string* error) {
  FilePtr f = openFileRead(path);
  if (!f) {
    if (error) *error = "无法打开文件: " + path;
    return false;
  }
  std::string data;
  char buf[65536];
  size_t n = 0;
  while ((n = std::fread(buf, 1, sizeof(buf), f.get())) > 0) data.append(buf, n);
  out = std::move(data);
  return true;
}

bool writeTextFile(const std::string& path, const std::string& text, std::string* error) {
  FilePtr f = openFileWrite(path);
  if (!f) {
    if (error) *error = "无法写入文件: " + path;
    return false;
  }
  if (!text.empty()) {
    const size_t written = std::fwrite(text.data(), 1, text.size(), f.get());
    if (written != text.size()) {
      if (error) *error = "写入失败: " + path;
      return false;
    }
  }
  return true;
}

bool readBinaryFile(const std::string& path, std::vector<uint8_t>& out, std::string* error) {
  FilePtr f = openFileRead(path);
  if (!f) {
    if (error) *error = "无法打开文件: " + path;
    return false;
  }
  std::vector<uint8_t> data;
  uint8_t buf[65536];
  size_t n = 0;
  while ((n = std::fread(buf, 1, sizeof(buf), f.get())) > 0) {
    data.insert(data.end(), buf, buf + n);
  }
  out = std::move(data);
  return true;
}

}  // namespace camera_mask
