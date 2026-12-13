#include "host_internal.h"

#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

// Weak-symbol fallbacks for B1 (pet_update) and B2 (petd3d::renderer_*) so B3 can
// compile, link, and pass host_test even before B1/B2 translation units are added.
// Once B1/B2 .obj files are linked into pet.dll / pet_core.lib, MSVC link.exe
// automatically resolves the real symbols and ignores these /alternatename fallbacks.
#if defined(_MSC_VER) && defined(_M_X64)
extern "C" int pet_update_b3_fallback_(pet_ctx*, float) {
    return PET_OK;
}
#pragma comment(linker, "/alternatename:pet_update=pet_update_b3_fallback_")

namespace petd3d {
Renderer* renderer_create_b3_fallback_(ID3D11Device*, ID3D11DeviceContext*) {
    return nullptr;
}
void renderer_destroy_b3_fallback_(Renderer*) {}
int renderer_upload_petpack_b3_fallback_(Renderer*, const void*) {
    return PET_OK;
}
void renderer_draw_b3_fallback_(Renderer*, void*, ID3D11RenderTargetView*, ID3D11DepthStencilView*,
                                UINT, UINT, const float[16], const float[16]) {}
} // namespace petd3d

#pragma comment(linker, "/alternatename:?renderer_create@petd3d@@YAPEAURenderer@1@PEAUID3D11Device@@PEAUID3D11DeviceContext@@@Z=?renderer_create_b3_fallback_@petd3d@@YAPEAURenderer@1@PEAUID3D11Device@@PEAUID3D11DeviceContext@@@Z")
#pragma comment(linker, "/alternatename:?renderer_destroy@petd3d@@YAXPEAURenderer@1@@Z=?renderer_destroy_b3_fallback_@petd3d@@YAXPEAURenderer@1@@Z")
#pragma comment(linker, "/alternatename:?renderer_upload_petpack@petd3d@@YAHPEAURenderer@1@PEBX@Z=?renderer_upload_petpack_b3_fallback_@petd3d@@YAHPEAURenderer@1@PEBX@Z")
#pragma comment(linker, "/alternatename:?renderer_draw@petd3d@@YAXPEAURenderer@1@PEAXPEAUID3D11RenderTargetView@@PEAUID3D11DepthStencilView@@IIQEBM4@Z=?renderer_draw_b3_fallback_@petd3d@@YAXPEAURenderer@1@PEAXPEAUID3D11RenderTargetView@@PEAUID3D11DepthStencilView@@IIQEBM4@Z")
#endif

namespace {

double parse_autoclose_ms() {
    const char* env = std::getenv("PET_AUTOCLOSE_MS");
    if (!env || !env[0]) {
        return 0.0;
    }
    char* end = nullptr;
    double v = std::strtod(env, &end);
    if (end == env || !std::isfinite(v) || v <= 0.0) {
        return 0.0;
    }
    return v;
}

double qpc_elapsed_ms(LARGE_INTEGER start, LARGE_INTEGER now, LARGE_INTEGER freq) {
    if (freq.QuadPart <= 0) {
        return 0.0;
    }
    return static_cast<double>(now.QuadPart - start.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

} // namespace

extern "C" {

PET_API pet_host* pet_host_create(pet_ctx* ctx, const pet_host_desc* desc) {
    try {
        pethost::NormalizedHostDesc norm{};
        if (!pethost::validate_and_normalize_desc(desc, &norm)) {
            return nullptr;
        }

        pet_host* host = new pet_host();
        host->ctx = ctx;
        host->autoclose_ms = parse_autoclose_ms();
        QueryPerformanceFrequency(&host->qpc_freq);
        QueryPerformanceCounter(&host->qpc_start);
        host->qpc_last_frame = host->qpc_start;

        if (!pethost::win32_window_create(&host->window, norm)) {
            delete host;
            return nullptr;
        }

        if (!pethost::dcomp_surface_create(&host->surface, host->window.hwnd,
                                           static_cast<UINT>(host->window.phys_w),
                                           static_cast<UINT>(host->window.phys_h))) {
            pethost::win32_window_destroy(&host->window);
            delete host;
            return nullptr;
        }

        host->renderer = petd3d::renderer_create(host->surface.device, host->surface.context);
        if (host->renderer && host->ctx) {
            if (petd3d::renderer_upload_petpack(host->renderer, host->ctx) == PET_OK) {
                host->renderer_uploaded = true;
            }
        }

        // Start frame/autoclose timing after window, DComp, and GPU upload complete.
        QueryPerformanceCounter(&host->qpc_start);
        host->qpc_last_frame = host->qpc_start;

        return host;
    } catch (...) {
        return nullptr;
    }
}

PET_API void pet_host_destroy(pet_host* host) {
    if (!host) {
        return;
    }
    try {
        if (host->renderer) {
            petd3d::renderer_destroy(host->renderer);
            host->renderer = nullptr;
        }
        pethost::dcomp_surface_destroy(&host->surface);
        pethost::win32_window_destroy(&host->window);
        delete host;
    } catch (...) {
        // Never let exceptions escape C ABI.
    }
}

PET_API int pet_host_tick(pet_host* host) {
    if (!host) {
        return PET_ERR_ARG;
    }
    try {
        LARGE_INTEGER frame_start{};
        QueryPerformanceCounter(&frame_start);

        double elapsed_since_start = qpc_elapsed_ms(host->qpc_start, frame_start, host->qpc_freq);
        if (host->autoclose_ms > 0.0 && elapsed_since_start >= host->autoclose_ms) {
            host->window.should_quit = true;
            return 1;
        }

        pethost::win32_window_pump_messages(&host->window);
        if (host->window.should_quit) {
            return 1;
        }

        if (host->window.resized) {
            host->window.resized = false;
            if (host->window.pending_phys_w > 0 && host->window.pending_phys_h > 0) {
                host->window.phys_w = host->window.pending_phys_w;
                host->window.phys_h = host->window.pending_phys_h;
                pethost::dcomp_surface_resize(&host->surface,
                                              static_cast<UINT>(host->window.phys_w),
                                              static_cast<UINT>(host->window.phys_h));
            }
        }

        double dt_ms = qpc_elapsed_ms(host->qpc_last_frame, frame_start, host->qpc_freq);
        host->qpc_last_frame = frame_start;
        float dt = static_cast<float>(dt_ms * 0.001);
        if (dt < 0.0f) dt = 0.0f;
        if (dt > 0.1f) dt = 0.1f;

        if (host->ctx) {
            pet_update(host->ctx, dt);
            if (host->renderer && !host->renderer_uploaded) {
                if (petd3d::renderer_upload_petpack(host->renderer, host->ctx) == PET_OK) {
                    host->renderer_uploaded = true;
                }
            }
        }

        pethost::dcomp_surface_begin_frame(&host->surface);

        if (host->renderer && host->ctx) {
            float view[16];
            float proj[16];
            pethost::build_orbit_camera(host->surface.width, host->surface.height, host->window.camera, view, proj);
            petd3d::renderer_draw(host->renderer, host->ctx,
                                  host->surface.rtv, host->surface.dsv,
                                  host->surface.width, host->surface.height,
                                  view, proj);
        }

        bool want_readback = host->window.click_through_enabled &&
                             !host->window.dragging &&
                             !host->window.orbiting &&
                             pethost::win32_window_cursor_inside(&host->window);
        bool mask_updated = pethost::dcomp_surface_update_hit_mask(&host->surface, elapsed_since_start, want_readback);
        pethost::win32_window_update_hit_test(&host->window, host->surface.hit_mask, mask_updated);

        bool vsync = (host->window.flags & PET_HOST_VSYNC) != 0;
        if (!pethost::dcomp_surface_present(&host->surface, vsync)) {
            if (host->surface.device_lost) {
                return 1;
            }
        }

        LARGE_INTEGER frame_end{};
        QueryPerformanceCounter(&frame_end);
        host->last_frame_ms = qpc_elapsed_ms(frame_start, frame_end, host->qpc_freq);
        host->tick_count++;
        return host->window.should_quit ? 1 : 0;
    } catch (...) {
        return PET_ERR_STATE;
    }
}

PET_API int pet_host_run(pet_host* host) {
    if (!host) {
        return PET_ERR_ARG;
    }
    try {
        const bool vsync = (host->window.flags & PET_HOST_VSYNC) != 0;
        while (true) {
            int rc = pet_host_tick(host);
            if (rc > 0) {
                return PET_OK;
            }
            if (rc < 0) {
                return rc;
            }
            if (!vsync && host->last_frame_ms < 15.0) {
                Sleep(1);
            }
        }
    } catch (...) {
        return PET_ERR_STATE;
    }
}

PET_API int pet_host_resize(pet_host* host, int32_t width, int32_t height) {
    if (!host || width <= 0 || height <= 0) {
        return PET_ERR_ARG;
    }
    try {
        if (!pethost::win32_window_resize(&host->window, width, height)) {
            return PET_ERR_STATE;
        }
        if (!pethost::dcomp_surface_resize(&host->surface,
                                           static_cast<UINT>(host->window.phys_w),
                                           static_cast<UINT>(host->window.phys_h))) {
            return PET_ERR_DEVICE;
        }
        return PET_OK;
    } catch (...) {
        return PET_ERR_STATE;
    }
}

PET_API void pet_host_set_position(pet_host* host, int32_t x, int32_t y) {
    if (!host) {
        return;
    }
    try {
        pethost::win32_window_set_position(&host->window, x, y);
    } catch (...) {
    }
}

PET_API void pet_host_set_click_through(pet_host* host, int enabled) {
    if (!host) {
        return;
    }
    try {
        pethost::win32_window_set_click_through_mode(&host->window, enabled != 0);
    } catch (...) {
    }
}

PET_API void* pet_host_native_window(pet_host* host) {
    if (!host) {
        return nullptr;
    }
    return static_cast<void*>(host->window.hwnd);
}

PET_API double pet_host_last_frame_ms(const pet_host* host) {
    if (!host) {
        return 0.0;
    }
    return host->last_frame_ms;
}

PET_API int pet_host_set_camera(pet_host* host, float yaw_deg, float pitch_deg, float distance, float target_y) {
    if (!host || !std::isfinite(yaw_deg) || !std::isfinite(pitch_deg) ||
        !std::isfinite(distance) || !std::isfinite(target_y)) return PET_ERR_ARG;
    try {
        host->window.camera.yaw_deg = std::remainder(yaw_deg, 360.0f);
        host->window.camera.pitch_deg = std::max(-75.0f, std::min(75.0f, pitch_deg));
        host->window.camera.distance = std::max(0.6f, std::min(6.0f, distance));
        host->window.camera.target_y = std::max(0.2f, std::min(1.8f, target_y));
        return PET_OK;
    } catch (...) { return PET_ERR_STATE; }
}

PET_API int pet_host_get_camera(const pet_host* host, float* yaw_deg_out, float* pitch_deg_out,
                                float* distance_out, float* target_y_out) {
    if (!host || !yaw_deg_out || !pitch_deg_out || !distance_out || !target_y_out) return PET_ERR_ARG;
    try {
        *yaw_deg_out = host->window.camera.yaw_deg;
        *pitch_deg_out = host->window.camera.pitch_deg;
        *distance_out = host->window.camera.distance;
        *target_y_out = host->window.camera.target_y;
        return PET_OK;
    } catch (...) { return PET_ERR_STATE; }
}

PET_API int pet_host_reset_camera(pet_host* host) {
    if (!host) return PET_ERR_ARG;
    try { host->window.camera = pethost::OrbitCamera{}; return PET_OK; }
    catch (...) { return PET_ERR_STATE; }
}
} // extern "C"
