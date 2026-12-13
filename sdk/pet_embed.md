# 嵌入桌宠模块(pet)说明

适用版本:**pet 0.1.0 / C ABI 1**(`PET_ABI_VERSION == 1`)。
本文档描述的是 `runtime/include/pet/pet.h` 这一个公开面,以及把模块吃进别的工程的两种方式。

---

## 0. 公开面与硬约束

- 唯一公开头:`runtime/include/pet/pet.h`。C ABI,只有 C 类型;不暴露 STL、异常、COM。
  别的头(`runtime/src/**`、`host/src/**`)都是内部头,不要 include,也不保证稳定。
- 所有函数返回 `int`:`0` 成功,负数是 `PetStatus`;失败原因看 `pet_last_error()`。
  **异常不穿出 C ABI**,宿主不需要 try/catch,也不需要 C++ 异常模型。
- 句柄不透明:`pet_ctx`(资产 + 骨骼 + 动画 + 状态机)、`pet_host`(窗口 + 交换链 + 渲染)。
- 启动前先查 `pet_abi_version()`:必须等于编译期看到的 `PET_ABI_VERSION`,不等就别往下走
  (头文件和二进制不是一套时,结构体布局和函数行为都没保证)。

### 版本号

| 名字 | 值 | 含义 |
|---|---|---|
| `PET_ABI_VERSION` | `1` | C ABI 版本,`pet_abi_version()` 返回它;**破坏性改动才 +1** |
| `pet_version_str()` | `"0.1.0"` | 模块自身版本,只增不减,不改 ABI 时也会变 |

新增函数、新增 `pet_host_desc.flags` 位、新增枚举值属于**兼容**改动(ABI 不变);
改已有函数签名、改结构体布局、删函数属于**破坏**改动(ABI +1)。
`find_package(pet)` 的版本文件用 `SameMajorVersion`,ABI 不匹配时 `pet_sdk.cmake` 直接 `FATAL_ERROR`。

---

## 1. 路 (a):动态链接(推荐)

拿到 `pet.h` + `pet.lib`(导入库) + `pet.dll`,宿主直接链接。

### 1.1 用 build.bat 产出的东西

```bat
cmd /c build.bat
rem 产出:build\pet.dll  build\pet.lib  build\pet_core.lib  build\sample.exe
```

### 1.2 用 tools/package_sdk.ps1 打成 SDK 目录

```powershell
powershell -ExecutionPolicy Bypass -File tools\package_sdk.ps1
rem 产出:dist\sdk\include\pet\pet.h
rem       dist\sdk\lib\pet.lib
rem       dist\sdk\bin\pet.dll
rem       dist\sdk\docs\pet_embed.md
```

脚本**不要求先编译成功**:四样东西里缺哪个就跳过哪个并打印 `SKIP`;只有 `pet.h` 是必须的。
所以还没 `build.bat` 成功时打出来的是"只有头 + 文档"的 SDK。

### 1.3 宿主怎么用(MSVC)

```c
/* 编译宿主时必须定义 PET_DLL,pet.h 才会给出 __declspec(dllimport) */
#include "pet/pet.h"

int main(void) {
    if (pet_abi_version() != PET_ABI_VERSION) return 1;

    pet_ctx* ctx = pet_create();
    if (pet_load(ctx, "assets/char.petpack") != PET_OK) {
        fprintf(stderr, "load failed: %s\n", pet_last_error());
        pet_destroy(ctx);
        return 1;
    }

    pet_host_desc d = {0};
    d.struct_size  = sizeof(pet_host_desc);      /* 必须填,用于向后兼容 */
    d.width        = 0;                          /* 0 = 默认 500x700 */
    d.height       = 0;
    d.x = d.y      = -1;                         /* -1 = 居中 */
    d.scale        = 0.0f;                       /* 0 = 1.0 */
    d.flags        = PET_HOST_TOPMOST | PET_HOST_CLICK_THROUGH_DEFAULT;

    pet_host* host = pet_host_create(ctx, &d);
    if (!host) { pet_destroy(ctx); return 1; }

    while (pet_host_tick(host) == 0) { }         /* 自己驱动;或直接 pet_host_run(host) */

    pet_host_destroy(host);                      /* 先 host,后 ctx,见第 5 节 */
    pet_destroy(ctx);
    return 0;
}
```

编译 / 链接(命令行的最小例子):

```bat
cl /nologo /std:c++17 /EHsc /W4 /utf-8 /DPET_DLL /I dist\sdk\include ^
   main.c /Fe:app.exe /link /LIBPATH:dist\sdk\lib pet.lib
rem 运行时 dist\sdk\bin\pet.dll 要在 exe 同目录或 PATH 里
```

要点:

- **宿主必须定义 `PET_DLL`**(编译期),否则 `PET_API` 退化成空,链接时 `__imp_pet_*` 找不到。
- `PET_DLL_EXPORT` 只在编译 pet.dll 本身时定义,宿主不要定义。
- `pet.lib` 是导入库,不是静态库;`pet_core.lib` 才是静态库,别混。
- 运行时库:pet.dll 用 `/MD` 构建,宿主也要 `/MD`(混用 CRT 会出问题)。
- 源码含中文注释,编译 pet 自身要 `/utf-8`;宿主自己的编译选项不受影响。

### 1.4 不用 CMake 的别的语言

- **C# / .NET**:`[DllImport("pet.dll", CallingConvention = CallingConvention.Cdecl)]`,
  函数名照抄 `pet.h`;结构体按 `pet_host_desc` 的字段顺序用 `[StructLayout(LayoutKind.Sequential)]` 声明
  (注意 `uint32_t`/`int32_t`/`float`/`void*` 的宽度)。
- **Rust**:`extern "C"` + 手写 `#[repr(C)]` 的 `pet_host_desc`。
- **Python**:`ctypes.CDLL("pet.dll")`。
- 所有语言都只需要 `pet.dll` 本身;`pet.lib` 只在链接期用。

---

## 2. 路 (b):静态 / 直接编源码

两种子方式,按宿主需要选。

### 2.1 链静态库

- build.bat 产出 `build\pet_core.lib`(和 pet.dll 同一批 .obj)。
- CMake 产出 `pet_static.lib`(目标 `pet_static`)。

```bat
cl /nologo /std:c++17 /EHsc /W4 /utf-8 /I runtime\include main.cpp ^
   /Fe:app.exe /link build\pet_core.lib ^
   d3d11.lib dxgi.lib dcomp.lib d3dcompiler.lib user32.lib gdi32.lib shell32.lib ole32.lib
```

- 静态路**不要**定义 `PET_DLL` / `PET_DLL_EXPORT`,`PET_API` 为空即可。
- 系统库必须由宿主链接:`d3d11 dxgi dcomp d3dcompiler user32 gdi32 shell32 ole32`
  (pet 内部不静态链接 CRT 之外的任何东西,也没有第三方库要带)。
- 宿主和 pet 必须用同一套 CRT(`/MD` + `/MD`)。

### 2.2 把源码直接编进宿主(零产物依赖)

把 `runtime/src/**.cpp` 和 `host/src/**.cpp` 全部加进宿主工程,头路径加三条:

```
/I runtime/include     公开头(宿主代码 include "pet/pet.h")
/I runtime/src         内部头(只有 pet 自己的 .cpp 会用到)
 /I host/src           同上
```

编译选项:`/std:c++17 /EHsc /utf-8`;建议 `/W4`(不 `/WX`)。不要定义 `PET_DLL`。
这是 CMake 里 `pet_static` 干的事,也可以自己用 `file(GLOB_RECURSE)` 收一遍。

> 目录里可能有别的块陆续加进来的 `.cpp`;用通配收文件(别手写文件清单),新增文件自动进构建。
> `tests/**` 里的文件带 `main`,**不要**收进库。

---

## 3. 用 CMake 吃进来

### 3.1 `add_subdirectory`(源码就在旁边)

```cmake
add_subdirectory(third_party/pet)          # 根 CMakeLists.txt
target_link_libraries(my_app PRIVATE pet::pet)          # 动态
# 或 target_link_libraries(my_app PRIVATE pet::pet_static)   # 静态
```

根 `CMakeLists.txt` 用 `file(GLOB_RECURSE ... CONFIGURE_DEPENDS)` 收 `runtime/src` 和 `host/src`
下的 `.cpp`,别的块新加文件不需要改 CMake;`runtime/src`、`host/src` 下**一个 .cpp 都没有时也能配置成功**
(只打印提示,不建目标)。`samples/host_exe/main.c` 不存在时 `pet_sample` 目标整段跳过。

### 3.2 `find_package(pet CONFIG)`

```bat
cmake -S . -B build_cmake -G "Visual Studio 18 2026" -A x64
cmake --install build_cmake --prefix dist/sdk_install
```

```cmake
find_package(pet 0.1 CONFIG REQUIRED)       # CMAKE_PREFIX_PATH 指向安装前缀
target_link_libraries(my_app PRIVATE pet::pet)        # 或 pet::pet_static
```

`cmake/pet_sdk.cmake` 提供:

- 项目内:安装规则(`include/`、`lib/`、`bin/`、`docs/`、`lib/cmake/pet/`)+ `pet::pet` / `pet::pet_static` 别名。
- 嵌入方:`pet::pet`(带 `INTERFACE_COMPILE_DEFINITIONS PET_DLL`)、`pet::pet_static` 两个导入目标;
  找不到 `pet.h`、或 SDK 记录的 ABI 和头文件不一致时直接 `FATAL_ERROR`。
  SDK 里没有静态库(`pet_static.lib` / `pet_core.lib`)时只打印 STATUS,动态目标照常可用。

> 注意:`tools/package_sdk.ps1` 产出的是"裸目录"布局(`include/ lib/ bin/ docs/`),
> **不带** `lib/cmake/pet/`,所以 `find_package(pet)` 要走 `cmake --install` 那条路;
> 手工布局请按第 1.3 / 2.1 节直接用 `/I` + `/LIBPATH`。

---

## 4. 线程模型

- **core(`pet_ctx`)**:不绑定线程,只要不并发调用同一个 `pet_ctx`。
  `pet_last_error()` 是**线程局部**的,读的是"本线程最近一次失败"——在哪个线程调失败函数,就在哪个线程读。
- **host(`pet_host`)**:窗口、交换链、DirectComposition 都归**创建它的那个线程**。
  `pet_host_create` / `pet_host_tick` / `pet_host_run` / `pet_host_resize` / `pet_host_set_*` /
  `pet_host_destroy` 必须在同一个线程上调用(通常是宿主 UI 线程);这个线程要有消息循环
  (`pet_host_run` 自带,`pet_host_tick` 需要宿主自己泵消息,或至少让 host 能处理 `WM_*`)。
- 跨线程:别的线程可以调 core 的只读函数(计数、`pet_clip_info`、`pet_bone_matrices`),
  但要和 host 线程的 `pet_update` 错开——不要一个线程 `pet_update` 的同时另一个线程读骨矩阵。
  宿主自绘时常见做法:渲染线程拥有 `pet_ctx`,UI 线程只持有 `pet_host`。
- 一次 `pet_create` 一个 `pet_ctx`;多个桌宠就多个 ctx/host,互不共享。
- `pet_update(dt)` 不做帧率控制,dt 由宿主给(秒);host 内部按 ~60fps 驱动。

---

## 5. DPI

- host 自己处理 DPI:进程级 `PER_MONITOR_AWARE_V2`(`SetProcessDpiAwarenessContext`)。
  宿主如果已经声明过 DPI 感知,host 不会覆盖你的设置;**建议宿主自己声明**,
  避免"两个模块各设一次、谁后设谁生效"的歧义。
- `pet_host_desc.width/height` 是**逻辑像素**(DIP);`scale` 是渲染缩放(0 = 1.0,实际像素 = 逻辑 × scale × DPI 系数)。
  窗口跨显示器移动时,host 按新显示器的 DPI 重新换算。
- 坐标(`x`,`y`、`pet_host_set_position`)是**屏幕物理像素**;想按逻辑像素摆位,宿主自己乘 DPI 系数。
- 自己取 DPI:`GetDpiForWindow(hwnd)`(host 的 `pet_host_native_window()` 给出 HWND),
  换算用 `GetDpiForWindow / 96.0`。

---

## 6. 卸载顺序(重要)

必须**先 host 后 core**,顺序反了会拿到已释放的 `pet_ctx`:

```c
pet_host_destroy(host);   /* 1. 关窗口、释放交换链/DComp/GPU 资源、停消息 */
pet_destroy(ctx);         /* 2. 释放资产、骨骼、动画 */
```

- `pet_host_destroy` 之后不要再调任何 `pet_host_*`;`pet_destroy` 之后不要再用 `pet_ctx`。
- `pet_destroy(NULL)` / `pet_host_destroy(NULL)` 是安全的空操作。
- 动态库:进程退出前请显式销毁,不要靠 `FreeLibrary`/`ExitProcess` 兜底
  (D3D11 / DirectComposition 资源泄漏不影响正确性,但会在调试器里报一堆 live object)。
  确实要 `FreeLibrary` 时,先 host destroy 再 core destroy,再 `FreeLibrary`。
- 静态库:所有资源在宿主进程里,顺序同上;没有额外的卸载步骤。
- 异常路径:`pet_load` 失败时,先 `pet_destroy(ctx)` 再返回,不要留着半初始化的 ctx。
- `pet_last_error()` 返回的字符串归模块所有,**不要 free**;下次失败会被覆盖。

---

## 7. 排错速查

| 现象 | 原因 |
|---|---|
| 链接报 `__imp_pet_create` 未解析 | 宿主没定义 `PET_DLL`,或链了 `pet_core.lib` 而不是 `pet.lib` |
| 运行时报 `pet.dll` 找不到 | `dist/sdk/bin/pet.dll` 不在 exe 同目录 / PATH |
| `pet_abi_version()` ≠ `PET_ABI_VERSION` | 头文件和 dll 不是同一版;重打 SDK |
| `pet_load` 返回 `PET_ERR_FORMAT` | 不是 `.petpack` v1,或文件被截断;看 `pet_last_error()` |
| `pet_host_create` 返回 NULL | 设备/交换链/DComp 创建失败;看 `pet_last_error()`(无显卡环境会走 WARP) |
| 窗口不透明 / 有黑边 | 宿主用了 `UpdateLayeredWindow` 式的合成路径,或覆盖了 host 的窗口样式 |
| 静态链接时缺 `d3d11` 等符号 | 宿主没链 `d3d11 dxgi dcomp d3dcompiler user32 gdi32 shell32 ole32` |
