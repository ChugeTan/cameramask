// JNI 桥：把共享宿主流水线（host/）与 YUV 转换暴露给 Kotlin。
//
// 帧处理链路（与 Windows 宿主同一份检测 / 关联 / 粒子 / 合成实现）：
//   YUV_420_888 -> BGR -> YuNet 检测 -> 核心 RenderData -> CPU 参考合成 -> 监控后期 -> RGBA
#pragma once

#include <jni.h>

#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "camera_mask/render_data.h"
#include "pipeline.h"
#include "yuv_convert.h"

namespace {

struct State {
  std::mutex mu;
  std::unique_ptr<camera_mask_host::EffectPipeline> pipeline;
  std::vector<uint8_t> bgr_src;
  std::vector<uint8_t> bgr_out;
  int last_w = 0;
  int last_h = 0;
  int faces = 0;
  int e0 = 0;
  int e1 = 0;
  bool masked = false;
  std::string last_error;
};

State& state() {
  static State s;
  return s;
}

std::string jstringToStd(JNIEnv* env, jstring s) {
  if (!s) return std::string();
  const char* c = env->GetStringUTFChars(s, nullptr);
  if (!c) return std::string();
  std::string out(c);
  env->ReleaseStringUTFChars(s, c);
  return out;
}

jstring stdToJstring(JNIEnv* env, const std::string& s) {
  return env->NewStringUTF(s.c_str());
}

// 读取 byte[]（只读，不回写）。
struct ArrayBytes {
  JNIEnv* env = nullptr;
  jbyteArray arr = nullptr;
  jbyte* ptr = nullptr;
  jsize len = 0;
  bool ok = false;

  ArrayBytes(JNIEnv* e, jbyteArray a) : env(e), arr(a) {
    if (!a) return;
    len = env->GetArrayLength(a);
    ptr = env->GetByteArrayElements(a, nullptr);
    ok = ptr != nullptr;
  }
  ~ArrayBytes() {
    if (ptr) env->ReleaseByteArrayElements(arr, ptr, JNI_ABORT);
  }
};

std::string encodeSpec(const camera_mask_host::SliderSpec& s) {
  char buf[256];
  std::snprintf(buf, sizeof(buf), "%s|%s|%s|%.6g|%.6g|%.6g|%d", s.group ? s.group : "", s.label,
                s.field, static_cast<double>(s.lo), static_cast<double>(s.hi),
                static_cast<double>(s.res), s.is_int ? 1 : 0);
  return std::string(buf);
}

}  // namespace

extern "C" {

JNIEXPORT jstring JNICALL Java_com_cameramask_app_Native_nativeInit(
    JNIEnv* env, jclass, jbyteArray model, jstring calib_json, jbyteArray noise,
    jstring params_json, jstring presets_json) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  try {
    ArrayBytes model_bytes(env, model);
    ArrayBytes noise_bytes(env, noise);
    if (!model_bytes.ok || !noise_bytes.ok) {
      return stdToJstring(env, "模型或噪声纹理读取失败");
    }
    camera_mask_host::PipelineConfig cfg;
    cfg.model_data = model_bytes.ptr;
    cfg.model_size = static_cast<size_t>(model_bytes.len);
    cfg.noise_data = reinterpret_cast<const uint8_t*>(noise_bytes.ptr);
    cfg.noise_size = static_cast<size_t>(noise_bytes.len);
    cfg.calibration_json = jstringToStd(env, calib_json);
    cfg.params_json = jstringToStd(env, params_json);
    cfg.presets_json = jstringToStd(env, presets_json);
    cfg.intra_op_threads = 2;

    st.pipeline.reset(new camera_mask_host::EffectPipeline());
    std::string err;
    if (!st.pipeline->init(cfg, &err)) {
      st.pipeline.reset();
      st.last_error = err;
      return stdToJstring(env, err);
    }
    st.last_error.clear();
    return stdToJstring(env, "");
  } catch (const std::exception& e) {
    st.pipeline.reset();
    st.last_error = e.what();
    return stdToJstring(env, std::string("初始化异常: ") + e.what());
  }
}

JNIEXPORT jboolean JNICALL Java_com_cameramask_app_Native_ready(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return st.pipeline && st.pipeline->ready() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_com_cameramask_app_Native_reset(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (st.pipeline) st.pipeline->reset();
}

JNIEXPORT void JNICALL Java_com_cameramask_app_Native_setMaskEnabled(JNIEnv*, jclass, jboolean on) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (st.pipeline) st.pipeline->setMaskEnabled(on == JNI_TRUE);
}

JNIEXPORT jboolean JNICALL Java_com_cameramask_app_Native_maskEnabled(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return st.pipeline && st.pipeline->maskEnabled() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_com_cameramask_app_Native_setTracking(JNIEnv*, jclass, jboolean on) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (st.pipeline) st.pipeline->setTracking(on == JNI_TRUE);
}

JNIEXPORT void JNICALL Java_com_cameramask_app_Native_setSimple(JNIEnv*, jclass, jfloat strength,
                                                               jfloat coverage, jfloat block,
                                                               jfloat density, jfloat cctv) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (!st.pipeline) return;
  camera_mask_host::SimpleControls c;
  c.strength = strength;
  c.coverage = coverage;
  c.block = block;
  c.density = density;
  c.cctv = cctv;
  st.pipeline->setSimple(c);
}

JNIEXPORT jfloatArray JNICALL Java_com_cameramask_app_Native_getSimple(JNIEnv* env, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  camera_mask_host::SimpleControls c;
  if (st.pipeline) c = st.pipeline->simple();
  jfloatArray arr = env->NewFloatArray(5);
  const jfloat v[5] = {c.strength, c.coverage, c.block, c.density, c.cctv};
  env->SetFloatArrayRegion(arr, 0, 5, v);
  return arr;
}

JNIEXPORT jboolean JNICALL Java_com_cameramask_app_Native_setBaseParam(JNIEnv* env, jclass,
                                                                       jstring name, jdouble value) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (!st.pipeline) return JNI_FALSE;
  return st.pipeline->setBaseParam(jstringToStd(env, name), value) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jdouble JNICALL Java_com_cameramask_app_Native_getBaseParam(JNIEnv* env, jclass,
                                                                      jstring name) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  double v = 0.0;
  // 未知字段返回 NaN（部分参数允许负值，不能用 -1 表示未知）。
  if (!st.pipeline || !st.pipeline->getBaseParam(jstringToStd(env, name), &v)) {
    return std::numeric_limits<double>::quiet_NaN();
  }
  return v;
}

JNIEXPORT void JNICALL Java_com_cameramask_app_Native_setTintStrength(JNIEnv*, jclass, jfloat v) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (st.pipeline) st.pipeline->setTintStrength(v);
}

JNIEXPORT jfloat JNICALL Java_com_cameramask_app_Native_getTintStrength(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return st.pipeline ? st.pipeline->baseParams().tint_strength : 0.f;
}

JNIEXPORT void JNICALL Java_com_cameramask_app_Native_setTintColor(JNIEnv* env, jclass,
                                                                   jstring hex) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (st.pipeline) st.pipeline->setTintColor(jstringToStd(env, hex));
}

JNIEXPORT jstring JNICALL Java_com_cameramask_app_Native_getTintColor(JNIEnv* env, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return stdToJstring(env, st.pipeline ? st.pipeline->baseParams().tint_color : std::string());
}

JNIEXPORT void JNICALL Java_com_cameramask_app_Native_setHud(JNIEnv*, jclass, jboolean on) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (st.pipeline) st.pipeline->setHud(on == JNI_TRUE);
}

JNIEXPORT jboolean JNICALL Java_com_cameramask_app_Native_getHud(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return st.pipeline && st.pipeline->hud() ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jobjectArray JNICALL Java_com_cameramask_app_Native_presetNames(JNIEnv* env, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  std::vector<std::string> names;
  if (st.pipeline) {
    for (const auto& kv : st.pipeline->presets()) names.push_back(kv.first);
  }
  jobjectArray arr = env->NewObjectArray(static_cast<jsize>(names.size()),
                                        env->FindClass("java/lang/String"), nullptr);
  for (size_t i = 0; i < names.size(); ++i) {
    env->SetObjectArrayElement(arr, static_cast<jsize>(i), stdToJstring(env, names[i]));
  }
  return arr;
}

JNIEXPORT jstring JNICALL Java_com_cameramask_app_Native_applyPreset(JNIEnv* env, jclass,
                                                                     jstring name) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (!st.pipeline) return stdToJstring(env, "流水线未初始化");
  std::string err;
  if (!st.pipeline->applyPreset(jstringToStd(env, name), &err)) return stdToJstring(env, err);
  return stdToJstring(env, "");
}

JNIEXPORT void JNICALL Java_com_cameramask_app_Native_resetParams(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (st.pipeline) st.pipeline->resetParams();
}

JNIEXPORT jstring JNICALL Java_com_cameramask_app_Native_exportParamsJson(JNIEnv* env, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return stdToJstring(env, st.pipeline ? st.pipeline->exportParamsJson() : std::string());
}

JNIEXPORT jstring JNICALL Java_com_cameramask_app_Native_importParamsJson(JNIEnv* env, jclass,
                                                                          jstring json) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (!st.pipeline) return stdToJstring(env, "流水线未初始化");
  std::string err;
  if (!st.pipeline->importParamsJson(jstringToStd(env, json), &err)) {
    return stdToJstring(env, err);
  }
  return stdToJstring(env, "");
}

JNIEXPORT jobjectArray JNICALL Java_com_cameramask_app_Native_simpleSliderSpecs(JNIEnv* env,
                                                                               jclass) {
  const auto& specs = camera_mask_host::simpleSliderSpecs();
  jobjectArray arr = env->NewObjectArray(static_cast<jsize>(specs.size()),
                                        env->FindClass("java/lang/String"), nullptr);
  for (size_t i = 0; i < specs.size(); ++i) {
    env->SetObjectArrayElement(arr, static_cast<jsize>(i), stdToJstring(env, encodeSpec(specs[i])));
  }
  return arr;
}

JNIEXPORT jobjectArray JNICALL Java_com_cameramask_app_Native_expertSliderSpecs(JNIEnv* env,
                                                                                jclass) {
  const auto& specs = camera_mask_host::expertSliderSpecs();
  jobjectArray arr = env->NewObjectArray(static_cast<jsize>(specs.size()),
                                        env->FindClass("java/lang/String"), nullptr);
  for (size_t i = 0; i < specs.size(); ++i) {
    env->SetObjectArrayElement(arr, static_cast<jsize>(i), stdToJstring(env, encodeSpec(specs[i])));
  }
  return arr;
}

// YUV_420_888 -> 检测 + 合成 -> RGBA（写入 out_rgba，容量需 >= 旋转后宽*高*4）。
// rotation：0/90/180/270；mirror：水平镜像（前摄）。返回本帧关联到的人脸数；负数表示失败。
JNIEXPORT jint JNICALL Java_com_cameramask_app_Native_processYuv(
    JNIEnv* env, jclass, jbyteArray y, jint y_row_stride, jbyteArray u, jint u_row_stride,
    jint u_pix_stride, jbyteArray v, jint v_row_stride, jint v_pix_stride, jint width, jint height,
    jint rotation, jboolean mirror, jlong timestamp_ns, jobject out_rgba) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  if (!st.pipeline || !st.pipeline->ready()) return -1;
  if (width <= 0 || height <= 0) return -1;

  ArrayBytes yb(env, y);
  ArrayBytes ub(env, u);
  ArrayBytes vb(env, v);
  if (!yb.ok || !ub.ok || !vb.ok) return -1;

  const bool swap = (rotation % 180) != 0;
  const int dw = swap ? height : width;
  const int dh = swap ? width : height;
  uint8_t* dst = static_cast<uint8_t*>(env->GetDirectBufferAddress(out_rgba));
  const jlong cap = env->GetDirectBufferCapacity(out_rgba);
  if (!dst || cap < static_cast<jlong>(dw) * dh * 4) return -1;

  st.bgr_src.resize(static_cast<size_t>(dw) * static_cast<size_t>(dh) * 3u);
  int ow = 0;
  int oh = 0;
  camera_mask_android::yuv420ToBgr(
      reinterpret_cast<const uint8_t*>(yb.ptr), y_row_stride,
      reinterpret_cast<const uint8_t*>(ub.ptr), u_row_stride, u_pix_stride,
      reinterpret_cast<const uint8_t*>(vb.ptr), v_row_stride, v_pix_stride, width, height, rotation,
      mirror == JNI_TRUE, st.bgr_src.data(), dw * 3, &ow, &oh);
  if (ow != dw || oh != dh) return -1;

  const double ts = static_cast<double>(timestamp_ns) * 1e-9;
  const camera_mask_host::FrameResult fr =
      st.pipeline->process(st.bgr_src.data(), dw, dh, dw * 3, ts);

  st.bgr_out.resize(st.bgr_src.size());
  if (fr.masked) {
    st.pipeline->renderCpu(st.bgr_src.data(), dw, dh, dw * 3, st.bgr_out.data(), dw * 3, fr.render,
                           nullptr);
  } else {
    st.bgr_out = st.bgr_src;
  }
  st.pipeline->applyPostFx(st.bgr_out.data(), dw, dh, dw * 3, st.pipeline->time());
  camera_mask_android::bgrToRgba(st.bgr_out.data(), dw, dh, dw * 3, dst, dw * 4);

  st.last_w = dw;
  st.last_h = dh;
  st.faces = fr.face_count;
  st.e0 = fr.e0_particles;
  st.e1 = fr.e1_particles;
  st.masked = fr.masked;
  return fr.face_count;
}

// RGBA（direct ByteBuffer）-> I420（byte[]，容量需 >= w*h*3/2）。返回 0 成功。
JNIEXPORT jint JNICALL Java_com_cameramask_app_Native_rgbaToI420(JNIEnv* env, jclass,
                                                                 jobject rgba, jint width,
                                                                 jint height,
                                                                 jbyteArray out_i420) {
  if (width <= 0 || height <= 0 || !out_i420) return -1;
  const uint8_t* src = static_cast<const uint8_t*>(env->GetDirectBufferAddress(rgba));
  const jlong need = static_cast<jlong>(width) * height * 3 / 2;
  if (!src || env->GetArrayLength(out_i420) < need) return -1;
  jbyte* dst = env->GetByteArrayElements(out_i420, nullptr);
  if (!dst) return -1;
  camera_mask_android::rgbaToI420(src, width, height, width * 4,
                                  reinterpret_cast<uint8_t*>(dst));
  env->ReleaseByteArrayElements(out_i420, dst, 0);
  return 0;
}

JNIEXPORT jint JNICALL Java_com_cameramask_app_Native_faceCount(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return st.faces;
}

JNIEXPORT jint JNICALL Java_com_cameramask_app_Native_e0Count(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return st.e0;
}

JNIEXPORT jint JNICALL Java_com_cameramask_app_Native_e1Count(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return st.e1;
}

JNIEXPORT jboolean JNICALL Java_com_cameramask_app_Native_lastMasked(JNIEnv*, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return st.masked ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_com_cameramask_app_Native_lastError(JNIEnv* env, jclass) {
  State& st = state();
  std::lock_guard<std::mutex> lock(st.mu);
  return stdToJstring(env, st.last_error);
}

}  // extern "C"
