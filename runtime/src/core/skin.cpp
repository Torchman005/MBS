#include "core_internal.h"

namespace pet {

void update_skin(pet_ctx& ctx) {
    // Preserve file indices, not traversal order: vertex joints index this palette.
    for (size_t i = 0; i < ctx.bones.size(); ++i) {
        const Mat4 skin = ctx.world[i] * ctx.bones[i].inv_bind;
        std::memcpy(ctx.skin.data() + 16*i, skin.m, sizeof(skin.m));
    }
}

} // namespace pet
