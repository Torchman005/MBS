#include <stdio.h>
#include <stdlib.h>
#include "pet/pet.h"

int main(int argc, char** argv) {
    const char* pack_path = (argc > 1 && argv[1] && argv[1][0]) ? argv[1] : "work/jsspsi.petpack";
    pet_ctx* ctx = pet_create();
    if (!ctx) {
        fprintf(stderr, "[sample] pet_create failed\n");
        return 1;
    }
    int rc = pet_load(ctx, pack_path);
    if (rc != PET_OK) {
        fprintf(stderr, "[sample] pet_load(%s) failed: %d (%s)\n", pack_path, rc, pet_last_error());
        pet_destroy(ctx);
        return 1;
    }
    printf("[sample] loaded %s: bones=%d meshes=%d clips=%d\n",
           pack_path, pet_bone_count(ctx), pet_mesh_count(ctx), pet_clip_count(ctx));

    if (pet_clip_count(ctx) > 0) {
        char name[PET_CLIP_NAME_MAX] = {0};
        float dur = 0.0f;
        if (pet_clip_info(ctx, 0, name, sizeof(name), &dur) == PET_OK) {
            pet_play(ctx, name, 0.2f, 1);
            printf("[sample] playing clip '%s' (%.2fs)\n", name, dur);
        }
    }

    pet_host_desc desc;
    desc.struct_size = (uint32_t)sizeof(desc);
    desc.x = -1;
    desc.y = -1;
    desc.width = 500;
    desc.height = 700;
    desc.scale = 1.0f;
    desc.flags = PET_HOST_TOPMOST | PET_HOST_CLICK_THROUGH_DEFAULT | PET_HOST_NO_TASKBAR | PET_HOST_VSYNC;
    desc.parent_hwnd = NULL;

    pet_host* host = pet_host_create(ctx, &desc);
    if (!host) {
        fprintf(stderr, "[sample] pet_host_create failed\n");
        pet_destroy(ctx);
        return 1;
    }

    rc = pet_host_run(host);
    printf("[sample] exited rc=%d last_frame_ms=%.2f\n", rc, pet_host_last_frame_ms(host));
    pet_host_destroy(host);
    pet_destroy(ctx);
    return rc == PET_OK ? 0 : 1;
}
