# CMakeLists.txt — 桌宠模块的 CMake 入口(给嵌入方用的第二条路)
#
# 日常构建仍然是仓库根的 build.bat;这个文件只服务两种嵌入方式:
#   (a) 动态:目标 pet(SHARED) → pet.dll + pet.lib,宿主 include + 链接即可
#   (b) 静态:目标 pet_static(STATIC),或者把 runtime/src + host/src 的源码直接编进宿主
#
# 约定:
#  - 源文件用 file(GLOB_RECURSE) 收集,别的块新加 .cpp 不需要改这里;
#    CONFIGURE_DEPENDS 让已有构建目录在文件集合变化时自动重新配置。
#  - 没有任何 .cpp 时(别的块还没落地)也能配置成功:只打印提示,不建目标、不报错。
#  - 公开头只有 runtime/include/pet/pet.h;runtime/src、host/src 是内部头路径。
cmake_minimum_required(VERSION 3.20...3.31)

project(pet
  VERSION 0.1.0
  DESCRIPTION "Endfield desktop pet module (C ABI, D3D11 + DirectComposition, zero third-party deps)"
  LANGUAGES CXX)

if(NOT WIN32)
  message(FATAL_ERROR "[pet] 只支持 Windows(D3D11 / DXGI / DirectComposition)。")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 没人显式给前缀时,默认装到构建目录里,避免 CMake 默认的 C:\Program Files\pet(要管理员权限)。
if(DEFINED CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT AND CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
  set(CMAKE_INSTALL_PREFIX "${CMAKE_CURRENT_BINARY_DIR}/install" CACHE PATH
      "pet SDK 安装前缀" FORCE)
endif()

# ---------------------------------------------------------------------------
# 源文件收集(允许为空)
# ---------------------------------------------------------------------------
set(PET_SRC_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/runtime/src")
set(PET_HOST_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/host/src")
set(PET_PUBLIC_INCLUDE "${CMAKE_CURRENT_SOURCE_DIR}/runtime/include")

file(GLOB_RECURSE PET_SOURCES CONFIGURE_DEPENDS
  "${PET_SRC_ROOT}/*.cpp"
  "${PET_HOST_ROOT}/*.cpp")

# 头文件只为了在 IDE 里可见,不参与编译规则
file(GLOB_RECURSE PET_HEADERS CONFIGURE_DEPENDS
  "${PET_SRC_ROOT}/*.h"
  "${PET_HOST_ROOT}/*.h"
  "${PET_PUBLIC_INCLUDE}/*.h")

# 与 build.bat 的 /I runtime\src /I host\src 一致;再加仓库根,兼容个别 .cpp 里
# 写成 "runtime/src/..." 的相对 include。
set(PET_PRIVATE_INCLUDES
  "${PET_SRC_ROOT}"
  "${PET_HOST_ROOT}"
  "${CMAKE_CURRENT_SOURCE_DIR}")

# 运行时用到的系统库。动态库自己吃掉;静态库要传播给宿主(见 pet_configure_target)。
set(PET_SYSTEM_LIBS
  d3d11
  dxgi
  dcomp
  d3dcompiler
  user32
  gdi32
  shell32
  ole32)

if(MSVC)
  # /utf-8:源码里有中文注释;其余与 build.bat 保持一致(/W4 且不把警告当错误)。
  set(PET_MSVC_OPTIONS /utf-8 /W4 /WX- /EHsc)
endif()

# 给两个目标共用的设置。system_libs_scope 传 PUBLIC(静态库要传播)或 PRIVATE(动态库自己用)。
function(pet_configure_target tgt system_libs_scope)
  target_include_directories(${tgt}
    PUBLIC
      "$<BUILD_INTERFACE:${PET_PUBLIC_INCLUDE}>"
      "$<INSTALL_INTERFACE:include>")
  target_include_directories(${tgt} PRIVATE ${PET_PRIVATE_INCLUDES})
  target_link_libraries(${tgt} ${system_libs_scope} ${PET_SYSTEM_LIBS})
  if(MSVC)
    target_compile_options(${tgt} PRIVATE ${PET_MSVC_OPTIONS})
  endif()
  target_compile_definitions(${tgt} PRIVATE _CRT_SECURE_NO_WARNINGS)
endfunction()

if(PET_SOURCES)
  # (a) 动态库:pet.dll + pet.lib(导入库)
  add_library(pet SHARED ${PET_SOURCES} ${PET_HEADERS})
  pet_configure_target(pet PRIVATE)
  # PET_DLL 给消费方(拿到 dllimport);PET_DLL_EXPORT 只在编译本库时用(dllexport)。
  target_compile_definitions(pet PUBLIC PET_DLL PRIVATE PET_DLL_EXPORT)
  set_target_properties(pet PROPERTIES
    OUTPUT_NAME pet
    CXX_VISIBILITY_PRESET default)

  # (b) 静态库:pet_static.lib。不定义 PET_DLL,pet.h 里的 PET_API 退化成空。
  add_library(pet_static STATIC ${PET_SOURCES} ${PET_HEADERS})
  pet_configure_target(pet_static PUBLIC)
  set_target_properties(pet_static PROPERTIES
    OUTPUT_NAME pet_static
    POSITION_INDEPENDENT_CODE OFF)

  message(STATUS "[pet] sources: ${PET_SOURCES}")
  list(LENGTH PET_SOURCES _pet_src_count)
  message(STATUS "[pet] runtime/src + host/src 共 ${_pet_src_count} 个 .cpp")
else()
  message(STATUS "[pet] runtime/src 与 host/src 下没有 .cpp,跳过目标 pet / pet_static(配置仍然成功)")
endif()

# ---------------------------------------------------------------------------
# 演示宿主(可选):samples/host_exe/main.c 不存在就整段跳过
# ---------------------------------------------------------------------------
if(TARGET pet AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/samples/host_exe/main.c")
  enable_language(C)
  add_executable(pet_sample "${CMAKE_CURRENT_SOURCE_DIR}/samples/host_exe/main.c")
  # sample 只用 pet.h + Win32 消息循环;user32 与 build.bat 里保持一致
  target_link_libraries(pet_sample PRIVATE pet user32)
  if(MSVC)
    target_compile_options(pet_sample PRIVATE /utf-8 /W4 /WX-)
  endif()
  set_target_properties(pet_sample PROPERTIES OUTPUT_NAME sample)
else()
  message(STATUS "[pet] samples/host_exe/main.c 不存在,跳过 sample 目标")
endif()

# ---------------------------------------------------------------------------
# 安装规则 + find_package(pet) 支持(实现在 cmake/pet_sdk.cmake)
# ---------------------------------------------------------------------------
set(PET_SDK_PROJECT ON)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/pet_sdk.cmake")
pet_sdk_install()
