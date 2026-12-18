cmake_minimum_required(VERSION 3.25)
# LumenPDF 自写安装程序（参考 Pulse 的 src/setup + tools/pack_installer）。由 installer/build_setup.bat 构建，
# scripts/package.ps1 用 lpdf_pack 把便携目录打进 LumenPDFSetup.exe，生成 dist/LumenPDF-<版本>-setup.exe。
project(LumenPDFSetup LANGUAGES C CXX RC)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# 安装程序常常是新机器上第一个运行的程序，那时还没有 VC++ 运行库：整棵树（LiquidGlassUI / 安装程序）静态链接 CRT。
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")

get_filename_component(LPDF_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
file(STRINGS "${LPDF_ROOT}/CMakeLists.txt" _lpdf_project REGEX "project\\(LumenPDF VERSION [0-9.]+")
string(REGEX REPLACE ".*VERSION ([0-9.]+).*" "\\1" LPDF_VERSION "${_lpdf_project}")
string(REPLACE "." "," LPDF_VERSION_NUM "${LPDF_VERSION},0")
configure_file(setup_version.h.in "${CMAKE_CURRENT_BINARY_DIR}/setup_version.h" @ONLY)
# Ninja 的 RC 编译器可能漏记生成的头文件，升级版本时必须重新编译安装程序资源。
set_property(SOURCE setup.rc APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/setup_version.h")

# 与主工程同样的依赖查找约定：优先 third_party/，否则并列目录。
if(EXISTS "${LPDF_ROOT}/third_party/LiquidGlassUI/CMakeLists.txt")
    set(LIQUIDGLASS_DEFAULT_DIR "${LPDF_ROOT}/third_party/LiquidGlassUI")
else()
    set(LIQUIDGLASS_DEFAULT_DIR "${LPDF_ROOT}/../LiquidGlassUI")
endif()
set(LIQUIDGLASS_SOURCE_DIR "${LIQUIDGLASS_DEFAULT_DIR}" CACHE PATH "LiquidGlassUI source checkout")
add_compile_definitions(UNICODE _UNICODE)
set(LPDF_SETUP_UI liquidglass::main)   # LiquidGlassUI 自带底层，文字走 DirectWrite：安装程序是单个 exe
set(LG_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(LG_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory("${LIQUIDGLASS_SOURCE_DIR}" liquidglass)

set(LPDF_SETUP_DEFS NOMINMAX WIN32_LEAN_AND_MEAN)
set(LPDF_SETUP_OPTS /W4 /permissive- /utf-8 /EHsc)

# 载荷格式（打包器与安装程序共用一份代码）
add_library(setup_payload STATIC setup_payload.cpp)
target_include_directories(setup_payload PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(setup_payload PRIVATE ${LPDF_SETUP_DEFS})
target_compile_options(setup_payload PRIVATE ${LPDF_SETUP_OPTS})
target_link_libraries(setup_payload PUBLIC bcrypt cabinet)

add_library(setup_engine STATIC setup_engine.cpp)
target_compile_definitions(setup_engine PRIVATE ${LPDF_SETUP_DEFS})
target_compile_options(setup_engine PRIVATE ${LPDF_SETUP_OPTS})
target_link_libraries(setup_engine PUBLIC setup_payload ole32 shell32 uuid advapi32 user32)

# 引导程序（也是卸载程序）：液态玻璃界面
add_executable(LumenPDFSetup WIN32 setup_main.cpp setup.rc setup.manifest)
target_include_directories(LumenPDFSetup PRIVATE "${LPDF_ROOT}/app" "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(LumenPDFSetup PRIVATE ${LPDF_SETUP_DEFS})
target_compile_options(LumenPDFSetup PRIVATE ${LPDF_SETUP_OPTS})
target_link_libraries(LumenPDFSetup PRIVATE setup_engine ${LPDF_SETUP_UI} liquidglass::liquidglass)
# 清单由 setup.manifest 提供（含 asInvoker）；链接器不再另生成 UAC 段。
target_link_options(LumenPDFSetup PRIVATE /OPT:REF /OPT:ICF /MANIFESTUAC:NO)

# 打包器
add_executable(lpdf_pack pack_main.cpp)
target_compile_definitions(lpdf_pack PRIVATE ${LPDF_SETUP_DEFS})
target_compile_options(lpdf_pack PRIVATE ${LPDF_SETUP_OPTS})
target_link_libraries(lpdf_pack PRIVATE setup_payload)

# 自测
enable_testing()
add_executable(setup_tests setup_tests.cpp)
target_compile_definitions(setup_tests PRIVATE ${LPDF_SETUP_DEFS})
target_compile_options(setup_tests PRIVATE ${LPDF_SETUP_OPTS})
target_link_libraries(setup_tests PRIVATE setup_engine)
add_test(NAME setup_payload COMMAND setup_tests $<TARGET_FILE:LumenPDFSetup> "${CMAKE_CURRENT_BINARY_DIR}/setup-test")
set_tests_properties(setup_payload PROPERTIES TIMEOUT 120)
