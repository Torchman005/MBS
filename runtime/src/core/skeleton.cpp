#include "core_internal.h"
#include <algorithm>
#include <cmath>
#include <string_view>

namespace pet {

namespace {

bool same_name(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const char c = a[i] >= 'A' && a[i] <= 'Z' ? char(a[i] - 'A' + 'a') : a[i];
        if (c != b[i]) return false;
    }
    return true;
}

bool upper_eyelid_name(std::string_view stem) {
    // Match the driver itself, not its eyelash children.
    if (stem.size() != 12 || (!same_name(stem.substr(0, 5), "eyelf") &&
                              !same_name(stem.substr(0, 5), "eyert")) ||
        stem[5] < '0' || stem[5] > '9' || stem[6] < '0' || stem[6] > '9' ||
        !same_name(stem.substr(7), "joint")) return false;
    const int index = (stem[5] - '0') * 10 + (stem[6] - '0');
    return index >= 1 && index <= 5;
}

enum GazeAncestor : uint8_t { head = 1, neck = 2, spine = 4 };

uint8_t gaze_ancestors(const pet_ctx& ctx, int bone) {
    uint8_t mask = 0;
    for (int i = bone < 0 ? -1 : ctx.bones[bone].parent; i >= 0; i = ctx.bones[i].parent) {
        if (i == ctx.look_bone) mask |= head;
        if (i == ctx.neck_bone) mask |= neck;
        if (i == ctx.spine_bone) mask |= spine;
    }
    return mask;
}

constexpr float radians_per_degree = 0.01745329252f;

GazeAngles limited_turn(GazeAngles aim, float yaw_share, float pitch_share,
                        float yaw_limit, float pitch_limit) {
    const float y = yaw_limit * radians_per_degree, p = pitch_limit * radians_per_degree;
    return {std::clamp(aim.yaw * yaw_share, -y, y), std::clamp(aim.pitch * pitch_share, -p, p)};
}

void rotate_world(Mat4& world, GazeAngles angle) {
    if (angle.yaw == 0 && angle.pitch == 0) return;
    const float sy = std::sin(angle.yaw * 0.5f), cy = std::cos(angle.yaw * 0.5f);
    const float sx = std::sin(-angle.pitch * 0.5f), cx = std::cos(-angle.pitch * 0.5f);
    Pose turn;
    turn.r = {cy*sx, sy*cx, -sy*sx, cy*cx}; // world +Y yaw after world -X up-pitch
    Mat4 rotated = compose(turn) * world;
    // Keep the pivot fixed; descendants inherit this rotation through their parent.
    rotated.m[12] = world.m[12];
    rotated.m[13] = world.m[13];
    rotated.m[14] = world.m[14];
    world = rotated;
}

} // namespace

void prepare_skeleton(pet_ctx& ctx) {
    const size_t n = ctx.bones.size();
    ctx.pose.resize(n);
    ctx.outgoing_pose.resize(n);
    ctx.world.resize(n);
    ctx.skin.resize(n * 16);
    ctx.order.reserve(n);
    struct Match {
        std::string_view name;
        int& index;
        int rank = 0;
    };
    Match matches[] = {{"head", ctx.look_bone}, {"neck", ctx.neck_bone},
                       {"spine2", ctx.spine_bone}, {"eyelfjoint", ctx.eye_left_bone},
                       {"eyertjoint", ctx.eye_right_bone}};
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
        const std::string_view name = bone.name;
        const auto leaf = name.substr(name.find_last_of(":/|\\") + 1);
        const size_t separator = leaf.find_last_of('_');
        const size_t prefix_size = separator == std::string_view::npos ? 0 : separator + 1;
        const auto stem = leaf.substr(prefix_size);
        const int rank = prefix_size == 0 ? 3 : same_name(leaf.substr(0, prefix_size), "bip001_") ? 2 : 1;
        for (auto& match : matches) {
            if (rank > match.rank && same_name(stem, match.name)) {
                match.index = static_cast<int>(start);
                match.rank = rank;
                break;
            }
        }
        if (upper_eyelid_name(stem)) ctx.upper_eyelid_bones.push_back(start);
    }
    ctx.eye_left_ancestors = gaze_ancestors(ctx, ctx.eye_left_bone);
    ctx.eye_right_ancestors = gaze_ancestors(ctx, ctx.eye_right_bone);
}

void update_world(pet_ctx& ctx) {
    GazeAngles head_turn, neck_turn, spine_turn;
    if (ctx.gaze_enabled) {
        const bool head_only = ctx.immediate_gaze() && ctx.spine_bone < 0;
        if (ctx.look_bone >= 0)
            head_turn = limited_turn(ctx.gaze_body, head_only ? 1.0f : 0.50f,
                                     head_only ? 1.0f : 0.55f, 35, 22);
        if (ctx.neck_bone >= 0) neck_turn = limited_turn(ctx.gaze_body, 0.30f, 0.30f, 18, 12);
        if (ctx.spine_bone >= 0) spine_turn = limited_turn(ctx.gaze_body, 0.15f, 0.10f, 10, 6);
    }
    const bool blink = ctx.blink_weight > 0 && (ctx.gaze_enabled || !ctx.auto_blink);
    // Eyelid indices are sorted by file order, not by hierarchy traversal order.
    for (auto i : ctx.order) {
        const auto parent = ctx.bones[i].parent;
        const Mat4 local = compose(ctx.pose[i]);
        Mat4 w = parent < 0 ? local : ctx.world[parent] * local;
        const int bone = static_cast<int>(i);
        if (ctx.gaze_enabled) {
            if (bone == ctx.look_bone) rotate_world(w, head_turn);
            else if (bone == ctx.neck_bone) rotate_world(w, neck_turn);
            else if (bone == ctx.spine_bone) rotate_world(w, spine_turn);
            else if (bone == ctx.eye_left_bone || bone == ctx.eye_right_bone) {
                const auto ancestors = bone == ctx.eye_left_bone ? ctx.eye_left_ancestors : ctx.eye_right_ancestors;
                // Only cancel rotation this eye actually inherited from the body.
                GazeAngles residual = ctx.gaze_eyes;
                const auto subtract = [&](uint8_t flag, GazeAngles turn) {
                    if (ancestors & flag) { residual.yaw -= turn.yaw; residual.pitch -= turn.pitch; }
                };
                subtract(head, head_turn);
                subtract(neck, neck_turn);
                subtract(spine, spine_turn);
                rotate_world(w, limited_turn(residual, 1, 1, 22, 15));
            }
        }
        if (blink && std::binary_search(ctx.upper_eyelid_bones.begin(), ctx.upper_eyelid_bones.end(), i))
            rotate_world(w, {0, -14 * radians_per_degree * ctx.blink_weight});
        ctx.world[i] = w;
    }
}

} // namespace pet
