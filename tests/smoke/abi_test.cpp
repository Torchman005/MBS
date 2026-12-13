// abi_test.cpp — 只验 C ABI 表面,不碰任何资产/动画逻辑。
//
// 只用 pet.h 里的函数:pet_abi_version / pet_version_str / pet_create / pet_destroy,
// 外加"NULL 入参必须返回负值"这一条 —— 它需要返回 int 的函数,所以拿
// pet_load / pet_update / pet_play / pet_clip_info / pet_set_speed / pet_set_look_target
// 传 NULL 上下文来验(只走参数校验分支,不读文件、不采样动画)。
//
// 编译(静态路,build.bat 产出的 build\pet_core.lib):
//   cl /nologo /std:c++17 /EHsc /O2 /W4 /MD /utf-8 /D_CRT_SECURE_NO_WARNINGS
//      /I runtime\include /Fe:build\abi_test.exe /Fo:build\obj\abi_test.obj
//      tests\smoke\abi_test.cpp /link build\pet_core.lib
//      d3d11.lib dxgi.lib dcomp.lib d3dcompiler.lib user32.lib gdi32.lib shell32.lib ole32.lib
// 编译(动态路,build\pet.lib + build\pet.dll):把 pet_core.lib 换成 pet.lib,并加 /DPET_DLL。
// tests\run_all.bat 在 build\abi_test.exe 不存在时会自动补编一次。
//
// 注意:build.bat 的 tests\*.cpp 通配收不到 tests\smoke\ 下的本文件,
// 所以 build.bat test 不会编它 —— 这条路径由 tests\run_all.bat 负责。

#include "pet/pet.h"

#include <stdio.h>

static int g_failed = 0;
static int g_checks = 0;

static void check(int ok, const char* what, long got)
{
    ++g_checks;
    if (ok) {
        printf("[abi] ok   %-46s (%ld)\n", what, got);
    } else {
        printf("[abi] FAIL %-46s (%ld)\n", what, got);
        g_failed = 1;
    }
}

/* 期望负值:每个函数只调用一次,结果同时用于判定和打印 */
static void check_negative(int rc, const char* what)
{
    check(rc < 0, what, (long)rc);
}

int main(void)
{
    /* 1. ABI 版本必须和编译期看到的一致 */
    const int abi = pet_abi_version();
    printf("[abi] pet_abi_version() = %d, 头文件 PET_ABI_VERSION = %d\n", abi, PET_ABI_VERSION);
    check(abi == PET_ABI_VERSION, "pet_abi_version() == PET_ABI_VERSION", (long)abi);

    /* 2. 版本串非空 */
    const char* ver = pet_version_str();
    printf("[abi] pet_version_str() = \"%s\"\n", ver ? ver : "(null)");
    check(ver != NULL && ver[0] != '\0', "pet_version_str() 非空", (long)(ver != NULL));

    /* 3. 创建 / 销毁;destroy(NULL) 不许崩 */
    pet_ctx* ctx = pet_create();
    check(ctx != NULL, "pet_create() 返回非 NULL", (long)(ctx != NULL));
    pet_destroy(ctx);
    pet_destroy(NULL);
    printf("[abi] ok   pet_destroy(ctx) / pet_destroy(NULL) 未崩\n");

    /* 4. NULL 上下文:必须返回负值,不许崩 */
    check_negative(pet_load(NULL, "work/fixture.petpack"), "pet_load(NULL, path) < 0");
    check_negative(pet_update(NULL, 0.0f), "pet_update(NULL, dt) < 0");
    check_negative(pet_play(NULL, "idle", 0.0f, 1), "pet_play(NULL, clip) < 0");
    check_negative(pet_clip_info(NULL, 0, NULL, 0, NULL), "pet_clip_info(NULL, ...) < 0");
    check_negative(pet_set_speed(NULL, 1.0f), "pet_set_speed(NULL, speed) < 0");
    check_negative(pet_set_look_target(NULL, 0.0f, 0.0f, 1.0f), "pet_set_look_target(NULL, ...) < 0");

    /* 5. 有效 ctx + NULL 路径:同样返回负值 */
    pet_ctx* ctx2 = pet_create();
    if (ctx2 != NULL) {
        check_negative(pet_load(ctx2, NULL), "pet_load(ctx, NULL) < 0");
        pet_destroy(ctx2);
    } else {
        printf("[abi] SKIP pet_load(ctx, NULL):pet_create() 失败\n");
    }

    printf("[abi] checks=%d\n", g_checks);
    if (g_failed) {
        printf("[abi] FAILED\n");
        return 1;
    }
    printf("[abi] all passed\n");
    return 0;
}
