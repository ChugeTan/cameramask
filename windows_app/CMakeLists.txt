cmake_minimum_required(VERSION 3.20)
project(camera_mask_windows LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# 源文件为 UTF-8（无 BOM）且含中文注释与字符串，MSVC 必须显式声明 /utf-8。
if(MSVC)
  add_compile_options(/utf-8 /W3 /EHsc)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

# 共享核心（不构建其单元测试与回归工具）。
set(CAMERA_MASK_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(CAMERA_MASK_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../core ${CMAKE_CURRENT_BINARY_DIR}/core)

# ONNX Runtime（由 tools/fetch_deps.ps1 下载）。
set(ORT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime)
if(NOT EXISTS ${ORT_DIR}/include/onnxruntime_cxx_api.h)
  message(FATAL_ERROR "缺少 ONNX Runtime，请先运行 tools/fetch_deps.ps1")
endif()

add_library(onnxruntime_import INTERFACE)
target_include_directories(onnxruntime_import INTERFACE ${ORT_DIR}/include)
target_link_libraries(onnxruntime_import INTERFACE ${ORT_DIR}/lib/onnxruntime.lib)

# 共享宿主库（Windows 与 Android 共用）：检测器、噪声读取、参数映射与效果流水线。
set(HOST_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../host)

add_library(camera_mask_win STATIC
  src/wic_image.cpp
  ${HOST_DIR}/face_detector.cpp
  ${HOST_DIR}/face_tracker.cpp
  ${HOST_DIR}/onnx_yunet_detector.cpp
  ${HOST_DIR}/noise_io.cpp
  ${HOST_DIR}/param_access.cpp
  ${HOST_DIR}/pipeline.cpp
  src/camera_mf.cpp
  src/renderer_d3d11.cpp
  src/recorder_mf.cpp
  src/param_panel.cpp
  src/gpu_mask.cpp
  src/app.cpp
)
target_include_directories(camera_mask_win PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${HOST_DIR})
target_link_libraries(camera_mask_win PUBLIC
  camera_mask_core
  onnxruntime_import
  windowscodecs
  ole32
  comctl32
  comdlg32
  d3d11
  dxgi
  d3dcompiler
  mf
  mfplat
  mfreadwrite
  mfuuid
)

add_executable(yunet_probe src/tools/yunet_probe.cpp)
target_link_libraries(yunet_probe PRIVATE camera_mask_win)

add_executable(camera_mask_win_app src/main.cpp)
set_target_properties(camera_mask_win_app PROPERTIES
  OUTPUT_NAME camera_mask_win
  WIN32_EXECUTABLE TRUE)
target_link_libraries(camera_mask_win_app PRIVATE camera_mask_win shell32)
# 入口是 wWinMain，显式指定 CRT 启动入口，避免依赖 UNICODE 宏是否默认开启。
target_link_options(camera_mask_win_app PRIVATE /ENTRY:wWinMainCRTStartup)

# 运行时资源：ONNX Runtime DLL、模型、噪声纹理（以及存在时的标定文件）。
set(APP_MODELS ${CMAKE_CURRENT_SOURCE_DIR}/models)
set(APP_ASSETS ${CMAKE_CURRENT_SOURCE_DIR}/assets)

# 标定文件在配置阶段复制一次：重新标定后无需强制重链即可生效。
if(EXISTS ${APP_MODELS}/yunet_calibration.json)
  file(COPY ${APP_MODELS}/yunet_calibration.json DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
endif()

# 规格参数与预设（供参数面板的导入导出与预设下拉使用）。
set(SPEC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../spec)
foreach(spec_file default_params.json presets.json)
  if(EXISTS ${SPEC_DIR}/${spec_file})
    file(COPY ${SPEC_DIR}/${spec_file} DESTINATION ${CMAKE_CURRENT_BINARY_DIR})
  endif()
endforeach()
foreach(tgt yunet_probe camera_mask_win_app)
  add_custom_command(TARGET ${tgt} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${ORT_DIR}/lib/onnxruntime.dll $<TARGET_FILE_DIR:${tgt}>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${ORT_DIR}/lib/onnxruntime_providers_shared.dll $<TARGET_FILE_DIR:${tgt}>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${APP_MODELS}/face_detection_yunet_2026may.onnx $<TARGET_FILE_DIR:${tgt}>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${APP_ASSETS}/fx_digital_noise_01_d.gray $<TARGET_FILE_DIR:${tgt}>
    COMMENT "复制运行时资源")
  if(EXISTS ${APP_MODELS}/yunet_calibration.json)
    add_custom_command(TARGET ${tgt} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              ${APP_MODELS}/yunet_calibration.json $<TARGET_FILE_DIR:${tgt}>)
  endif()
endforeach()
