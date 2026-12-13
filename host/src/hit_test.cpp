#include "host_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pethost {

bool validate_and_normalize_desc(const pet_host_desc* desc, NormalizedHostDesc* out) {
    if (!out) {
        return false;
    }
    NormalizedHostDesc norm{};
    if (!desc) {
        *out = norm;
        return true;
    }
    if (desc->struct_size != sizeof(pet_host_desc)) {
        return false;
    }
    if (desc->width < 0 || desc->height < 0) {
        return false;
    }
    if (!std::isfinite(desc->scale) || desc->scale < 0.0f) {
        return false;
    }

    norm.x = desc->x;
    norm.y = desc->y;
    norm.width = (desc->width == 0) ? kDefaultLogicalWidth : desc->width;
    norm.height = (desc->height == 0) ? kDefaultLogicalHeight : desc->height;
    norm.scale = (desc->scale == 0.0f) ? 1.0f : desc->scale;
    norm.flags = desc->flags;
    norm.parent_hwnd = desc->parent_hwnd;
    *out = norm;
    return true;
}

float dpi_scale_factor(uint32_t dpi) {
    uint32_t effective = (dpi == 0) ? kDefaultDpi : dpi;
    return static_cast<float>(effective) / static_cast<float>(kDefaultDpi);
}

int32_t logical_to_physical(int32_t logical_px, uint32_t dpi, float scale) {
    if (logical_px <= 0) {
        return 0;
    }
    uint32_t effective_dpi = (dpi == 0) ? kDefaultDpi : dpi;
    float effective_scale = (std::isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    double v = static_cast<double>(logical_px) * (static_cast<double>(effective_dpi) / 96.0)
               * static_cast<double>(effective_scale);
    long long rounded = std::llround(v);
    if (rounded < 1) {
        rounded = 1;
    }
    return static_cast<int32_t>(rounded);
}

int32_t physical_to_logical(int32_t physical_px, uint32_t dpi, float scale) {
    if (physical_px <= 0) {
        return 0;
    }
    uint32_t effective_dpi = (dpi == 0) ? kDefaultDpi : dpi;
    float effective_scale = (std::isfinite(scale) && scale > 0.0f) ? scale : 1.0f;
    double v = static_cast<double>(physical_px) * 96.0
               / (static_cast<double>(effective_dpi) * static_cast<double>(effective_scale));
    long long rounded = std::llround(v);
    if (rounded < 1) {
        rounded = 1;
    }
    return static_cast<int32_t>(rounded);
}

uint8_t sample_alpha_mask(const AlphaMask& mask, int32_t client_x, int32_t client_y,
                          int32_t client_w, int32_t client_h) {
    if (mask.width == 0 || mask.height == 0 || mask.alpha.size() < static_cast<size_t>(mask.width) * mask.height) {
        return 0;
    }
    if (client_w <= 0 || client_h <= 0) {
        return 0;
    }
    if (client_x < 0 || client_y < 0 || client_x >= client_w || client_y >= client_h) {
        return 0;
    }

    int64_t mx = (static_cast<int64_t>(client_x) * static_cast<int64_t>(mask.width)) / static_cast<int64_t>(client_w);
    int64_t my = (static_cast<int64_t>(client_y) * static_cast<int64_t>(mask.height)) / static_cast<int64_t>(client_h);
    if (mx >= static_cast<int64_t>(mask.width))  mx = static_cast<int64_t>(mask.width) - 1;
    if (my >= static_cast<int64_t>(mask.height)) my = static_cast<int64_t>(mask.height) - 1;

    return mask.alpha[static_cast<size_t>(my) * mask.width + static_cast<size_t>(mx)];
}

bool should_click_through(const AlphaMask& mask, int32_t client_x, int32_t client_y,
                          int32_t client_w, int32_t client_h, uint8_t threshold) {
    return sample_alpha_mask(mask, client_x, client_y, client_w, client_h) <= threshold;
}

void downsample_rgba_to_alpha_mask(const uint8_t* rgba_src, uint32_t src_w, uint32_t src_h,
                                   uint32_t src_row_pitch, uint32_t dst_w, uint32_t dst_h,
                                   AlphaMask* out_mask) {
    if (!out_mask) {
        return;
    }
    if (!rgba_src || src_w == 0 || src_h == 0 || dst_w == 0 || dst_h == 0 || src_row_pitch < src_w * 4u) {
        out_mask->width = 0;
        out_mask->height = 0;
        out_mask->alpha.clear();
        return;
    }

    out_mask->width = dst_w;
    out_mask->height = dst_h;
    out_mask->alpha.resize(static_cast<size_t>(dst_w) * dst_h);

    // Sample center pixel of each cell (fast, O(dst_w * dst_h), exact on uniform regions).
    for (uint32_t dy = 0; dy < dst_h; ++dy) {
        uint32_t sy = static_cast<uint32_t>((static_cast<uint64_t>(dy) * 2u + 1u) * src_h / (static_cast<uint64_t>(dst_h) * 2u));
        if (sy >= src_h) sy = src_h - 1;
        const uint8_t* row = rgba_src + static_cast<size_t>(sy) * src_row_pitch;
        uint8_t* out_row = out_mask->alpha.data() + static_cast<size_t>(dy) * dst_w;
        for (uint32_t dx = 0; dx < dst_w; ++dx) {
            uint32_t sx = static_cast<uint32_t>((static_cast<uint64_t>(dx) * 2u + 1u) * src_w / (static_cast<uint64_t>(dst_w) * 2u));
            if (sx >= src_w) sx = src_w - 1;
            out_row[dx] = row[static_cast<size_t>(sx) * 4u + 3u];
        }
    }
}

namespace {

void vec3_normalize(float v[3]) {
    float len = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (len > 1e-8f) {
        float inv = 1.0f / len;
        v[0] *= inv; v[1] *= inv; v[2] *= inv;
    }
}

void vec3_cross(const float a[3], const float b[3], float out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

float vec3_dot(const float a[3], const float b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

} // namespace

void build_default_camera(UINT w, UINT h, float view[16], float proj[16]) {
    // Right-handed column-major look-at matrix, camera looking at character center.
    const float eye[3]    = {0.0f, 0.95f, 2.4f};
    const float target[3] = {0.0f, 0.85f, 0.0f};
    const float up[3]     = {0.0f, 1.0f,  0.0f};

    float f[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]};
    vec3_normalize(f);
    float s[3];
    vec3_cross(f, up, s);
    vec3_normalize(s);
    float u[3];
    vec3_cross(s, f, u);

    std::memset(view, 0, sizeof(float) * 16);
    // Column 0
    view[0] = s[0];  view[1] = u[0];  view[2]  = -f[0]; view[3]  = 0.0f;
    // Column 1
    view[4] = s[1];  view[5] = u[1];  view[6]  = -f[1]; view[7]  = 0.0f;
    // Column 2
    view[8] = s[2];  view[9] = u[2];  view[10] = -f[2]; view[11] = 0.0f;
    // Column 3
    view[12] = -vec3_dot(s, eye);
    view[13] = -vec3_dot(u, eye);
    view[14] =  vec3_dot(f, eye);
    view[15] =  1.0f;

    // Right-handed column-major perspective projection, D3D clip Z in [0, 1].
    const float aspect = (h > 0) ? (static_cast<float>(w) / static_cast<float>(h)) : (500.0f / 700.0f);
    const float fov_y  = 40.0f * (3.14159265358979323846f / 180.0f);
    const float z_near = 0.1f;
    const float z_far  = 100.0f;
    const float y_scale = 1.0f / std::tan(fov_y * 0.5f);
    const float x_scale = y_scale / aspect;

    std::memset(proj, 0, sizeof(float) * 16);
    proj[0]  = x_scale;
    proj[5]  = y_scale;
    proj[10] = z_far / (z_near - z_far);
    proj[11] = -1.0f;
    proj[14] = (z_near * z_far) / (z_near - z_far);
}

void build_orbit_camera(UINT w, UINT h, const OrbitCamera& cam, float view[16], float proj[16]) {
    constexpr float kPi = 3.14159265358979323846f;
    const float yaw = std::atan2(std::sin(cam.yaw_deg * (kPi / 180.0f)), std::cos(cam.yaw_deg * (kPi / 180.0f)));
    const float pitch = std::max(-75.0f, std::min(75.0f, cam.pitch_deg)) * (kPi / 180.0f);
    const float distance = std::max(0.6f, std::min(6.0f, cam.distance));
    const float target_y = std::max(0.2f, std::min(1.8f, cam.target_y));
    const float horizontal = distance * std::cos(pitch);
    const float eye[3] = {horizontal * std::sin(yaw), target_y + distance * std::sin(pitch), horizontal * std::cos(yaw)};
    const float target[3] = {0.0f, target_y, 0.0f};
    const float up[3] = {0.0f, 1.0f, 0.0f};
    float f[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]};
    vec3_normalize(f);
    float s[3]; vec3_cross(f, up, s); vec3_normalize(s);
    float u[3]; vec3_cross(s, f, u);
    std::memset(view, 0, sizeof(float) * 16);
    view[0] = s[0]; view[1] = u[0]; view[2] = -f[0];
    view[4] = s[1]; view[5] = u[1]; view[6] = -f[1];
    view[8] = s[2]; view[9] = u[2]; view[10] = -f[2];
    view[12] = -vec3_dot(s, eye); view[13] = -vec3_dot(u, eye);
    view[14] = vec3_dot(f, eye); view[15] = 1.0f;
    const float aspect = (h > 0) ? static_cast<float>(w) / static_cast<float>(h) : (500.0f / 700.0f);
    const float fov_y = 40.0f * (kPi / 180.0f), z_near = 0.1f, z_far = 100.0f;
    const float y_scale = 1.0f / std::tan(fov_y * 0.5f);
    std::memset(proj, 0, sizeof(float) * 16);
    proj[0] = y_scale / aspect; proj[5] = y_scale;
    proj[10] = z_far / (z_near - z_far); proj[11] = -1.0f;
    proj[14] = (z_near * z_far) / (z_near - z_far);
}
} // namespace pethost
