#include "camera_mask/json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

namespace camera_mask {
namespace {

constexpr int kMaxDepth = 64;

class Parser {
 public:
  Parser(const std::string& text) : s_(text) {}

  bool parse(JsonValue& out, std::string* error) {
    skipWs();
    if (!parseValue(out, 0)) {
      if (error) *error = error_.empty() ? "JSON 解析失败" : error_;
      return false;
    }
    skipWs();
    if (pos_ != s_.size()) {
      if (error) *error = "JSON 尾部存在多余内容";
      return false;
    }
    return true;
  }

 private:
  const std::string& s_;
  size_t pos_ = 0;
  std::string error_;

  void skipWs() {
    while (pos_ < s_.size()) {
      const char c = s_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++pos_;
      } else {
        break;
      }
    }
  }

  bool fail(const char* msg) {
    if (error_.empty()) {
      std::ostringstream os;
      os << msg << "（偏移 " << pos_ << "）";
      error_ = os.str();
    }
    return false;
  }

  bool literal(const char* word) {
    const size_t n = std::char_traits<char>::length(word);
    if (s_.compare(pos_, n, word) != 0) return false;
    pos_ += n;
    return true;
  }

  bool parseValue(JsonValue& out, int depth) {
    if (depth > kMaxDepth) return fail("JSON 嵌套过深");
    if (pos_ >= s_.size()) return fail("JSON 意外结束");
    const char c = s_[pos_];
    switch (c) {
      case '{': return parseObject(out, depth);
      case '[': return parseArray(out, depth);
      case '"': {
        out.type = JsonValue::Type::String;
        return parseString(out.str);
      }
      case 't':
        if (!literal("true")) return fail("非法字面量");
        out.type = JsonValue::Type::Bool;
        out.boolean = true;
        return true;
      case 'f':
        if (!literal("false")) return fail("非法字面量");
        out.type = JsonValue::Type::Bool;
        out.boolean = false;
        return true;
      case 'n':
        if (!literal("null")) return fail("非法字面量");
        out.type = JsonValue::Type::Null;
        return true;
      default: return parseNumber(out);
    }
  }

  bool parseObject(JsonValue& out, int depth) {
    out.type = JsonValue::Type::Object;
    ++pos_;  // '{'
    skipWs();
    if (pos_ < s_.size() && s_[pos_] == '}') {
      ++pos_;
      return true;
    }
    while (true) {
      skipWs();
      if (pos_ >= s_.size() || s_[pos_] != '"') return fail("对象键必须是字符串");
      std::string key;
      if (!parseString(key)) return false;
      skipWs();
      if (pos_ >= s_.size() || s_[pos_] != ':') return fail("对象缺少 ':'");
      ++pos_;
      skipWs();
      JsonValue v;
      if (!parseValue(v, depth + 1)) return false;
      out.members.emplace_back(std::move(key), std::move(v));
      skipWs();
      if (pos_ >= s_.size()) return fail("对象未闭合");
      if (s_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (s_[pos_] == '}') {
        ++pos_;
        return true;
      }
      return fail("对象出现非法分隔符");
    }
  }

  bool parseArray(JsonValue& out, int depth) {
    out.type = JsonValue::Type::Array;
    ++pos_;  // '['
    skipWs();
    if (pos_ < s_.size() && s_[pos_] == ']') {
      ++pos_;
      return true;
    }
    while (true) {
      skipWs();
      JsonValue v;
      if (!parseValue(v, depth + 1)) return false;
      out.items.push_back(std::move(v));
      skipWs();
      if (pos_ >= s_.size()) return fail("数组未闭合");
      if (s_[pos_] == ',') {
        ++pos_;
        continue;
      }
      if (s_[pos_] == ']') {
        ++pos_;
        return true;
      }
      return fail("数组出现非法分隔符");
    }
  }

  bool parseString(std::string& out) {
    ++pos_;  // '"'
    out.clear();
    while (pos_ < s_.size()) {
      const char c = s_[pos_++];
      if (c == '"') return true;
      if (c != '\\') {
        out.push_back(c);
        continue;
      }
      if (pos_ >= s_.size()) break;
      const char e = s_[pos_++];
      switch (e) {
        case '"': out.push_back('"'); break;
        case '\\': out.push_back('\\'); break;
        case '/': out.push_back('/'); break;
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
          if (pos_ + 4 > s_.size()) return fail("\\u 转义不完整");
          unsigned code = 0;
          for (int i = 0; i < 4; ++i) {
            const char h = s_[pos_++];
            code <<= 4;
            if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
            else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
            else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
            else return fail("\\u 转义含非法十六进制");
          }
          // UTF-8 编码（BMP 范围，不处理代理对拆分）
          if (code < 0x80) {
            out.push_back(static_cast<char>(code));
          } else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          } else {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
          }
          break;
        }
        default: return fail("未知转义字符");
      }
    }
    return fail("字符串未闭合");
  }

  bool parseNumber(JsonValue& out) {
    const size_t start = pos_;
    if (pos_ < s_.size() && (s_[pos_] == '-' || s_[pos_] == '+')) ++pos_;
    bool any = false;
    while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') {
      ++pos_;
      any = true;
    }
    if (pos_ < s_.size() && s_[pos_] == '.') {
      ++pos_;
      while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') {
        ++pos_;
        any = true;
      }
    }
    if (!any) return fail("非法数字");
    if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < s_.size() && (s_[pos_] == '-' || s_[pos_] == '+')) ++pos_;
      bool exp_digits = false;
      while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') {
        ++pos_;
        exp_digits = true;
      }
      if (!exp_digits) return fail("指数部分缺少数字");
    }
    out.type = JsonValue::Type::Number;
    out.number = std::strtod(s_.substr(start, pos_ - start).c_str(), nullptr);
    return true;
  }
};

}  // namespace

const JsonValue* JsonValue::find(const std::string& key) const {
  if (type != Type::Object) return nullptr;
  for (const auto& kv : members) {
    if (kv.first == key) return &kv.second;
  }
  return nullptr;
}

bool JsonValue::asBool(bool def) const {
  if (type == Type::Bool) return boolean;
  if (type == Type::Number) return number != 0.0;
  return def;
}

double JsonValue::asNumber(double def) const {
  if (type == Type::Number) return number;
  if (type == Type::Bool) return boolean ? 1.0 : 0.0;
  return def;
}

std::string JsonValue::asString(const std::string& def) const {
  if (type == Type::String) return str;
  return def;
}

bool parseJson(const std::string& text, JsonValue& out, std::string* error) {
  JsonValue tmp;
  Parser p(text);
  if (!p.parse(tmp, error)) return false;
  out = std::move(tmp);
  return true;
}

std::string escapeJsonString(const std::string& s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\u%04x", c);
          out += buf;
        } else {
          out.push_back(static_cast<char>(c));
        }
    }
  }
  return out;
}

}  // namespace camera_mask
