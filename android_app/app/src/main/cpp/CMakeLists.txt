# Android 原生库：共享核心（core/）+ 共享宿主（host/）+ YUV 转换 + JNI 桥。
cmake_minimum_required(VERSION 3.20)
project(cameramask_android LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 核心以 OBJECT 库形式编译，链接进共享库需要位置无关代码。
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(WORKSPACE_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../../..)
set(CORE_DIR ${WORKSPACE_ROOT}/core)
set(HOST_DIR ${WORKSPACE_ROOT}/host)
set(ORT_DIR ${WORKSPACE_ROOT}/android_app/third_party/onnxruntime)

if(NOT EXISTS ${ORT_DIR}/lib/${ANDROID_ABI}/libonnxruntime.so)
  message(FATAL_ERROR "缺少 ONNX Runtime Android 库：${ORT_DIR}/lib/${ANDROID_ABI}")
endif()

# 共享核心（不构建其单元测试与回归工具）。
set(CAMERA_MASK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CAMERA_MASK_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory(${CORE_DIR} ${CMAKE_CURRENT_BINARY_DIR}/core)

# ONNX Runtime（Android AAR 中的预编译库 + 头文件）。
# 用 -L / -l 链接而不是 IMPORTED 目标：这样预编译库不会被复制进 CMake 输出目录，
# 打包由 Gradle 的 jniLibs 目录负责（避免在 OneDrive 路径下出现硬链接/重解析点导致快照失败）。
set(ORT_LIB_DIR ${ORT_DIR}/lib/${ANDROID_ABI})

add_library(cameramask SHARED
  jni_bridge.cpp
  yuv_convert.cpp
  ${HOST_DIR}/face_detector.cpp
  ${HOST_DIR}/face_tracker.cpp
  ${HOST_DIR}/onnx_yunet_detector.cpp
  ${HOST_DIR}/noise_io.cpp
  ${HOST_DIR}/param_access.cpp
  ${HOST_DIR}/pipeline.cpp
)
target_include_directories(cameramask PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${HOST_DIR}
  ${ORT_DIR}/include)
target_link_options(cameramask PRIVATE "-L${ORT_LIB_DIR}")
target_link_libraries(cameramask PRIVATE camera_mask_core onnxruntime android log)
