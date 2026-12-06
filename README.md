# CameraMask — 赛博朋克风格实时人脸遮蔽工具

受《赛博朋克 2077》新闻打码 / Braindance 头部遮蔽效果启发，独立实现的实时人脸遮蔽（打码）工具。检测到的人脸区域会被替换为动态立体粒子遮蔽效果，并叠加监控风格后期（扫描线、色度分离、数字噪声、暗角等）。

> 本项目为独立实现，与 CD PROJEKT RED 无任何关联。

## 功能

- **两种工作模式**
  - **视频模式**：导入本地视频，对画面中所有人脸实时打码，导出 MP4；
  - **摄像头模式**：调用摄像头实时打码预览，显式点击开始后才录像。
- **跨平台**：Windows 11+（x64）与 Android 8.0+（arm64-v8a / x86_64），两端共享同一套 C++ 核心与效果实现，视觉输出一致。
- **两级参数面板**：简单模式 6 个直观滑块（强度 / 覆盖 / 颗粒 / 密度 / 色调 / 监控感）；专业模式 43 个可调参数（发射器、材质、挂载、后期），并附带预设系统。
- **可选 GPU 路径**：Windows 端提供 D3D11 渲染路径（`--gpu`），与 CPU 参考实现数值一致。

## 下载

见 [Releases](../../releases)：

| 文件 | 说明 |
|---|---|
| `CameraMask-Setup-1.0.0-x64.exe` | Windows 安装包（Inno Setup，Windows 11+） |
| `CameraMask-Android-1.0.0-universal.apk` | Android 安装包（minSdk 26，arm64-v8a + x86_64） |

## 从源码构建

### 依赖

- ONNX Runtime（本仓库已随源码附带对应平台的预编译库，见 `*/third_party/onnxruntime/`）
- YuNet 人脸检测模型（已附带，许可证见 `android_app/app/src/main/assets/LICENSE_yunet.txt`）

### Windows

工具链：Visual Studio 2022（MSVC v143，Desktop C++）、CMake 3.24+。

```powershell
cmake -S windows_app -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

命令行用法：

```text
CameraMask.exe [输入视频] [--gpu] [--export]
```

### Android

工具链：JDK 21、Android SDK（compileSdk 37）、NDK、CMake 4.1.2、Gradle 9.9.3。

```powershell
cd android_app
gradle :app:assembleRelease
```

默认输出为 debug 签名；如需正式签名，放置 `android_app/keystore/cameramask-release.jks` 后重新构建（密钥不入库）。

## 项目结构

```text
core/             跨平台效果核心（C++17，无平台 API）
host/             共享宿主库（YuNet 检测、参数映射、效果流水线）
spec/             视觉规格与默认参数（冻结规格 v1）
windows_app/      Windows 应用（Win32 + D3D11，含安装器脚本）
android_app/      Android 应用（Kotlin + CameraX + MediaCodec + GLES）
windows_viewer/   早期 Python 原型查看器（分析参考用）
```

## 隐私说明

- 全部处理在本地完成，不联网、不上传任何数据；
- 不保存人脸特征（embedding）、不记录原始帧；
- **遮蔽 ≠ 匿名化**：粒子遮蔽为视觉效果，不保证无法还原，请勿用于对抗性匿名场景。

## 第三方组件

| 组件 | 许可证 |
|---|---|
| [ONNX Runtime](https://github.com/microsoft/onnxruntime) | MIT |
| [YuNet / libfacedetection](https://github.com/ShiqiYu/libfacedetection) | MIT |
| [MediaPipe Face Landmarker](https://developers.google.com/mediapipe)（仅 windows_viewer 原型使用） | Apache-2.0 |
| [Inno Setup](https://jrsoftware.org/isinfo.php)（仅安装器脚本） | Inno Setup License |

本项目自身以 MIT 许可证发布，见 [LICENSE](LICENSE)。
