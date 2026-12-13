#ifndef PET_HOST_INTERNAL_H
#define PET_HOST_INTERNAL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <dcomp.h>

#include <cstdint>
#include <vector>

#include "pet/pet.h"

#if defined(__has_include)
#  if __has_include("render/renderer.h")
#    include "render/renderer.h"
#  endif
#endif

namespace petd3d {
struct Renderer;
Renderer* renderer_create(ID3D11Device*, ID3D11DeviceContext*);
void renderer_destroy(Renderer*);
int  renderer_upload_petpack(Renderer*, const void* pet_ctx);
void renderer_draw(Renderer*, void* pet_ctx, ID3D11RenderTargetView*, ID3D11DepthStencilView*,
                   UINT w, UINT h, const float view[16], const float proj[16]);
}

namespace pethost {

constexpr int32_t  kDefaultLogicalWidth  = 500;
constexpr int32_t  kDefaultLogicalHeight = 700;
constexpr uint8_t  kDefaultAlphaThreshold = 8;
constexpr uint32_t kHitMaskWidth  = 64;
constexpr uint32_t kHitMaskHeight = 64;
constexpr uint32_t kDefaultDpi    = 96;

struct NormalizedHostDesc {
    int32_t  x = -1;
    int32_t  y = -1;
    int32_t  width = kDefaultLogicalWidth;
    int32_t  height = kDefaultLogicalHeight;
    float    scale = 1.0f;
    uint32_t flags = PET_HOST_TOPMOST | PET_HOST_CLICK_THROUGH_DEFAULT | PET_HOST_NO_TASKBAR | PET_HOST_VSYNC;
    void*    parent_hwnd = nullptr;
};

struct AlphaMask {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> alpha;
};

// Pure helper functions (windowless, unit-testable)
bool validate_and_normalize_desc(const pet_host_desc* desc, NormalizedHostDesc* out);
float dpi_scale_factor(uint32_t dpi);
int32_t logical_to_physical(int32_t logical_px, uint32_t dpi, float scale = 1.0f);
int32_t physical_to_logical(int32_t physical_px, uint32_t dpi, float scale = 1.0f);

uint8_t sample_alpha_mask(const AlphaMask& mask, int32_t client_x, int32_t client_y,
                          int32_t client_w, int32_t client_h);
bool should_click_through(const AlphaMask& mask, int32_t client_x, int32_t client_y,
                          int32_t client_w, int32_t client_h,
                          uint8_t threshold = kDefaultAlphaThreshold);
void downsample_rgba_to_alpha_mask(const uint8_t* rgba_src, uint32_t src_w, uint32_t src_h,
                                   uint32_t src_row_pitch, uint32_t dst_w, uint32_t dst_h,
                                   AlphaMask* out_mask);
void build_default_camera(UINT w, UINT h, float view[16], float proj[16]);
struct OrbitCamera {
    float yaw_deg = 0.0f;
    float pitch_deg = 2.4f;
    float distance = 2.4f;
    float target_y = 0.90f;
};
void build_orbit_camera(UINT w, UINT h, const OrbitCamera& cam, float view[16], float proj[16]);


// Win32 transparent borderless window
struct Win32PetWindow {
    HWND     hwnd = nullptr;
    HWND     parent_hwnd = nullptr;
    int32_t  logical_w = kDefaultLogicalWidth;
    int32_t  logical_h = kDefaultLogicalHeight;
    int32_t  phys_w = kDefaultLogicalWidth;
    int32_t  phys_h = kDefaultLogicalHeight;
    int32_t  pos_x = -1;
    int32_t  pos_y = -1;
    uint32_t dpi = kDefaultDpi;
    float    scale = 1.0f;
    uint32_t flags = 0;

    bool  click_through_enabled = true;
    bool  current_ws_ex_transparent = false;
    bool  dragging = false;
    bool  orbiting = false;
    POINT orbit_start_cursor = {0, 0};
    float orbit_start_yaw = 0.0f;
    float orbit_start_pitch = 2.4f;
    OrbitCamera camera;
    POINT drag_start_cursor_screen = {0, 0};
    POINT drag_start_window_pos = {0, 0};
    POINT last_polled_cursor = {-999999, -999999};

    bool  should_quit = false;
    bool  resized = false;
    int32_t pending_phys_w = 0;
    int32_t pending_phys_h = 0;
};

bool win32_window_create(Win32PetWindow* win, const NormalizedHostDesc& desc);
void win32_window_destroy(Win32PetWindow* win);
void win32_window_pump_messages(Win32PetWindow* win);
bool win32_window_resize(Win32PetWindow* win, int32_t logical_w, int32_t logical_h);
void win32_window_set_position(Win32PetWindow* win, int32_t x, int32_t y);
void win32_window_set_click_through_mode(Win32PetWindow* win, bool enabled);
void win32_window_update_hit_test(Win32PetWindow* win, const AlphaMask& mask, bool mask_updated);
bool win32_window_cursor_inside(const Win32PetWindow* win);

// DirectComposition + D3D11 + DXGI SwapChain surface
struct DCompSurface {
    ID3D11Device*            device = nullptr;
    ID3D11DeviceContext*     context = nullptr;
    IDXGIDevice*             dxgi_device = nullptr;
    IDXGISwapChain1*         swapchain = nullptr;
    ID3D11RenderTargetView*  rtv = nullptr;
    ID3D11Texture2D*         depth_tex = nullptr;
    ID3D11DepthStencilView*  dsv = nullptr;
    IDCompositionDevice*     dcomp_device = nullptr;
    IDCompositionTarget*     dcomp_target = nullptr;
    IDCompositionVisual*     dcomp_visual = nullptr;

    // Ping-pong staging textures for non-blocking low-res (64x64) CPU alpha mask readback.
    // Trade-off: B2's renderer interface does not expose a CPU alpha mask callback, so B3
    // copies the backbuffer into a 2-slot staging ring at <=15 Hz only when the cursor is
    // over the window (or on initial frame), mapping with D3D11_MAP_FLAG_DO_NOT_WAIT to
    // avoid GPU stalls and downsampling to a 64x64 AlphaMask.
    ID3D11Texture2D* staging[2] = {nullptr, nullptr};
    int              staging_write_idx = 0;
    bool             staging_pending[2] = {false, false};
    double           last_readback_ms = -1000.0;
    bool             mask_initialized = false;

    UINT      width = 0;
    UINT      height = 0;
    bool      is_warp = false;
    bool      device_lost = false;
    uint64_t  frame_count = 0;
    AlphaMask hit_mask;
};

bool dcomp_surface_create(DCompSurface* surf, HWND hwnd, UINT width, UINT height);
void dcomp_surface_destroy(DCompSurface* surf);
bool dcomp_surface_resize(DCompSurface* surf, UINT width, UINT height);
void dcomp_surface_begin_frame(DCompSurface* surf);
// Returns true if hit_mask was refreshed on this frame.
bool dcomp_surface_update_hit_mask(DCompSurface* surf, double now_ms, bool want_readback);
bool dcomp_surface_present(DCompSurface* surf, bool vsync);

} // namespace pethost

struct pet_host {
    pet_ctx*               ctx = nullptr;
    pethost::Win32PetWindow window;
    pethost::DCompSurface   surface;
    petd3d::Renderer*      renderer = nullptr;
    bool                   renderer_uploaded = false;

    LARGE_INTEGER qpc_freq = {};
    LARGE_INTEGER qpc_start = {};
    LARGE_INTEGER qpc_last_frame = {};
    double        last_frame_ms = 0.0;
    double        autoclose_ms = 0.0;
    uint64_t      tick_count = 0;
};

#endif // PET_HOST_INTERNAL_H
