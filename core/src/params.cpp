#include "camera_mask/params.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

#include "camera_mask/json.h"

namespace camera_mask {
namespace {

void readFloat(const JsonValue& o, const char* key, float& v) {
  if (const JsonValue* n = o.find(key)) {
    if (n->isNumber()) v = static_cast<float>(n->number);
  }
}

void readInt(const JsonValue& o, const char* key, int& v) {
  if (const JsonValue* n = o.find(key)) {
    if (n->isNumber()) v = static_cast<int>(std::lround(n->number));
  }
}

void readBool(const JsonValue& o, const char* key, bool& v) {
  if (const JsonValue* n = o.find(key)) {
    if (n->isBool()) v = n->boolean;
  }
}

void readString(const JsonValue& o, const char* key, std::string& v) {
  if (const JsonValue* n = o.find(key)) {
    if (n->isString()) v = n->str;
  }
}

void readCurve(const JsonValue& o, const char* key, Curve& v) {
  const JsonValue* n = o.find(key);
  if (!n || !n->isArray()) return;
  Curve c;
  for (const JsonValue& item : n->items) {
    CurvePoint p;
    if (item.isArray() && item.items.size() >= 2) {
      p.t = static_cast<float>(item.items[0].asNumber(0.0));
      p.v = static_cast<float>(item.items[1].asNumber(0.0));
    } else if (item.isObject()) {
      const JsonValue* t = item.find("t");
      const JsonValue* val = item.find("v");
      if (!t || !val) continue;
      p.t = static_cast<float>(t->asNumber(0.0));
      p.v = static_cast<float>(val->asNumber(0.0));
    } else {
      continue;
    }
    c.push_back(p);
  }
  if (!c.empty()) v = c;
}

void paramsFromObject(const JsonValue& o, Params& p) {
  readString(o, "tint_color", p.tint_color);
  readFloat(o, "tint_strength", p.tint_strength);

  readBool(o, "e0_enabled", p.e0_enabled);
  readInt(o, "e0_max_particles", p.e0_max_particles);
  readFloat(o, "e0_emitter_duration", p.e0_emitter_duration);
  readCurve(o, "e0_birth_curve", p.e0_birth_curve);
  readFloat(o, "e0_life_min", p.e0_life_min);
  readFloat(o, "e0_life_max", p.e0_life_max);
  readFloat(o, "e0_size_min", p.e0_size_min);
  readFloat(o, "e0_size_max", p.e0_size_max);
  readFloat(o, "e0_size_scale", p.e0_size_scale);
  readFloat(o, "e0_box_x", p.e0_box_x);
  readFloat(o, "e0_box_y", p.e0_box_y);
  readFloat(o, "e0_box_z", p.e0_box_z);
  readInt(o, "e0_subuv", p.e0_subuv);
  readInt(o, "e0_frame_max", p.e0_frame_max);
  readFloat(o, "e0_max_alpha", p.e0_max_alpha);
  readFloat(o, "e0_no_alpha_on_texture", p.e0_no_alpha_on_texture);
  readFloat(o, "e0_alpha_exponent", p.e0_alpha_exponent);

  readBool(o, "e1_enabled", p.e1_enabled);
  readInt(o, "e1_max_particles", p.e1_max_particles);
  readFloat(o, "e1_birth_rate", p.e1_birth_rate);
  readFloat(o, "e1_emitter_duration", p.e1_emitter_duration);
  readFloat(o, "e1_life_min", p.e1_life_min);
  readFloat(o, "e1_life_max", p.e1_life_max);
  readFloat(o, "e1_size_min_x", p.e1_size_min_x);
  readFloat(o, "e1_size_max_x", p.e1_size_max_x);
  readFloat(o, "e1_size_min_y", p.e1_size_min_y);
  readFloat(o, "e1_size_max_y", p.e1_size_max_y);
  readFloat(o, "e1_size_scale", p.e1_size_scale);
  readFloat(o, "e1_box_x", p.e1_box_x);
  readFloat(o, "e1_box_y", p.e1_box_y);
  readFloat(o, "e1_box_z", p.e1_box_z);
  readCurve(o, "e1_alpha_curve", p.e1_alpha_curve);

  readFloat(o, "distortion_multiplier", p.distortion_multiplier);
  readFloat(o, "distortion_size", p.distortion_size);
  readFloat(o, "sampled_distort_size_x", p.sampled_distort_size_x);
  readFloat(o, "sampled_distort_size_y", p.sampled_distort_size_y);
  readFloat(o, "lines_size", p.lines_size);
  readFloat(o, "lines_distortion", p.lines_distortion);
  readFloat(o, "use_reveal_mask", p.use_reveal_mask);
  readInt(o, "block_px", p.block_px);

  readFloat(o, "head_offset_x", p.head_offset_x);
  readFloat(o, "head_offset_y", p.head_offset_y);
  readFloat(o, "head_offset_z", p.head_offset_z);
  readFloat(o, "face_width_m", p.face_width_m);

  readFloat(o, "scanline", p.scanline);
  readFloat(o, "chroma", p.chroma);
  readFloat(o, "noise", p.noise);
  readFloat(o, "vignette", p.vignette);
  readFloat(o, "tear", p.tear);
  readBool(o, "hud", p.hud);
}

std::string fmtFloat(float v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%.9g", static_cast<double>(v));
  return buf;
}

void writeCurve(std::ostringstream& os, const char* key, const Curve& c, const char* indent,
                bool pretty) {
  const char* nl = pretty ? "\n" : "";
  os << indent << "\"" << key << "\": [";
  for (size_t i = 0; i < c.size(); ++i) {
    if (i) os << ",";
    os << nl << indent << "  [" << nl << indent << "    " << fmtFloat(c[i].t) << "," << nl
       << indent << "    " << fmtFloat(c[i].v) << nl << indent << "  ]";
  }
  os << nl << indent << "]";
}

}  // namespace

Params defaultParams() { return Params(); }

bool parseParamsJson(const std::string& text, Params& out, std::string* error) {
  JsonValue root;
  if (!parseJson(text, root, error)) return false;
  if (!root.isObject()) {
    if (error) *error = "参数 JSON 顶层必须是对象";
    return false;
  }
  const JsonValue* params = root.find("params");
  const JsonValue& src = (params && params->isObject()) ? *params : root;
  Params p = defaultParams();
  paramsFromObject(src, p);
  out = p;
  return true;
}

bool parsePresetsJson(const std::string& text,
                      std::vector<std::pair<std::string, Params>>& out,
                      std::string* error) {
  JsonValue root;
  if (!parseJson(text, root, error)) return false;
  const JsonValue* presets = root.find("presets");
  if (!presets || !presets->isObject()) {
    if (error) *error = "预设 JSON 缺少 presets 对象";
    return false;
  }
  std::vector<std::pair<std::string, Params>> result;
  for (const auto& kv : presets->members) {
    if (!kv.second.isObject()) continue;
    Params p = defaultParams();
    paramsFromObject(kv.second, p);
    result.emplace_back(kv.first, p);
  }
  out = result;
  return true;
}

std::string serializeParamsJson(const Params& p, bool pretty) {
  std::ostringstream os;
  const char* nl = pretty ? "\n" : "";
  const char* ind = pretty ? "  " : "";
  os << "{";
  auto num = [&](const char* key, float v, bool comma = true) {
    os << nl << ind << "\"" << key << "\": " << fmtFloat(v) << (comma ? "," : "");
  };
  auto integer = [&](const char* key, int v, bool comma = true) {
    os << nl << ind << "\"" << key << "\": " << v << (comma ? "," : "");
  };
  auto boolean = [&](const char* key, bool v, bool comma = true) {
    os << nl << ind << "\"" << key << "\": " << (v ? "true" : "false") << (comma ? "," : "");
  };
  auto str = [&](const char* key, const std::string& v, bool comma = true) {
    os << nl << ind << "\"" << key << "\": \"" << escapeJsonString(v) << "\"" << (comma ? "," : "");
  };

  str("tint_color", p.tint_color);
  num("tint_strength", p.tint_strength);

  boolean("e0_enabled", p.e0_enabled);
  integer("e0_max_particles", p.e0_max_particles);
  num("e0_emitter_duration", p.e0_emitter_duration);
  os << nl << ind;
  writeCurve(os, "e0_birth_curve", p.e0_birth_curve, ind, pretty);
  os << ",";
  num("e0_life_min", p.e0_life_min);
  num("e0_life_max", p.e0_life_max);
  num("e0_size_min", p.e0_size_min);
  num("e0_size_max", p.e0_size_max);
  num("e0_size_scale", p.e0_size_scale);
  num("e0_box_x", p.e0_box_x);
  num("e0_box_y", p.e0_box_y);
  num("e0_box_z", p.e0_box_z);
  integer("e0_subuv", p.e0_subuv);
  integer("e0_frame_max", p.e0_frame_max);
  num("e0_max_alpha", p.e0_max_alpha);
  num("e0_no_alpha_on_texture", p.e0_no_alpha_on_texture);
  num("e0_alpha_exponent", p.e0_alpha_exponent);

  boolean("e1_enabled", p.e1_enabled);
  integer("e1_max_particles", p.e1_max_particles);
  num("e1_birth_rate", p.e1_birth_rate);
  num("e1_emitter_duration", p.e1_emitter_duration);
  num("e1_life_min", p.e1_life_min);
  num("e1_life_max", p.e1_life_max);
  num("e1_size_min_x", p.e1_size_min_x);
  num("e1_size_max_x", p.e1_size_max_x);
  num("e1_size_min_y", p.e1_size_min_y);
  num("e1_size_max_y", p.e1_size_max_y);
  num("e1_size_scale", p.e1_size_scale);
  num("e1_box_x", p.e1_box_x);
  num("e1_box_y", p.e1_box_y);
  num("e1_box_z", p.e1_box_z);
  os << nl << ind;
  writeCurve(os, "e1_alpha_curve", p.e1_alpha_curve, ind, pretty);
  os << ",";

  num("distortion_multiplier", p.distortion_multiplier);
  num("distortion_size", p.distortion_size);
  num("sampled_distort_size_x", p.sampled_distort_size_x);
  num("sampled_distort_size_y", p.sampled_distort_size_y);
  num("lines_size", p.lines_size);
  num("lines_distortion", p.lines_distortion);
  num("use_reveal_mask", p.use_reveal_mask);
  integer("block_px", p.block_px);

  num("head_offset_x", p.head_offset_x);
  num("head_offset_y", p.head_offset_y);
  num("head_offset_z", p.head_offset_z);
  num("face_width_m", p.face_width_m);

  num("scanline", p.scanline);
  num("chroma", p.chroma);
  num("noise", p.noise);
  num("vignette", p.vignette);
  num("tear", p.tear);
  boolean("hud", p.hud, false);

  os << nl << "}";
  if (!pretty) os << "";
  return os.str();
}

bool validateParams(const Params& p, std::string* error) {
  auto bad = [&](const char* msg) {
    if (error) *error = msg;
    return false;
  };
  if (p.e0_max_particles < 0 || p.e1_max_particles < 0) return bad("粒子数量上限不能为负");
  if (p.e0_emitter_duration <= 0.f) return bad("e0_emitter_duration 必须 > 0");
  if (p.e0_life_min <= 0.f || p.e0_life_max < p.e0_life_min) return bad("发射器 0 寿命范围非法");
  if (p.e0_size_min < 0.f || p.e0_size_max < p.e0_size_min) return bad("发射器 0 尺寸范围非法");
  if (p.e0_box_x <= 0.f || p.e0_box_y <= 0.f || p.e0_box_z <= 0.f) return bad("发射器 0 出生盒必须 > 0");
  if (p.e0_subuv < 1) return bad("e0_subuv 必须 >= 1");
  if (p.e0_frame_max < 0) return bad("e0_frame_max 不能为负");
  if (p.e0_no_alpha_on_texture < 0.f || p.e0_no_alpha_on_texture >= 1.f) {
    return bad("e0_no_alpha_on_texture 必须落在 [0, 1)");
  }
  if (p.e0_alpha_exponent <= 0.f) return bad("e0_alpha_exponent 必须 > 0");
  if (p.e1_birth_rate < 0.f) return bad("e1_birth_rate 不能为负");
  if (p.e1_life_min <= 0.f || p.e1_life_max < p.e1_life_min) return bad("发射器 1 寿命范围非法");
  if (p.e1_size_min_x < 0.f || p.e1_size_max_x < p.e1_size_min_x) return bad("发射器 1 X 尺寸范围非法");
  if (p.e1_size_min_y < 0.f || p.e1_size_max_y < p.e1_size_min_y) return bad("发射器 1 Y 尺寸范围非法");
  if (p.e1_box_x <= 0.f || p.e1_box_y <= 0.f || p.e1_box_z <= 0.f) return bad("发射器 1 出生盒必须 > 0");
  if (p.distortion_size <= 0.f) return bad("distortion_size 必须 > 0");
  if (p.distortion_multiplier < 0.f) return bad("distortion_multiplier 不能为负");
  if (p.sampled_distort_size_x < 0.f || p.sampled_distort_size_y < 0.f) {
    return bad("sampled_distort_size 不能为负");
  }
  if (p.use_reveal_mask < 0.f || p.use_reveal_mask > 1.f) return bad("use_reveal_mask 必须落在 [0, 1]");
  if (p.lines_distortion < 0.f || p.lines_size < 0.f) return bad("lines 参数不能为负");
  if (p.block_px < 0) return bad("block_px 不能为负");
  if (p.face_width_m <= 0.f) return bad("face_width_m 必须 > 0");
  if (p.tint_strength < 0.f || p.tint_strength > 1.f) return bad("tint_strength 必须落在 [0, 1]");
  if (p.scanline < 0.f || p.noise < 0.f || p.vignette < 0.f || p.tear < 0.f || p.chroma < 0.f) {
    return bad("监控后期参数不能为负");
  }
  return true;
}

bool operator==(const Params& a, const Params& b) {
  auto eqCurve = [](const Curve& x, const Curve& y) {
    if (x.size() != y.size()) return false;
    for (size_t i = 0; i < x.size(); ++i) {
      if (x[i].t != y[i].t || x[i].v != y[i].v) return false;
    }
    return true;
  };
  return a.tint_color == b.tint_color && a.tint_strength == b.tint_strength &&
         a.e0_enabled == b.e0_enabled && a.e0_max_particles == b.e0_max_particles &&
         a.e0_emitter_duration == b.e0_emitter_duration && eqCurve(a.e0_birth_curve, b.e0_birth_curve) &&
         a.e0_life_min == b.e0_life_min && a.e0_life_max == b.e0_life_max &&
         a.e0_size_min == b.e0_size_min && a.e0_size_max == b.e0_size_max &&
         a.e0_size_scale == b.e0_size_scale && a.e0_box_x == b.e0_box_x && a.e0_box_y == b.e0_box_y &&
         a.e0_box_z == b.e0_box_z && a.e0_subuv == b.e0_subuv && a.e0_frame_max == b.e0_frame_max &&
         a.e0_max_alpha == b.e0_max_alpha && a.e0_no_alpha_on_texture == b.e0_no_alpha_on_texture &&
         a.e0_alpha_exponent == b.e0_alpha_exponent && a.e1_enabled == b.e1_enabled &&
         a.e1_max_particles == b.e1_max_particles && a.e1_birth_rate == b.e1_birth_rate &&
         a.e1_emitter_duration == b.e1_emitter_duration && a.e1_life_min == b.e1_life_min &&
         a.e1_life_max == b.e1_life_max && a.e1_size_min_x == b.e1_size_min_x &&
         a.e1_size_max_x == b.e1_size_max_x && a.e1_size_min_y == b.e1_size_min_y &&
         a.e1_size_max_y == b.e1_size_max_y && a.e1_size_scale == b.e1_size_scale &&
         a.e1_box_x == b.e1_box_x && a.e1_box_y == b.e1_box_y && a.e1_box_z == b.e1_box_z &&
         eqCurve(a.e1_alpha_curve, b.e1_alpha_curve) &&
         a.distortion_multiplier == b.distortion_multiplier && a.distortion_size == b.distortion_size &&
         a.sampled_distort_size_x == b.sampled_distort_size_x &&
         a.sampled_distort_size_y == b.sampled_distort_size_y && a.lines_size == b.lines_size &&
         a.lines_distortion == b.lines_distortion && a.use_reveal_mask == b.use_reveal_mask &&
         a.block_px == b.block_px && a.head_offset_x == b.head_offset_x &&
         a.head_offset_y == b.head_offset_y && a.head_offset_z == b.head_offset_z &&
         a.face_width_m == b.face_width_m && a.scanline == b.scanline && a.chroma == b.chroma &&
         a.noise == b.noise && a.vignette == b.vignette && a.tear == b.tear && a.hud == b.hud;
}

void parseHexColor(const std::string& hex, float& r, float& g, float& b) {
  std::string h = hex;
  if (!h.empty() && h[0] == '#') h.erase(h.begin());
  bool ok = h.size() == 6;
  if (ok) {
    for (char c : h) {
      const bool digit = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
      if (!digit) {
        ok = false;
        break;
      }
    }
  }
  if (!ok) h = "C9973A";
  auto comp = [&](int idx) {
    const std::string byte = h.substr(static_cast<size_t>(idx) * 2, 2);
    return static_cast<float>(std::strtol(byte.c_str(), nullptr, 16));
  };
  r = comp(0);
  g = comp(1);
  b = comp(2);
}

}  // namespace camera_mask
