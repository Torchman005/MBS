#include "core_internal.h"
#include <cctype>

namespace pet {

static bool head_name(const std::string& name) {
    // Match Head or a namespaced head (e.g. Armature:Head).
    const auto pos = name.find_last_of(":/|_");
    const size_t start = pos == std::string::npos ? 0 : pos+1;
    if (name.size() - start != 4) return false;
    for (size_t i = 0; i < 4; ++i)
        if (std::tolower(static_cast<unsigned char>(name[start+i])) != "head"[i]) return false;
    return true;
}

void prepare_skeleton(pet_ctx& ctx) {
    const size_t n = ctx.bones.size();
    ctx.pose.resize(n);
    ctx.outgoing_pose.resize(n);
    ctx.world.resize(n);
    ctx.skin.resize(n * 16);
    ctx.order.reserve(n);
    // Walk parent chains iteratively so a deep hierarchy cannot exhaust the stack.
    enum Mark : uint8_t { unseen, visiting, finished };
    std::vector<Mark> marks(n, unseen);
    std::vector<uint32_t> chain;
    for (uint32_t start = 0; start < n; ++start) {
        int32_t i = static_cast<int32_t>(start);
        while (i != -1) {
            require(i >= 0 && size_t(i) < n, "SKEL parent out of range");
            if (marks[i] == finished) break;
            require(marks[i] != visiting, "cycle in SKEL hierarchy");
            marks[i] = visiting;
            chain.push_back(static_cast<uint32_t>(i));
            require(ctx.bones[i].parent >= -1, "invalid SKEL root parent");
            i = ctx.bones[i].parent;
        }
        while (!chain.empty()) {
            const uint32_t index = chain.back();
            marks[index] = finished;
            ctx.order.push_back(index);
            chain.pop_back();
        }
        Bone& bone = ctx.bones[start];
        Mat4 bind;
        require(inverse_affine(bone.inv_bind, bind), "invalid SKEL inverse bind");
        const Mat4 local = bone.parent < 0 ? bind : ctx.bones[bone.parent].inv_bind * bind;
        require(decompose(local, bone.rest), "invalid SKEL local transform");
        if (ctx.look_bone < 0 && head_name(bone.name)) ctx.look_bone = static_cast<int>(start);
    }
}

void update_world(pet_ctx& ctx) {
    for (auto i : ctx.order) {
        const auto parent = ctx.bones[i].parent;
        const Mat4 local = compose(ctx.pose[i]);
        Mat4 w = parent < 0 ? local : ctx.world[parent] * local;
        if (static_cast<int>(i) == ctx.look_bone) {
            Pose turn;
            turn.r = ctx.look_rotation;
            const Mat4 r_world = compose(turn);
            Mat4 w_rot = w;
            w_rot.m[12] = w_rot.m[13] = w_rot.m[14] = 0.0f;
            Mat4 turned = r_world * w_rot;
            turned.m[12] = w.m[12];
            turned.m[13] = w.m[13];
            turned.m[14] = w.m[14];
            w = turned;
        }
        ctx.world[i] = w;
    }
}

} // namespace pet
