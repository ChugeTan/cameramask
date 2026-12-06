// 极简 JSON 读写（无第三方依赖）。
// 只覆盖参数文件与回归数据需要的类型：null / bool / number / string / array / object。
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace camera_mask {

class JsonValue {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  Type type = Type::Null;
  bool boolean = false;
  double number = 0.0;
  std::string str;
  std::vector<JsonValue> items;                            // Array
  std::vector<std::pair<std::string, JsonValue>> members;   // Object（保持出现顺序）

  bool isNull() const { return type == Type::Null; }
  bool isBool() const { return type == Type::Bool; }
  bool isNumber() const { return type == Type::Number; }
  bool isString() const { return type == Type::String; }
  bool isArray() const { return type == Type::Array; }
  bool isObject() const { return type == Type::Object; }

  const JsonValue* find(const std::string& key) const;
  bool asBool(bool def) const;
  double asNumber(double def) const;
  std::string asString(const std::string& def) const;
};

bool parseJson(const std::string& text, JsonValue& out, std::string* error = nullptr);

std::string escapeJsonString(const std::string& s);

}  // namespace camera_mask
