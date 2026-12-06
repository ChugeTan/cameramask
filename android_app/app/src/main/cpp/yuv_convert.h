// YUV / RGB 转换（Android 宿主）。
//
// 颜色口径：BT.601 limited range（相机与解码器 YUV 的常见口径）。
// 旋转：0 / 90 / 180 / 270（顺时针），用于视频导入时按容器旋转信息摆正画面。
#pragma once

#include <cstdint>

namespace camera_mask_android {

// YUV_420_888（通用 row / pixel stride）-> BGR8。
// rotation 为 0/90/180/270；mirror 为 true 时在旋转后的画面上做水平镜像（前摄自拍视角）。
// out_w / out_h 返回旋转后的尺寸。
void yuv420ToBgr(const uint8_t* y, int y_row_stride, const uint8_t* u, int u_row_stride,
                 int u_pix_stride, const uint8_t* v, int v_row_stride, int v_pix_stride, int width,
                 int height, int rotation, bool mirror, uint8_t* dst_bgr, int dst_stride,
                 int* out_w, int* out_h);

// BGR8 -> RGBA8（alpha 固定 255）。
void bgrToRgba(const uint8_t* src, int width, int height, int src_stride, uint8_t* dst,
               int dst_stride);

// RGBA8 -> I420（平面 YUV 4:2:0，BT.601 limited），dst 需 w*h*3/2 字节。
void rgbaToI420(const uint8_t* rgba, int width, int height, int stride, uint8_t* dst_i420);

}  // namespace camera_mask_android
