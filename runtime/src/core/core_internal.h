#pragma once

#include <pet/pet.h>
#include "pet_math.h"
#include <cstring>
#include <string>
#include <vector>

namespace pet {

struct Mesh {
    uint32_t flags = 0, matl = 0;
    std::vector<float> pos, nrm, uv, weights;
    std::vector<uint16_t> joints;
    std::vector<uint32_t> indices;
};
struct Texture {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
};
struct Material {
    int32_t tex = -1;
    float tint[4]{};
    uint8_t alpha_mode = 0;
};
struct Bone {
    std::string name;
    int32_t parent = -1;
    Mat4 inv_bind;
    Pose rest;
};

enum class Path : uint32_t { translation, rotation, scale };
enum class Interp : uint32_t { linear, step, cubic };
struct Channel {
    uint32_t bone = 0;
    Path path{};
    Interp interp{};
    std::vector<float> times;
    std::vector<Vec4> values; // cubic: (in, value, out) for each key
};
struct Clip {
    std::string name;
    float duration = 0;
    std::vector<Channel> channels;
};
struct Track {
    int clip = -1;
    double time = 0;
    bool loop = false;
};

struct GazeAngles {
    float yaw = 0, pitch = 0; // radians, positive to the right and up
};

// Internal failures are caught and translated by pet_load.
struct LoadError {
    PetStatus status;
    const char* message;
};
inline void require(bool ok, const char* message) {
    if (!ok) throw LoadError{PET_ERR_FORMAT, message};
}
struct Bytes {
    const uint8_t* data = nullptr;
    size_t size = 0;
    Bytes take(size_t n);
    template<class T> T read() {
        T value;
        const Bytes bytes = take(sizeof(value));
        std::memcpy(&value, bytes.data, sizeof(value));
        return value;
    }
};
struct Chunk {
    char tag[4];
    Bytes payload;
    bool is(const char (&name)[5]) const { return std::memcmp(tag, name, 4) == 0; }
};
std::vector<Chunk> read_chunks(Bytes file);
void decode_pack(pet_ctx& ctx, Bytes file);
void load_pack(pet_ctx& ctx, const char* path);
void prepare_skeleton(pet_ctx& ctx);
void update_world(pet_ctx& ctx);
void update_skin(pet_ctx& ctx);
void animate(pet_ctx& ctx, double dt);

} // namespace pet

struct pet_ctx {
    std::vector<pet::Mesh> meshes;
    std::vector<pet::Texture> textures;
    std::vector<pet::Material> materials;
    float unit_scale = 1, height_m = 0, facing_deg = 0;
    std::vector<pet::Bone> bones;
    std::vector<pet::Clip> clips;
    std::vector<uint32_t> order;
    std::vector<pet::Pose> pose, outgoing_pose;
    std::vector<pet::Mat4> world;
    std::vector<float> skin;
    pet::Track current, outgoing;
    double fade_time = 0, fade_duration = 0;
    float speed = 1;
    int look_bone = -1;
    int neck_bone = -1, spine_bone = -1;
    int eye_left_bone = -1, eye_right_bone = -1;
    uint8_t eye_left_ancestors = 0, eye_right_ancestors = 0;
    std::vector<uint32_t> upper_eyelid_bones;
    pet::GazeAngles gaze_target, gaze_body, gaze_eyes;
    bool gaze_enabled = true, auto_blink = true;
    float blink_weight = 0;
    uint32_t blink_rng = 0x4d425331u;
    double blink_time = 0, blink_interval = 0;

    bool immediate_gaze() const {
        return look_bone >= 0 && neck_bone < 0 && eye_left_bone < 0 && eye_right_bone < 0;
    }
    bool loaded = false;
};
