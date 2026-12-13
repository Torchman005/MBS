/* pet.h — 桌宠模块唯一公开接口(C ABI,可嵌入任何语言/引擎)
 *
 * 设计约束:
 *  - 只暴露 C 类型:不出现 STL、异常、COM、Win32 句柄以外的类型。
 *  - 句柄不透明,版本号单调递增;调用方先查 pet_abi_version()。
 *  - 所有函数返回 int:0 成功,负数为错(见 PetStatus),不做异常穿透。
 *  - 分层:core(资产+骨骼+动画+状态机) → host(窗口+D3D11 渲染)。
 *    宿主只要 core 就自己画;要现成窗口就再加 host。
 */
#ifndef PET_H
#define PET_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && defined(PET_DLL)
#  ifdef PET_DLL_EXPORT
#    define PET_API __declspec(dllexport)
#  else
#    define PET_API __declspec(dllimport)
#  endif
#else
#  define PET_API
#endif

#define PET_ABI_VERSION 1
#define PET_CLIP_NAME_MAX 64

typedef enum PetStatus {
    PET_OK = 0,
    PET_ERR_ARG = -1,
    PET_ERR_IO = -2,
    PET_ERR_FORMAT = -3,
    PET_ERR_DEVICE = -4,
    PET_ERR_STATE = -5,
    PET_ERR_UNSUPPORTED = -6,
} PetStatus;

typedef struct pet_ctx pet_ctx; /* core:资产 + 骨骼 + 动画 + 状态机 */
typedef struct pet_host pet_host; /* host:窗口 + 交换链 + 渲染 */

/* 运行时信息 ---------------------------------------------------------- */
PET_API int pet_abi_version(void);      /* == PET_ABI_VERSION */
PET_API const char* pet_version_str(void); /* "0.1.0" */
PET_API const char* pet_last_error(void);  /* 线程局部,最近一次失败的说明 */

/* core ---------------------------------------------------------------- */
PET_API pet_ctx* pet_create(void);
PET_API void pet_destroy(pet_ctx*);

/* 读 .petpack;失败返回负值,细节见 pet_last_error() */
PET_API int pet_load(pet_ctx*, const char* path);

PET_API int pet_mesh_count(const pet_ctx*);
PET_API int pet_bone_count(const pet_ctx*);
PET_API int pet_clip_count(const pet_ctx*);
PET_API int pet_clip_info(const pet_ctx*, int index, char* name_out, size_t name_cap, float* duration_out);

/* 动画与状态 ---------------------------------------------------------- */
/* clip 名来自 pet_clip_info;fade_sec>0 时与当前 clip 交叉淡入 */
PET_API int pet_play(pet_ctx*, const char* clip, float fade_sec, int loop);
PET_API int pet_set_speed(pet_ctx*, float speed); /* 1.0 = 原速 */
/* 推进 dt 秒:采样动画、算世界矩阵、刷骨矩阵 */
PET_API int pet_update(pet_ctx*, float dt);
/* 骨矩阵(column-major 4x4,共 count*16 个 float),给自绘宿主用 */
PET_API const float* pet_bone_matrices(const pet_ctx*, int* count_out);

/* 面部/视线朝向:单位向量,宿主拖拽时用 */
PET_API int pet_set_look_target(pet_ctx*, float x, float y, float z);
/* 眨眼控制: weight in [0,1] 为手动闭眼程度; weight < 0 恢复自动自然眨眼 */
PET_API int pet_set_blink(pet_ctx*, float weight);
/* 视线与自动眨眼总开关: enabled=1 开启(默认), 0 关闭 */
PET_API int pet_set_gaze_enabled(pet_ctx*, int enabled);

/* host ---------------------------------------------------------------- */
typedef struct pet_host_desc {
    uint32_t struct_size;   /* = sizeof(pet_host_desc) */
    int32_t x, y;           /* 初始屏幕坐标,-1 表示居中 */
    int32_t width, height;  /* 逻辑像素,0 用默认 500x700 */
    float scale;            /* 渲染缩放,0 用 1.0(DPI 由 host 自己算) */
    uint32_t flags;         /* PET_HOST_TOPMOST | PET_HOST_CLICK_THROUGH_DEFAULT | ... */
    void* parent_hwnd;      /* 非空则嵌进宿主窗口,不建顶层窗口 */
} pet_host_desc;

enum {
    PET_HOST_TOPMOST = 1u << 0,
    PET_HOST_CLICK_THROUGH_DEFAULT = 1u << 1, /* 透明像素穿透(默认开) */
    PET_HOST_NO_TASKBAR = 1u << 2,
    PET_HOST_VSYNC = 1u << 3,
};

/* 起窗口 + D3D11 + DComp,内部接管渲染。失败返回 NULL。 */
PET_API pet_host* pet_host_create(pet_ctx*, const pet_host_desc*);
PET_API void pet_host_destroy(pet_host*);
/* 驱动一帧(自己渲染、自己呈现)。返回 0 继续,1 表示用户要求退出(ESC/关窗)。 */
PET_API int pet_host_tick(pet_host*);
/* 阻塞跑消息循环直到退出,内部每帧调用 pet_host_tick。 */
PET_API int pet_host_run(pet_host*);
PET_API int pet_host_resize(pet_host*, int32_t width, int32_t height);
PET_API void pet_host_set_position(pet_host*, int32_t x, int32_t y);
PET_API void pet_host_set_click_through(pet_host*, int enabled);
PET_API void* pet_host_native_window(pet_host*); /* HWND,给宿主挂菜单/托盘 */
PET_API double pet_host_last_frame_ms(const pet_host*);
/* 轨道相机控制(鼠标左键拖拽旋转视角、滚轮缩放、双击复位,右键拖拽移动窗口) */
PET_API int pet_host_set_camera(pet_host*, float yaw_deg, float pitch_deg, float distance, float target_y);
PET_API int pet_host_get_camera(const pet_host*, float* yaw_deg_out, float* pitch_deg_out, float* distance_out, float* target_y_out);
PET_API int pet_host_reset_camera(pet_host*);

#ifdef __cplusplus
}
#endif
#endif /* PET_H */
