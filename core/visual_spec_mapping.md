# 共享 C++ 核心：视觉规格映射（阶段 7）

- 依据：`spec/visual_spec_v1.md`（已冻结）、`spec/default_params.json`、`spec/presets.json`
- 参考实现：`windows_viewer/`（Python + OpenCV + MediaPipe）
- 核心目录：`core/`（C++17，无第三方依赖）
- 结论：核心只实现规格，不改变任何视觉参数；默认参数与冻结文件逐字段一致。

## 1. 规格章节 → 核心实现

| 规格章节 | 核心实现 | 说明 |
| --- | --- | --- |
| §2 块形状与网格 | `particles.h/.cpp`、`noise.h/.cpp`、`compositor.cpp` | 屏幕对齐公告板四边形；alpha 由 `fx_digital_noise_01_d` 的 13×13 subUV 单元决定；CPU 粒子 |
| §3 密度与尺寸 | `params.h`、`particles.cpp` | 两个发射器的数量上限、尺寸、尺寸系数、出生盒；像素/米 = 脸宽像素 / `face_width_m`；只遮头部（出生盒 + `head_offset_y = 0.02` m） |
| §4 厚度与侧面 | 不实现 | 规格为 2D 屏幕空间，无厚度与自遮挡 |
| §5 颜色与亮度 | `compositor.cpp`、`render_data.h` | `tint_strength` 默认 0；块颜色 = 色调 × `tint_strength`；e0 alpha 阈值 / 指数 / `maxAlpha`；e1 色调覆盖仅在 `tint_strength > 0` 时启用（× 噪声掩码 × 0.85） |
| §6 动态频率与幅度 | `particles.cpp`、`mount.cpp`、`effect.cpp` | 每帧更新；e0 寿命 0.15–0.30 s + 出生率曲线 + 固定纹理帧（0–15 随机）；e1 寿命 1.0–1.5 s + 恒定 150/s + alpha 曲线；粒子随 yaw/pitch/roll 旋转并带轻微透视 |
| §7 区域遮罩 | 不实现 | 无逐区域遮罩 |
| §8 失真与故障 | `compositor.cpp`、`render_data.h` | `DistortionMultiplier 0.2`、`DistortionSize 4`、`SampledDistortSize 0.1`、`UseRevealMask 1`、`LinesDistortion 0`（实现保留）、`block_px 0`；位移公式按参数语义推断 |
| §9 监控后期 | `postfx.h/.cpp` | `scanline`/`chroma`/`noise`/`vignette`/`tear` 默认 0；HUD 文字与图形由平台层绘制（核心不含字体渲染） |
| §10 多人表现 | `tracker.h/.cpp`、`effect.cpp` | 每条轨迹一套发射器，参数与单人一致；仅位置/尺度关联，不做身份识别 |
| §11 隐私模式 | `privacy.h`、`effect.cpp` | 不保存 embedding、不记录原始帧（访问器恒为 false）；录像必须显式开启；遮蔽只作用于头部 |
| §12 已知限制 | 见本文第 6、9 节 | 着色器算法为推断、无法逐帧一致等限制沿用规格原文 |

## 2. 参数映射

- `camera_mask::Params` 字段与 `spec/default_params.json` 的 `params` 段**同名一一对应**。
- `defaultParams()` 与冻结文件逐字段一致（单元测试 `params_spec_files` 校验）。
- `parseParamsJson()` 兼容两种格式：顶层带 `params` 包装（规格文件）与扁平对象（查看器导出）。
- `serializeParamsJson()` 输出可被 `windows_viewer/params.py::EffectParams.from_json` 直接读取（回归检查 `参数文件跨实现兼容` 校验）。
- `parsePresetsJson()` 读取 `spec/presets.json`，预设顺序与文件一致。
- `validateParams()` 只拒绝会导致实现失效的取值，不修改任何默认值。

## 3. 核心 API

输入（平台层提供）：

- `FramePacket`：`timestamp_s`、`width`、`height`、`CameraIntrinsics`（可选）、`faces`（`FaceDetection` 数组）。
- `FaceDetection`：`found`、`cx/cy`、`width_px/height_px`、`yaw/pitch/roll`、`score`、可选归一化关键点、可选 4×4 面部变换矩阵。
- 辅助：`detectionFromLandmarks()`、`detectionFromMatrix()`、`eulerFromMatrix()`（与 `tracker.py` 几何定义一致）。

输出：

- `RenderData`：`quads`（`BillboardQuad`：发射器、轨迹 ID、屏幕矩形、subUV 帧、alpha、seed）、`region`、失真参数、e0 alpha 参数、色调、`quality`、`degrade`。
- 不输出法线、高度、深度（规格为 2D 屏幕空间效果）。

流程：

```text
updateFaces(frame)      // 关联 + One Euro 滤波 -> FaceState[]
step(dt)                // 推进粒子模拟
buildRenderData(...)    // 挂载投影 + 公告板矩形
  -> 平台层 GPU 绘制（GLES / D3D11）
  -> 或 renderCpu(...)  // 离线回归与单元测试
```

其它：

- `QualityController`：`allow_degrade` 默认 false，恒返回 `Full`、`particleScale = 1`；只有平台层显式允许时才降低粒子密度与出生率。
- `PrivacyGuard`：遮蔽开关、显式录像开关；`embeddingsStored()` / `rawFramesLogged()` / `framesUploaded()` 恒为 false。
- 降级标记：`FaceLost`、`TrackingUnstable`、`LowConfidence`、`QualityReduced`、`SourceUnavailable`。
- 默认关闭、开启会改变观感的可选开关（需用户确认后才可启用）：`coast_ms`（轨迹丢失后继续遮蔽）、`conservative_when_unstable`（轨迹不稳定时放大出生盒）。

平台无关性：效果流水线不含任何平台 API。唯一例外是 `src/file_io.cpp` 在 Windows 下用 `_wfopen` 处理非 ASCII 路径，属工具层辅助，不进入效果流水线。

## 4. 与计划阶段 7 模块清单的对应

| 计划模块 | 状态 | 说明 |
| --- | --- | --- |
| FramePacket | 已实现 | `face_state.h` |
| FaceState | 已实现 | 含 `OneEuroFilter` / `FaceStateFilter` |
| 规范网格 | 不适用 | 冻结规格为公告板粒子，无规范网格 |
| 面内分块 | 不适用 | 无 UV 分块 |
| 块到运行时网格映射 | 不适用 | 无运行时网格 |
| 法线估计 | 不适用 | 2D 屏幕空间，无法线 |
| 动态高度和颜色 | 改为粒子动态 | 寿命、出生率、alpha 曲线、色调插值 |
| 时序滤波 | 已实现 | `one_euro.h` |
| 多人关联 | 已实现 | `tracker.h/.cpp` |
| 质量控制 | 已实现 | `quality.h/.cpp` |
| 渲染数据输出 | 已实现 | `render_data.h` |
| 隐私和降级状态 | 已实现 | `privacy.h`、`quality.h` |

## 5. 验证结果

| 项目 | 结果 |
| --- | --- |
| 单元测试 | 21 个测试、387 项检查，全部通过 |
| 离线视频回归 | 27 项检查，全部通过（`core/regression/report.md`） |
| 合成姿态覆盖测试 | 通过（正面 / 30° / 60° / 抬头 / 低头 / 歪头 / 近 / 远） |

回归关键数据（合成 640×360、90 帧、30 fps，冻结默认参数）：

- 核心内部关联 + 滤波与 `tracker.py` 的逐帧状态最大偏差：像素 0.000111、角度 1.6e-08。
- 出生阶段（寿命下限之前）粒子数逐帧一致；稳态均值偏差 e0 7.0%、e1 0.9%，未超上限。
- 遮蔽范围：稳态帧 IoU 最小 0.833，中心偏差最大 0.022 脸宽，稳态帧遮蔽包围盒全部覆盖面部中心。
- 遮蔽面积均值偏差 5.4%；遮蔽区像素变化量均值偏差 5.2%；压暗像素占比均值偏差 0.008。
- 遮蔽区外像素零改动；核心两次运行输出字节一致。
- 监控后期确定性部分（扫描线 / 色差 / 暗角）最大像素差 1。

深度测试：冻结规格为 2D 屏幕空间效果，没有厚度与自遮挡，因此不存在深度测试；由单元测试 `synthetic_pose_coverage`（合成姿态覆盖 + 只遮头部约束）替代。

## 6. 与参考实现的已知差异（不改变冻结观感）

1. 随机序列：核心使用 PCG32，参考实现使用 numpy PCG64，粒子位置与寿命不同，逐帧图案不同；发射时序与分布一致。
2. 数值精度：核心参数与粒子为 float32，参考实现为 float64。
3. 取整：屏幕矩形与色差偏移统一使用五取偶（与 Python `round` 一致）。
4. 噪声采样：subUV 单元与平铺噪声场用最近邻 / 面积平均实现，对应 `cv2.INTER_NEAREST` / `INTER_AREA`；位移重采样为双线性 + `BORDER_REFLECT`。
5. 监控后期：撕裂与噪点使用各自随机序列，不做像素级对比；确定性部分像素级一致。
6. HUD 文字与图形未在核心实现。

## 7. 构建与运行

```powershell
$src = "core"
$bld = Join-Path $env:TEMP "cm_core_build"
python -m cmake -S $src -B $bld -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_CXX_COMPILER="$src\tools\zig-cxx.cmd"
python -m cmake --build $bld

& "$bld\camera_mask_tests.exe" --spec "spec\default_params.json" --presets "spec\presets.json"
python "core\regression\run_regression.py" --build-dir $bld
```

- 本机无 MSVC，使用 pip 安装的 `ziglang`（clang 22）充当编译器，CMake + Ninja 由 pip 安装。
- 回归数据写在 `%TEMP%\cm_regress_data`，报告与并排对比图写在 `core/regression/`。

## 8. 未完成与限制

1. GPU 渲染路径未实现：`RenderData` 已就绪，待平台层（GLES / D3D11）接入。
2. `CMakeLists.txt` 仅在本机 zig clang + Ninja 下验证；MSVC 与 Android NDK 工具链未验证。
3. 真实视频回归：`run_regression.py` 支持 `--video`，但提供的两段实机录像中 MediaPipe 未检出人脸（面部已被游戏内遮蔽覆盖），因此回归基线使用合成序列；需要未遮蔽的人脸视频或摄像头素材。
4. 多人同屏仅在单元测试中验证（关联稳定性、尺度门限、轨迹上限），未做实机多人画面回归。
5. 弱光、逆光、60° 以上侧脸未验证（沿用规格第 12 节限制）。
6. 多人、弱光等未验证项不影响已冻结的单人正常光照观感。
