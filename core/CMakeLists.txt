cmake_minimum_required(VERSION 3.20)
project(camera_mask_core LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# 源文件为 UTF-8（无 BOM）且含中文注释与字符串：
# MSVC 默认按本机代码页解析，会破坏代码结构，必须显式声明 /utf-8。
if(MSVC)
  add_compile_options(/utf-8 /W3 /EHsc)
endif()

# 核心以 OBJECT 库形式编译：不需要归档器，
# 本机用 zig 充当编译器（无 MSVC）时也能直接链接到测试与工具。
set(CAMERA_MASK_CORE_SOURCES
  src/types.cpp
  src/json.cpp
  src/file_io.cpp
  src/params.cpp
  src/face_state.cpp
  src/particles.cpp
  src/noise.cpp
  src/mount.cpp
  src/compositor.cpp
  src/postfx.cpp
  src/tracker.cpp
  src/quality.cpp
  src/effect.cpp
)

add_library(camera_mask_core OBJECT ${CAMERA_MASK_CORE_SOURCES})
target_include_directories(camera_mask_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

option(CAMERA_MASK_BUILD_TESTS "Build core unit tests" ON)
option(CAMERA_MASK_BUILD_TOOLS "Build offline regression tool" ON)

if(CAMERA_MASK_BUILD_TESTS)
  add_executable(camera_mask_tests tests/test_core.cpp)
  target_link_libraries(camera_mask_tests PRIVATE camera_mask_core)
endif()

if(CAMERA_MASK_BUILD_TOOLS)
  add_executable(cm_regress tools/cm_regress.cpp)
  target_link_libraries(cm_regress PRIVATE camera_mask_core)
endif()
