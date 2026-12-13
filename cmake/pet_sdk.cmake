# cmake/pet_sdk.cmake — pet 的安装规则 + find_package(pet) 支持
#
# 本文件有两个角色,由 PET_SDK_PROJECT 区分:
#
#  1) 项目内(根 CMakeLists.txt 在末尾 include 进来,此时 PET_SDK_PROJECT=ON)
#     - 给已有目标补 pet::pet / pet::pet_static 别名,让嵌入方 add_subdirectory 时
#       和 find_package 用同一套目标名
#     - 定义 pet_sdk_install():安装头文件 / 库 / 文档,并生成 pet-config.cmake
#
#  2) 嵌入方(find_package(pet CONFIG) → 生成的 pet-config.cmake 再 include 本文件;
#     或者嵌入方自己 include 本文件)
#     - 定义导入目标 pet::pet(动态:pet.dll + pet.lib,带 PET_DLL)
#     - 定义导入目标 pet::pet_static(静态:pet_static.lib,若 SDK 里只有 build.bat 产出的
#       pet_core.lib 也认;都没有就只给 STATUS 提示,不报错)
#
# SDK 布局(安装前缀或 dist/sdk):
#   include/pet/pet.h
#   lib/pet.lib            动态导入库
#   bin/pet.dll
#   lib/pet_static.lib     静态库(CMake 目标 pet_static;build.bat 产出的同名物是 pet_core.lib)
#   lib/cmake/pet/pet-config.cmake, pet-config-version.cmake, pet_sdk.cmake
#   docs/pet_embed.md

# 本模块自己的路径:必须在 include 时取(CMAKE_CURRENT_LIST_FILE 在函数体里是**调用方**的文件,
# 直接在函数里用会把 pet_sdk.cmake 的安装路径算成仓库根)。
set(PET_SDK_MODULE_FILE "${CMAKE_CURRENT_LIST_FILE}")

# 没显式声明就按"嵌入方"处理。注意不能写 if(PET_SDK_PROJECT):变量未定义时
# CMake 会把标识符本身当字符串求值(非 false 常量 → 真),会把嵌入方误判成项目内。
if(NOT DEFINED PET_SDK_PROJECT)
  set(PET_SDK_PROJECT OFF)
endif()

if(NOT DEFINED PET_VERSION)
  if(PET_SDK_PROJECT AND DEFINED PROJECT_VERSION AND PROJECT_VERSION)
    set(PET_VERSION "${PROJECT_VERSION}")
  else()
    set(PET_VERSION "0.1.0")
  endif()
endif()

# 系统库清单:根 CMakeLists 已经设了 PET_SYSTEM_LIBS 就用它,否则给默认值。
if(NOT DEFINED PET_SYSTEM_LIBS)
  set(PET_SYSTEM_LIBS
    d3d11
    dxgi
    dcomp
    d3dcompiler
    user32
    gdi32
    shell32
    ole32)
endif()
set(PET_SDK_SYSTEM_LIBS ${PET_SYSTEM_LIBS})

# 从 pet.h 里读 PET_ABI_VERSION;读不到就返回空串(不报错,调用方自己判断)。
function(pet_sdk_read_abi_version header out_var)
  set(_ver "")
  if(EXISTS "${header}")
    file(STRINGS "${header}" _lines REGEX "PET_ABI_VERSION[ \t]+[0-9]+")
    if(_lines)
      list(GET _lines 0 _line)
      string(REGEX MATCH "[0-9]+" _ver "${_line}")
    endif()
  endif()
  set(${out_var} "${_ver}" PARENT_SCOPE)
endfunction()

# ---------------------------------------------------------------------------
# 角色 1:项目内
# ---------------------------------------------------------------------------
include(CMakePackageConfigHelpers)

if(PET_SDK_PROJECT)

  if(TARGET pet AND NOT TARGET pet::pet)
    add_library(pet::pet ALIAS pet)
  endif()
  if(TARGET pet_static AND NOT TARGET pet::pet_static)
    add_library(pet::pet_static ALIAS pet_static)
  endif()

  if(NOT COMMAND pet_sdk_install)
    function(pet_sdk_install)
      set(_root "${CMAKE_CURRENT_SOURCE_DIR}")
      set(_inc "${_root}/runtime/include")

      # 公开头(目前只有 pet/pet.h;用 FILES_MATCHING 以后加头不用改这里)
      install(DIRECTORY "${_inc}/" DESTINATION include FILES_MATCHING PATTERN "*.h")

      if(TARGET pet)
        install(TARGETS pet
          RUNTIME DESTINATION bin
          ARCHIVE DESTINATION lib
          LIBRARY DESTINATION lib)
      endif()
      if(TARGET pet_static)
        install(TARGETS pet_static ARCHIVE DESTINATION lib)
      endif()
      if(TARGET pet_sample)
        install(TARGETS pet_sample RUNTIME DESTINATION bin)
      endif()

      if(EXISTS "${_root}/sdk/pet_embed.md")
        install(FILES "${_root}/sdk/pet_embed.md" DESTINATION docs)
      endif()

      pet_sdk_read_abi_version("${_inc}/pet/pet.h" _abi)

      # 包配置文件:只负责把版本号带进来,再 include 本文件走"角色 2"。
      set(_cfg "${CMAKE_CURRENT_BINARY_DIR}/pet-config.cmake")
      file(WRITE "${_cfg}"
"# 由 cmake/pet_sdk.cmake 生成,勿手改。
set(PET_VERSION \"${PROJECT_VERSION}\")
set(PET_ABI_VERSION \"${_abi}\")
set(PET_SDK_PROJECT OFF)
set(PET_SDK_CONSUMER ON)
include(\"\${CMAKE_CURRENT_LIST_DIR}/pet_sdk.cmake\")
")
      install(FILES "${_cfg}" "${PET_SDK_MODULE_FILE}"
        DESTINATION lib/cmake/pet)

      write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/pet-config-version.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY SameMajorVersion)
      install(FILES "${CMAKE_CURRENT_BINARY_DIR}/pet-config-version.cmake"
        DESTINATION lib/cmake/pet)

      if(NOT TARGET pet AND NOT TARGET pet_static)
        message(WARNING "[pet] 当前没有任何库目标(runtime/src、host/src 下没有 .cpp),"
                        "安装出来的 SDK 里不会有 lib/,find_package(pet) 的使用方会报错。")
      else()
        message(STATUS "[pet] SDK 版本 ${PROJECT_VERSION},ABI ${_abi},安装前缀 ${CMAKE_INSTALL_PREFIX}")
      endif()
    endfunction()
  endif()

# ---------------------------------------------------------------------------
# 角色 2:嵌入方
# ---------------------------------------------------------------------------
else()

  get_filename_component(_pet_prefix "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
  set(_pet_inc "${_pet_prefix}/include")
  set(_pet_lib "${_pet_prefix}/lib")
  set(_pet_bin "${_pet_prefix}/bin")

  if(NOT EXISTS "${_pet_inc}/pet/pet.h")
    message(FATAL_ERROR
      "[pet] 找不到 ${_pet_inc}/pet/pet.h。"
      "请把 CMAKE_PREFIX_PATH 指到 SDK 根目录(安装前缀,或 tools/package_sdk.ps1 产出的 dist/sdk)。")
  endif()

  # ABI 校验:安装时记下的 ABI 和当前头文件不一致就直接停,别等到运行时才崩。
  # 必须用 DEFINED 判空:未定义时 if(PET_ABI_VERSION) 会被当成非空字符串 → 误报不匹配。
  pet_sdk_read_abi_version("${_pet_inc}/pet/pet.h" _pet_abi_now)
  if(DEFINED PET_ABI_VERSION AND PET_ABI_VERSION
     AND DEFINED _pet_abi_now AND _pet_abi_now
     AND NOT "${PET_ABI_VERSION}" STREQUAL "${_pet_abi_now}")
    message(FATAL_ERROR
      "[pet] ABI 不匹配:SDK 打包时是 ${PET_ABI_VERSION},当前头文件是 ${_pet_abi_now}。")
  endif()

  if(NOT TARGET pet::pet)
    if(EXISTS "${_pet_lib}/pet.lib" AND EXISTS "${_pet_bin}/pet.dll")
      add_library(pet::pet SHARED IMPORTED GLOBAL)
      set_target_properties(pet::pet PROPERTIES
        IMPORTED_LOCATION "${_pet_bin}/pet.dll"
        IMPORTED_IMPLIB "${_pet_lib}/pet.lib"
        INTERFACE_INCLUDE_DIRECTORIES "${_pet_inc}"
        # 动态使用方必须定义 PET_DLL,pet.h 才会给出 __declspec(dllimport)
        INTERFACE_COMPILE_DEFINITIONS PET_DLL
        INTERFACE_LINK_LIBRARIES "${PET_SDK_SYSTEM_LIBS}")
    else()
      message(FATAL_ERROR
        "[pet] 找不到 ${_pet_lib}/pet.lib 或 ${_pet_bin}/pet.dll(动态路);"
        "只有静态路可用时请链接 pet::pet_static。")
    endif()
  endif()

  if(NOT TARGET pet::pet_static)
    set(_pet_static "")
    foreach(_cand "${_pet_lib}/pet_static.lib" "${_pet_lib}/pet_core.lib")
      if(NOT _pet_static AND EXISTS "${_cand}")
        set(_pet_static "${_cand}")
      endif()
    endforeach()
    if(_pet_static)
      add_library(pet::pet_static STATIC IMPORTED GLOBAL)
      set_target_properties(pet::pet_static PROPERTIES
        IMPORTED_LOCATION "${_pet_static}"
        INTERFACE_INCLUDE_DIRECTORIES "${_pet_inc}"
        # 静态路不能定义 PET_DLL(dllimport + 静态库会链接失败)
        INTERFACE_LINK_LIBRARIES "${PET_SDK_SYSTEM_LIBS}")
      message(STATUS "[pet] 静态库: ${_pet_static}")
    else()
      message(STATUS "[pet] SDK 里没有静态库(pet_static.lib / pet_core.lib),只提供 pet::pet")
    endif()
  endif()

  message(STATUS "[pet] SDK ${PET_VERSION} (ABI ${_pet_abi_now}) @ ${_pet_prefix}")
endif()
