# 阶段 9（Windows 11 适配）状态

- 日期：2026-12-06
- 工具链：Visual Studio Build Tools 2022（MSVC 14.44）+ Windows SDK 10.0.26100 + Ninja/CMake（pip）
- 共享核心：`core/`（阶段 7 定稿，MSVC 与 zig 双工具链下 21 个测试 / 387 项检查全通过）

## 0. 两种使用模式

| 模式 | 入口 | 行为 |
| --- | --- | --- |
| ① 导入视频并打码导出 | 菜单"文件 → 导入视频并导出打码视频…"（快捷键 I），或 `--file <视频> --export <输出.mp4>` | 逐帧检测视频中出现的所有人脸并打码，按源帧率写出 MP4；不按实时播放速度，播到结尾自动完成，标题栏显示进度 |
| ② 摄像头实时打码 + 录像 | 菜单"文件 → 打开摄像头（实时预览 / 录像）"（快捷键 C），或 `--device N` | 实时预览 + 实时打码；按 R 开始/停止录像，录像与预览使用同一份合成结果 |

两条模式共用同一套检测（YuNet）、核心与合成链路，遮蔽只作用于头部。
录像与导出都必须由用户显式开始（菜单 / 快捷键 / 命令行参数）。

## 1. 计划项对照

| 计划项 | 状态 | 实现 |
| --- | --- | --- |
| Media Foundation 摄像头 | 已实现并验证 | `src/camera_mf.*`（设备枚举、源读取器、统一输出 RGB32） |
| D3D11 渲染 | 已实现并验证 | `src/renderer_d3d11.*`（呈现）；`src/gpu_mask.*`（GPU 遮蔽渲染） |
| 摄像头格式转换 | 已实现 | 源读取器统一输出 RGB32（内存中 BGRA），再转 BGR 供检测与合成 |
| Face Landmarker CPU 或 ONNX Runtime | 已实现 | `src/onnx_yunet_detector.*`：YuNet + ONNX Runtime 1.32.0（CPU） |
| 设备热插拔 | 已实现；故障注入部分验证 | 每秒重新枚举设备；读取失败或设备数变化时重开采集 |
| 相机占用和权限 | 已实现；未复现占用场景 | 打开失败时返回明确错误并重试（本机摄像头允许多个读取器） |
| 休眠恢复 | 已实现；未做实机验证 | `WM_POWERBROADCAST` → 重新打开采集 |
| 图形设备恢复 | 已实现；故障注入验证通过 | `Present` 返回设备丢失 → 重建 D3D11 设备与交换链 |
| 本地录像 | 已实现并验证 | `src/recorder_mf.*`：MF Sink Writer，H.264 MP4，仅用户显式开始 |
| 参数面板（两级） | 已实现并自检通过 | `src/param_panel.*`：一级 6 个滑块 + 预设 + 开关；二级 37 个滑块 + 导入导出 |
| 跨端视觉一致性 | 部分完成 | 核心与参考实现已在阶段 7 回归；检测口径经标定；GPU 与 CPU 合成一致性已量化 |

## 2. 验证记录

| 场景 | 结果 |
| --- | --- |
| 视频文件 1920×1080 | 60 帧 / 6.1 s（≈9.8 fps） |
| 视频文件 640×480 | 90 帧 / 2.1 s（≈43 fps） |
| 本机摄像头 1280×720 | 60 帧 / 4.1 s（≈14.6 fps），退出码 0，无错误 |
| 录像 | 640×480、30 fps、89 帧，MP4 可正常解码 |
| 模式①导出 | 300 帧、640×480@30fps；与源视频方向一致；抽查帧确认人脸已打码且只遮头部 |
| 录像方向修复 | MF 的 RGB32 输入默认按自下而上解释，导致导出画面上下颠倒；显式声明正跨度后与源帧一致（平均差 1.42，翻转后 38.85） |
| 截图 | 遮蔽只覆盖头部；多人脸各自独立遮蔽 |
| 噪声纹理 | 使用参考实现解码出的原始灰度（`.gray`），避免 OpenCV `IMREAD_GRAYSCALE` 与常规灰度转换不一致导致的像素差 |
| 参数面板自检 | 10 项全通过（滑块数量、倍率映射、基准写入、预设、重置、导入导出往返） |
| GPU/CPU 一致性自检 | 30 帧、0 回退、平均像素差 0.036、差异 >8 占 0.138%、>64 占 0.012%、最大差 249（高对比边缘的重采样坐标精度差异） |
| 故障注入：采集丢失 | 通过（120 帧、采集重开 1 次、无残留错误） |
| 故障注入：图形设备丢失 | 通过（120 帧、图形设备重建 1 次、无残留错误） |
| 故障注入：摄像头被占用 | 未复现（本机摄像头允许第二个进程同时读取，两个实例都正常退出） |

说明：以上帧率为主线程串行流水线（检测 + 合成 + 呈现）的实测值，尚未做多线程优化。

## 3. 检测口径标定（YuNet → MediaPipe）

- 数据：COCO 2017 val（CC BY 4.0，仅用于推导常数）599 张，配对样本 163 个
- 报告：`models/yunet_calibration_report.md`；常数：`models/yunet_calibration.json`

| 量 | 平均绝对残差 | 最大绝对残差 |
| --- | --- | --- |
| 脸宽 | 4.9 px（5.8%） | 12.8 px（19.9%） |
| 脸高 | 5.7 px | 16.0 px |
| 中心 X | 8.1 px | 158 px（含未剔除离群样本） |
| 中心 Y | 4.1 px | 41 px |
| roll | 0.108 rad（6.2°） | 0.321 rad |
| yaw | 0.109 rad（6.2°） | 0.306 rad |
| pitch | 0.143 rad（8.2°） | 0.435 rad |

相关系数（5 点特征 vs MediaPipe 姿态）：yaw 0.88、roll -0.67、pitch 0.58。

结论：尺度与中心可用；姿态来自 5 点几何估计，精度有限。若需要更高的一致性，应改用 68 点关键点 + PnP 姿态估计。

## 4. GPU 渲染路径

- 入口：`--gpu`（默认仍走已验证的 CPU 合成；GPU 不可用或参数含 `block_px` / `lines_distortion`、启用监控后期时自动回退 CPU）。
- 实现：三遍绘制——块状压暗（subUV 整数索引映射，与 CPU 参考一致）→ 位移场（RGB 覆盖 + cover 取最大值）→ 全屏重采样合成（双线性 + 边缘反射 + 色调覆盖）。
- 一致性判据：平均像素差 ≤ 1.0、差异 >8 的像素占比 ≤ 1%、差异 >64 的占比 ≤ 0.1%；最大差仅作记录。

## 5. 未实现 / 未验证

1. 物理热插拔与休眠恢复未做实机验证（仅验证了采集丢失后的自动重开）。
2. 摄像头被占用场景在本机无法复现。
3. GPU 路径未实现 `block_px` 量化、`lines_distortion` 与监控后期（自动回退 CPU）。
4. 正式的跨端参数一致性报告与 Windows 性能报告：本文为初步记录。

## 6. 运行方式

```powershell
# 构建
powershell -ExecutionPolicy Bypass -File windows_app\tools\fetch_deps.ps1
windows_app\tools\build_msvc.cmd windows_app %TEMP%\camera_mask_win_build

# 摄像头（默认设备 0）
%TEMP%\camera_mask_win_build\camera_mask_win.exe

# 视频文件 + 录像 + 自动化退出
%TEMP%\camera_mask_win_build\camera_mask_win.exe --file <视频> --frames 90 --record --out <目录>

# 模式①：导入视频并导出打码视频（播完自动退出）
%TEMP%\camera_mask_win_build\camera_mask_win.exe --file <视频> --export <输出.mp4> --quit-after-export

# GPU 路径与一致性自检
%TEMP%\camera_mask_win_build\camera_mask_win.exe --file <视频> --frames 40 --selftest-gpu

# 参数面板自检
%TEMP%\camera_mask_win_build\camera_mask_win.exe --file <视频> --frames 30 --selftest

# 故障注入
%TEMP%\camera_mask_win_build\camera_mask_win.exe --device 0 --frames 120 --inject-capture-loss 30
%TEMP%\camera_mask_win_build\camera_mask_win.exe --device 0 --frames 120 --inject-device-lost 30

# 标定（需要 COCO 图像目录）
python windows_app\tools\fetch_calib_images.py --out <目录> --count 600
python windows_app\tools\calibrate_yunet.py --probe <yunet_probe.exe> `
  --model windows_app\models\face_detection_yunet_2026may.onnx `
  --images <目录> --out windows_app\models\yunet_calibration.json `
  --report windows_app\models\yunet_calibration_report.md
```

快捷键：空格 开关遮蔽；S 截图；R 开始/停止录像；P 简单调节；E 专业参数；Q 退出。

## 7. 已知限制

1. 标定素材为 COCO，姿态与光照分布与真实摄像头有差异；真人实机标定未做。
2. YuNet 与 MediaPipe 检出率不同（本次数据：YuNet 465/599，MediaPipe 141/599），遮挡或大侧脸时可能只被其中一个检出。
3. 隐私：遮蔽只作用于头部；不保存人脸 embedding、不记录原始帧；录像必须由用户显式开始（快捷键 R 或 `--record`）。
