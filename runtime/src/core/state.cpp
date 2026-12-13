#include "core_internal.h"
#include <cmath>
#include <cstring>
#include <new>

namespace {
thread_local char error_text[256] = "";
void clear_error() { error_text[0] = '\0'; }
int fail(PetStatus status, const char* message) {
    std::strncpy(error_text, message, sizeof(error_text)-1);
    error_text[sizeof(error_text)-1] = '\0';
    return status;
}
template<class F> int guarded(F&& f) {
    try { const int result = f(); if (result == PET_OK) clear_error(); return result; }
    catch (const pet::LoadError& e) { return fail(e.status, e.message); }
    catch (const std::bad_alloc&) { return fail(PET_ERR_STATE, "out of memory"); }
    catch (...) { return fail(PET_ERR_STATE, "unexpected core failure"); }
}
}

extern "C" {
int pet_abi_version(void) { return PET_ABI_VERSION; }
const char* pet_version_str(void) { return "0.1.0"; }
const char* pet_last_error(void) { return error_text; }

pet_ctx* pet_create(void) {
    try { clear_error(); return new pet_ctx(); }
    catch (...) { fail(PET_ERR_STATE, "cannot allocate pet context"); return nullptr; }
}
void pet_destroy(pet_ctx* ctx) { try { delete ctx; } catch (...) {} }

int pet_load(pet_ctx* ctx, const char* path) {
    return guarded([&]() -> int {
        if (!ctx || !path || !*path) return fail(PET_ERR_ARG, "invalid pet_load argument");
        pet_ctx fresh;
        pet::load_pack(fresh, path);
        *ctx = std::move(fresh);
        return PET_OK;
    });
}
int pet_mesh_count(const pet_ctx* ctx) { return ctx ? static_cast<int>(ctx->meshes.size()) : fail(PET_ERR_ARG, "null pet context"); }
int pet_bone_count(const pet_ctx* ctx) { return ctx ? static_cast<int>(ctx->bones.size()) : fail(PET_ERR_ARG, "null pet context"); }
int pet_clip_count(const pet_ctx* ctx) { return ctx ? static_cast<int>(ctx->clips.size()) : fail(PET_ERR_ARG, "null pet context"); }
int pet_clip_info(const pet_ctx* ctx, int index, char* name_out, size_t cap, float* duration_out) {
    return guarded([&]() -> int {
        if (!ctx || index < 0 || size_t(index) >= ctx->clips.size() || !name_out || !cap || !duration_out)
            return fail(PET_ERR_ARG, "invalid pet_clip_info argument");
        const auto& clip = ctx->clips[index];
        if (clip.name.size() >= cap) return fail(PET_ERR_ARG, "clip name buffer too small");
        std::memcpy(name_out, clip.name.c_str(), clip.name.size()+1);
        *duration_out = clip.duration;
        return PET_OK;
    });
}

int pet_play(pet_ctx* ctx, const char* name, float fade_sec, int loop) {
    return guarded([&]() -> int {
        if (!ctx || !name || !std::isfinite(fade_sec) || fade_sec < 0 || (loop != 0 && loop != 1))
            return fail(PET_ERR_ARG, "invalid pet_play argument");
        if (!ctx->loaded) return fail(PET_ERR_STATE, "petpack is not loaded");
        int index = -1;
        for (size_t i = 0; i < ctx->clips.size(); ++i)
            if (ctx->clips[i].name == name) { index = static_cast<int>(i); break; }
        if (index < 0) return fail(PET_ERR_ARG, "clip not found");
        if (fade_sec > 0 && ctx->current.clip >= 0) {
            ctx->outgoing = ctx->current;
            ctx->outgoing_pose = ctx->pose;
            ctx->fade_time = 0;
            ctx->fade_duration = fade_sec;
        } else {
            ctx->fade_time = ctx->fade_duration = 0;
            ctx->outgoing = {};
        }
        ctx->current = {index, 0, loop != 0};
        pet::animate(*ctx, 0);
        return PET_OK;
    });
}

int pet_set_speed(pet_ctx* ctx, float speed) {
    return guarded([&]() -> int {
        if (!ctx || !std::isfinite(speed)) return fail(PET_ERR_ARG, "invalid pet_set_speed argument");
        ctx->speed = speed;
        return PET_OK;
    });
}
int pet_update(pet_ctx* ctx, float dt) {
    return guarded([&]() -> int {
        if (!ctx || !std::isfinite(dt) || dt < 0) return fail(PET_ERR_ARG, "invalid pet_update argument");
        if (!ctx->loaded) return fail(PET_ERR_STATE, "petpack is not loaded");
        pet::animate(*ctx, dt);
        return PET_OK;
    });
}
const float* pet_bone_matrices(const pet_ctx* ctx, int* count_out) {
    if (!ctx || !count_out) { fail(PET_ERR_ARG, "invalid pet_bone_matrices argument"); return nullptr; }
    clear_error();
    *count_out = static_cast<int>(ctx->bones.size());
    return ctx->skin.empty() ? nullptr : ctx->skin.data();
}
int pet_set_look_target(pet_ctx* ctx, float x, float y, float z) {
    return guarded([&]() -> int {
        if (!ctx || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
            return fail(PET_ERR_ARG, "invalid pet_set_look_target argument");
        // Double precision keeps the length finite and nonzero for the full float range.
        const double dx = x, dy = y, dz = z;
        const double length = std::sqrt(dx*dx + dy*dy + dz*dz);
        if (length == 0) return fail(PET_ERR_ARG, "look target must be nonzero");
        if (!ctx->loaded || (ctx->look_bone < 0 && ctx->neck_bone < 0 && ctx->spine_bone < 0 &&
                            ctx->eye_left_bone < 0 && ctx->eye_right_bone < 0))
            return fail(PET_ERR_STATE, "no look target bone is available");
        const double nx = dx / length, ny = dy / length, nz = dz / length;
        const double horizontal = std::hypot(nx, nz);
        ctx->gaze_target = {horizontal > 0 ? static_cast<float>(std::atan2(nx, nz)) : 0.0f,
                            static_cast<float>(std::atan2(ny, horizontal))};
        if (ctx->gaze_enabled && ctx->immediate_gaze()) ctx->gaze_body = ctx->gaze_target;
        pet::update_world(*ctx);
        pet::update_skin(*ctx);
        return PET_OK;
    });
}

int pet_set_blink(pet_ctx* ctx, float weight) {
    return guarded([&]() -> int {
        if (!ctx || !std::isfinite(weight) || weight > 1)
            return fail(PET_ERR_ARG, "invalid pet_set_blink argument");
        if (!ctx->loaded) return fail(PET_ERR_STATE, "petpack is not loaded");
        if (weight >= 0) {
            ctx->auto_blink = false;
            ctx->blink_weight = weight;
        } else if (!ctx->auto_blink) {
            ctx->auto_blink = true;
            ctx->blink_interval = 0;
            ctx->blink_weight = 0;
        }
        pet::update_world(*ctx);
        pet::update_skin(*ctx);
        return PET_OK;
    });
}

int pet_set_gaze_enabled(pet_ctx* ctx, int enabled) {
    return guarded([&]() -> int {
        if (!ctx || (enabled != 0 && enabled != 1))
            return fail(PET_ERR_ARG, "invalid pet_set_gaze_enabled argument");
        if (!ctx->loaded) return fail(PET_ERR_STATE, "petpack is not loaded");
        if (ctx->gaze_enabled == (enabled != 0)) return PET_OK;
        ctx->gaze_enabled = enabled != 0;
        ctx->gaze_body = ctx->gaze_enabled && ctx->immediate_gaze() ? ctx->gaze_target : pet::GazeAngles{};
        ctx->gaze_eyes = {};
        if (ctx->auto_blink) {
            ctx->blink_interval = 0;
            ctx->blink_weight = 0;
        }
        pet::update_world(*ctx);
        pet::update_skin(*ctx);
        return PET_OK;
    });
}
} // extern "C"
