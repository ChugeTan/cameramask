// 头部挂载与投影：粒子位置随头部欧拉角旋转，并带轻微透视。
// 与 windows_viewer/effect.py::_rotation / _project 一致。
#pragma once

#include "camera_mask/particles.h"
#include "camera_mask/params.h"

namespace camera_mask {

struct Projected {
  float sx = 0.f;     // 屏幕 X（像素）
  float sy = 0.f;     // 屏幕 Y（像素）
  float persp = 1.f;  // 透视系数
};

// R = Rz(roll) * Rx(pitch) * Ry(yaw)，行主序 3×3。
void headRotation(float yaw, float pitch, float roll, float out[9]);

// 粒子局部坐标 + 头部偏移 -> 旋转 -> 透视投影到屏幕。
Projected projectParticle(const Particle& q, const float rot[9], const Params& p, float cx,
                          float cy, float ppm);

}  // namespace camera_mask
