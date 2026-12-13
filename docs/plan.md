# 桌宠模块实现计划

目标:把《终末地》角色资产做成**独立渲染的桌宠模块**——自带窗口、自带 D3D11 渲染、零第三方依赖,
以 DLL + C ABI 的形式嵌入其他项目(C#/Rust/Python/Electron/宿主引擎),不要求宿主提供渲染。

## 1. 分层与归属

```
            ┌──────────────────────────────────────────────┐
  宿主工程  │ samples/host_exe  (演示:20 行 C 代码)         │  B4
            │ host/src/win32_pet_window.cpp  host/src/…     │  B3
            ├──────────────────────────────────────────────┤
            │ runtime/src/render/  D3D11 后端(GPU 蒙皮)     │  B2
            │ runtime/src/core/    骨骼/动画/状态机/混合     │  B1
            │ runtime/src/petpack/ .petpack 读取            │  B1
            ├──────────────────────────────────────────────┤
            │ runtime/include/pet/pet.h   C ABI(唯一公开面) │  主 Agent
            └──────────────────────────────────────────────┘
  离线管线  tools/petpack.py   UnityPy -> .petpack / .glb      主 Agent
```

- **零第三方依赖**:不引 assimp / glTF / stb。贴图在管线里就解成 RGBA8 写进 `.petpack`,
  所以运行时不带 PNG 解码;JSON 不进运行时。
- **独立渲染**:B3 自己建 HWND + D3D11 + DXGI 交换链 + DirectComposition visual
  (`DXGI_ALPHA_MODE_PREMULTIPLIED`),逐像素透明度,透明像素鼠标穿透。宿主什么都不用给。
- **可嵌入**:所有跨模块调用只走 `pet.h` 里的 C 函数;不暴露 STL/异常/COM 类型。
  `pet.dll` 可静态也可动态,两种都由 B4 的 `CMakeLists.txt` + `sdk/` 打包脚本提供。

## 2. 资产格式 `.petpack` v1(小端,4 字节对齐)

```
头: 'PTPK' | u16 version=1 | u16 flags | u32 chunk_count
块: u32 tag | u32 size | payload(size 字节,尾部补 0 到 4 对齐)
```

| tag | payload |
|---|---|
| `MESH` | u32 verts, u32 idx, u32 flags(1=normal,2=uv,4=skin), u32 matl, 然后 `f32 pos[3V]`, `f32 nrm[3V]`(可选), `f32 uv[2V]`(可选), `u16 joint[4V]`, `f32 weight[4V]`, `u32 index[I]` |
| `SKEL` | u32 bones, 每骨: `u32 name_off`(STRS 偏移), `i32 parent`, `f32 inv_bind[16]`(列主序) |
| `ANIM` | u32 clips, 每 clip: `u32 name_off`, `f32 duration`, `u32 channels`, 每通道: `u32 bone`, `u32 path(0=T,1=R,2=S)`, `u32 interp(0=linear,1=step,2=cubic)`, `u32 keys`, `f32 time[K]`, 值: T/S 3×f32、R 4×f32(xyzw) |
| `MATL` | u32 count, 每个: `i32 tex(-1=无)`, `f32 tint[4]`(预乘), `u8 alpha_mode(0=opaque,1=premult)`, 3 字节填充 |
| `TEXT` | u32 count, 每个: `u32 w`, `u32 h`, `u32 fmt(0=RGBA8)`, 原始像素 |
| `STRS` | 名字池,`\0` 结尾 |
| `META` | u32 unit_scale(float 位模式), `f32 height_m`, `f32 facing_deg` |

管线 `tools/petpack.py` 同时能导出 `.glb`,只用于 Blender 里肉眼检查,运行时不读。

## 3. 公开 C ABI(`runtime/include/pet/pet.h`)

一次 `pet_create` 出一个 ctx;`pet_load` 读 `.petpack`;`pet_update(dt)` 推进动画并刷骨矩阵;
`pet_host_create` 起窗口并自己渲染;`pet_host_tick` 驱动一帧。宿主不需要任何图形知识。

## 4. 分块、文件归属、验收

每块只许改自己列出的文件;不许改别的块的文件、不许改 `tools/`、不许 `git` 操作。

### B1 — core(petpack 读取 + 骨骼/动画/状态机)  负责人:GPT 6.3-astra
新增:`runtime/src/core/pet_math.h|.cpp`, `petpack.cpp`, `skeleton.cpp`, `animation.cpp`,
`skin.cpp`, `state.cpp`, `core_internal.h`, `runtime/src/petpack/petpack_reader.cpp`。
验收:`tests/core_test.cpp` 编译并运行,读 `work/fixture.petpack`,打印骨数/网格数/clip 时长,
并断言:加载后 bone_count==2、clip 时长≈1.0、t=0.5 时骨骼矩阵有限且末行≈(0,0,0,1)。

### B2 — D3D11 渲染后端  负责人:GPT 6.2-sol
新增:`runtime/src/render/renderer.h`(接口), `d3d11_device.cpp`, `pipeline.cpp`,
`skinned_draw.cpp`, `texture.cpp`。
必须实现下面这组内部接口(B3 按此调用,签名不许改):
```cpp
namespace petd3d {
struct Renderer;                                   // 不透明
Renderer* renderer_create(ID3D11Device*, ID3D11DeviceContext*);
void renderer_destroy(Renderer*);
int  renderer_upload_petpack(Renderer*, const void* pet_ctx);  // 上传网格/贴图/材质
void renderer_draw(Renderer*, void* pet_ctx, ID3D11RenderTargetView*, ID3D11DepthStencilView*,
                   UINT w, UINT h, const float view[16], const float proj[16]);
}
```
验收:`tests/render_test.cpp` 创建 WARP 设备 + 离屏 RGBA8 纹理,`renderer_draw` 后回读,
断言前景像素 alpha>0 且存在 alpha==0 的背景像素;把结果写成 `work/render_test.bmp` 供肉眼确认。

### B3 — 窗口层(独立渲染、可嵌入)  负责人:Gemini 4-neon
新增:`host/src/win32_pet_window.cpp`, `dcomp_surface.cpp`, `host_internal.h`, `hit_test.cpp`,
`runtime/src/host/pet_host_api.cpp`(只做 pet.h 里 `pet_host_*` 的薄壳,调 B2 的 renderer)。
要求:500×700 的无边框窗口,`WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOREDIRECTIONBITMAP`,
默认点击穿透(`WS_EX_TRANSPARENT`)但**光标落在不透明像素上时自动可拖动**;
DPI 感知(PER_MONITOR_AWARE_V2);帧率 60;失焦不暂停;`ESC` 退出。
验收:`work/host_smoke.log` 里有 device/swapchain/DComp 创建成功的行 + 连续 ≥120 帧绘制计数,
中途无 device-removed;`sample` 起来后窗口可见且背景真透明(用 `work/host_capture.bmp` 证明 alpha 有 0 也有 255)。

### B4 — 构建与嵌入打包  负责人:MiniMax M4
新增:`CMakeLists.txt`(根), `cmake/pet_sdk.cmake`, `sdk/pet_embed.md`, `.github` 不要,
`tests/run_all.bat`, `tools/package_sdk.ps1`。
`build.bat`(主 Agent 写)是日常构建入口,不许改;CMake 只是给嵌入方的第二条路。
验收:`CMakeLists.txt` 能被 `cmake -B build -G "Visual Studio 18 2026" -A x64` 配置通过
(cmake 在 `D:\itJinYu_toolkit\mc-vs\18\Enterprise\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`),
`tools/package_sdk.ps1` 产出 `dist/sdk/{include,lib,bin}` 且 `include/pet/pet.h` 在其中。

### 只读任务
- R1 Grok 4.7:`tools/bundle.py` 对照 `work/ref/ES/AnimeStudio/Crypto/VFSUtils.cs` 审一遍,找字段/边界 bug。
- R2 Gemini 4-neon:调研 Win11(build 26300)DComp 逐像素透明的坑、DLL 嵌入模式(C ABI 边界)、
  鼠标穿透 + 拖动 + 拖拽后 60fps 不掉帧的成熟做法。

## 5. 集成顺序

1. 主 Agent:`pet.h`、`build.bat`、`work/fixture.petpack`、`docs/plan.md`(本文件)。

## 6. Phase 2：视角交互、眼珠/视线/眨眼、真实终末地 ACL 动作与 AI 驱动

### 6.1 问题根因（已实测定位）
1. **无眼珠**：`T_actor_jsspsi_iris_01_D`（512×512）整张贴图 alpha 通道全为 0（游戏着色器将 alpha 用作遮罩而非透明度），且 `M_actor_jsspsi_iris_01` 被误放入 `ALPHA_MATS`，导致 `pipeline.cpp` 的 `if (c.a < 0.05) discard;` 丢弃全部眼珠像素。
2. **无鼠标旋转视角**：`win32_pet_window.cpp` 左键拖拽直接移动窗口，相机写死在 `hit_test.cpp::build_default_camera`。
3. **动作僵硬**：当前 5 组动作是程序合成；终末地原版 `AnimationClip` 的 `m_AclCompressedBuffer.TransformBufferData` 是标准 ACL v2.1.0（magic `0xac11ac11`, `version=10`, `track_type=12/qvvf`），458 条轨道与 `sk_actor_jsspsi_01.fbx` Avatar 骨骼前 458 个非网格节点（`0..457`）一一对应。
4. **无自然视线与眨眼**：`skeleton.cpp` 仅瞬时旋转 `Bip001_Head`，未驱动 `eyeLfJoint`/`eyeRtJoint`、`Bip001_Neck`、`Bip001_Spine2` 及眼睑骨骼 `eyeLf01..05Joint`/`eyeRt01..05Joint`。

### 6.2 公开 C ABI 增量（`runtime/include/pet/pet.h`，兼容 ABI v1）
- Core：`pet_set_blink(pet_ctx*, float weight)`（`<0` 自动眨眼，`[0,1]` 手动闭眼）、`pet_set_gaze_enabled(pet_ctx*, int enabled)`。
- Host：`pet_host_set_camera(pet_host*, float yaw_deg, float pitch_deg, float distance, float target_y)`、`pet_host_get_camera(...)`、`pet_host_reset_camera(pet_host*)`。

### 6.3 并行分块与文件归属（禁止跨块修改）
- **T1（GPT 6.3-astra）— 眼珠修复 + 离线 ACL v2.1.0 解码器 + 真实动作导出**
  - 允许修改：`tools/native/acl_decode.cpp`（新建）、`tools/petpack.py`（可产出 `work/acl_decode.exe` 与 `work/jsspsi.petpack`）。
  - 要求：
    1. `M_actor_jsspsi_iris_01` 移出 `ALPHA_MATS`；所有 `alpha_mode==0` 材质贴图导出 `TEXT` 时强制 alpha=255。
    2. 用 `work/ref/acl/includes` + `work/ref/acl/external/rtm/includes` 编写最小离线 CLI `tools/native/acl_decode.cpp` 并用 MSVC 编译为 `work/acl_decode.exe`，解码 ACL v2.1.0 `qvvf` 压缩轨道。
    3. `tools/petpack.py` 从 VFS 解码真实终末地动作并烘焙进 `work/jsspsi.petpack`：`idle`（`lobby_idle_loop`）、`ui_idle`（`ui_char_idle_loop`）、`show`（`lobby_show_01`）、`nod`（`dialog_virtual_single_idle_nod`）、`shake`（`dialog_virtual_single_idle_shakehead`）、`think`（`dialog_virtual_single_idle_think`）、`wave`（`dialog_virtual_single_idle_wave`）、`happy`（`facial_happy`），将 Unity 局部 TRS 准确转换到 Y-up 运行时坐标系（与 `bone_local_rest` 一致，禁止骨架炸裂或倒置）。
- **T2（GPT 6.2-sol）— 协调眼球视线 + 自动/手动眨眼 + 平滑动画混合**
  - 允许修改：`runtime/src/core/core_internal.h`、`runtime/src/core/skeleton.cpp`、`runtime/src/core/animation.cpp`、`runtime/src/core/state.cpp`。
  - 要求：
    1. `prepare_skeleton` 自动识别 `Head`/`Neck`/`Spine2`/`eyeLfJoint`/`eyeRtJoint` 及上眼睑 `eyeLf01..05Joint`/`eyeRt01..05Joint`。
    2. `pet_set_look_target` + `animate` 实现指数阻尼平滑追随，并将偏转角协调分配到眼球（快速 ±22°/±15°）、头部（±35°/±22°）、颈部（±18°/±12°）与轻微胸椎随动；兼容 `fixture.petpack`（仅 2 根骨骼）。
    3. 实现自然自动眨眼（2.8~5.5s 间隔，0.16s 平滑闭合/睁开）及 `pet_set_blink`、`pet_set_gaze_enabled`。
    4. `animation.cpp` 交叉淡入改用 smoothstep `u*u*(3-2*u)`。
- **T3（GPT 6.2-sol）— 鼠标拖拽轨道相机 + 滚轮缩放 + 右键移窗 + C ABI**
  - 允许修改：`host/src/host_internal.h`、`host/src/hit_test.cpp`、`host/src/win32_pet_window.cpp`、`runtime/src/host/pet_host_api.cpp`。
  - 要求：
    1. `hit_test.cpp` 新增 `build_orbit_camera(w, h, yaw_deg, pitch_deg, distance, target_y, view, proj)`，保留 `build_default_camera` 兼容 `host_test`。
    2. `win32_pet_window.cpp`：左键在不透明像素上拖拽旋转轨道视角（`yaw_deg`/`pitch_deg`），右键或 Alt+左键/中键拖拽移动桌面窗口，滚轮缩放 `distance`（`[0.6, 6.0]`），左键双击复位视角；拖拽/旋转期间暂停 hit-mask readback。
    3. `pet_host_api.cpp` 实现 `pet_host_set_camera`/`pet_host_get_camera`/`pet_host_reset_camera` 并在每帧渲染使用轨道相机。
- **T4（DeepSeek V4.1-flash）— Python SDK 与 HTTP AI 控制扩展**
  - 允许修改：`sdk/python/pet_sdk.py`、`tests/python_sdk_test.py`。
  - 要求：绑定 `pet_set_blink`、`pet_set_gaze_enabled`、`pet_host_set_camera`、`pet_host_get_camera`、`pet_host_reset_camera`；HTTP 新增 `GET/POST /camera`、`POST /camera/reset`、`POST /blink`、`POST /gaze`，并在 `status` 中返回 `camera` 与 `blink`/`gaze_enabled` 状态；更新 `PetClient` 与 `tests/python_sdk_test.py`。
- **主 Agent**：收活检查 `git status`、编译 `build.bat` + `CMake`、运行 C++/Python 测试、离屏渲染眼珠与动画帧视觉验证、提交并推送。
2. B1/B2 并行;B3 依赖 B2 的头文件签名(已在上面钉死),可并行;全部并行,各建各的文件。
3. 主 Agent 收活:先 `build.bat all` 过编译,再跑 `tests/run_all.bat`,再起 sample 看窗口。
4. 合并后统一跑一遍,把失败原样退回给对应模型修;修不动就换更强的模型重做那一块。
