#include <pet/pet.h>
#include <cassert>
#include <cstring>
#include <cmath>
#include <cstdio>

int main() {
    pet_ctx* ctx = pet_create();
    assert(ctx);
    assert(pet_load(ctx, "work/fixture.petpack") == PET_OK);
    assert(pet_bone_count(ctx) == 2);
    assert(pet_mesh_count(ctx) == 1);
    assert(pet_clip_count(ctx) == 1);
    char name[PET_CLIP_NAME_MAX]{};
    float duration = 0;
    assert(pet_clip_info(ctx, 0, name, sizeof(name), &duration) == PET_OK);
    assert(std::strcmp(name, "idle") == 0);
    assert(duration >= 0.99f && duration <= 1.01f);
    assert(pet_play(ctx, "idle", 0, 1) == PET_OK);
    assert(pet_update(ctx, 0.5f) == PET_OK);
    int count = 0;
    const float* matrices = pet_bone_matrices(ctx, &count);
    assert(matrices && count == 2);
    for (int bone = 0; bone < count; ++bone) {
        for (int i = 0; i < 16; ++i) assert(std::isfinite(matrices[bone*16+i]));
        assert(std::fabs(matrices[bone*16+3]) < 1e-4f);
        assert(std::fabs(matrices[bone*16+7]) < 1e-4f);
        assert(std::fabs(matrices[bone*16+11]) < 1e-4f);
        assert(std::fabs(matrices[bone*16+15]-1) < 1e-4f);
    }
    assert(pet_update(ctx, 0.5f) == PET_OK);
    matrices = pet_bone_matrices(ctx, &count);
    assert(matrices && count == 2);
    for (int i = 0; i < 32; ++i) assert(std::isfinite(matrices[i]));
    // Verify look target rotates head bone without NaN/Inf.
    assert(pet_set_look_target(ctx, 0.5f, 0.1f, 1.0f) == PET_OK);
    matrices = pet_bone_matrices(ctx, &count);
    assert(matrices && count == 2);
    for (int i = 0; i < 32; ++i) assert(std::isfinite(matrices[i]));
    assert(pet_set_look_target(ctx, 0.0f, 0.0f, 0.0f) == PET_ERR_ARG);
    assert(pet_load(nullptr, "work/fixture.petpack") < 0);
    assert(pet_load(ctx, nullptr) < 0);
    assert(pet_play(ctx, "missing", 0, 1) < 0);
    assert(std::strlen(pet_last_error()) > 0);
    pet_destroy(ctx);
    assert(pet_bone_count(nullptr) < 0);
    assert(pet_update(nullptr, 0) < 0);
    assert(pet_bone_matrices(nullptr, &count) == nullptr);
    std::puts("core_test passed");
    return 0;
}
