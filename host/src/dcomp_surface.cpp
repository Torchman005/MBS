#include "host_internal.h"

#include <cstdio>

namespace pethost {

namespace {

template <typename T>
void safe_release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

void release_size_dependent_resources(DCompSurface* surf) {
    if (!surf) return;
    if (surf->context) {
        surf->context->OMSetRenderTargets(0, nullptr, nullptr);
        surf->context->Flush();
    }
    safe_release(surf->rtv);
    safe_release(surf->dsv);
    safe_release(surf->depth_tex);
    safe_release(surf->staging[0]);
    safe_release(surf->staging[1]);
    surf->staging_pending[0] = false;
    surf->staging_pending[1] = false;
    surf->staging_write_idx = 0;
}

bool create_size_dependent_resources(DCompSurface* surf, UINT width, UINT height) {
    if (!surf || !surf->device || !surf->swapchain || width == 0 || height == 0) {
        return false;
    }

    ID3D11Texture2D* backbuffer = nullptr;
    HRESULT hr = surf->swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backbuffer));
    if (FAILED(hr) || !backbuffer) {
        return false;
    }

    hr = surf->device->CreateRenderTargetView(backbuffer, nullptr, &surf->rtv);
    backbuffer->Release();
    if (FAILED(hr)) {
        return false;
    }

    D3D11_TEXTURE2D_DESC depth_desc{};
    depth_desc.Width = width;
    depth_desc.Height = height;
    depth_desc.MipLevels = 1;
    depth_desc.ArraySize = 1;
    depth_desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    depth_desc.SampleDesc.Count = 1;
    depth_desc.SampleDesc.Quality = 0;
    depth_desc.Usage = D3D11_USAGE_DEFAULT;
    depth_desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;

    hr = surf->device->CreateTexture2D(&depth_desc, nullptr, &surf->depth_tex);
    if (FAILED(hr)) {
        release_size_dependent_resources(surf);
        return false;
    }

    hr = surf->device->CreateDepthStencilView(surf->depth_tex, nullptr, &surf->dsv);
    if (FAILED(hr)) {
        release_size_dependent_resources(surf);
        return false;
    }

    // Create 2 ping-pong staging textures for non-blocking alpha mask readback.
    D3D11_TEXTURE2D_DESC stg_desc{};
    stg_desc.Width = width;
    stg_desc.Height = height;
    stg_desc.MipLevels = 1;
    stg_desc.ArraySize = 1;
    stg_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    stg_desc.SampleDesc.Count = 1;
    stg_desc.SampleDesc.Quality = 0;
    stg_desc.Usage = D3D11_USAGE_STAGING;
    stg_desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

    for (int i = 0; i < 2; ++i) {
        hr = surf->device->CreateTexture2D(&stg_desc, nullptr, &surf->staging[i]);
        if (FAILED(hr)) {
            // Non-fatal: hit-test will fall back to transparent if staging creation fails.
            safe_release(surf->staging[i]);
        }
    }

    surf->width = width;
    surf->height = height;
    surf->mask_initialized = false;
    return true;
}

} // namespace

bool dcomp_surface_create(DCompSurface* surf, HWND hwnd, UINT width, UINT height) {
    if (!surf || !hwnd || width == 0 || height == 0) {
        return false;
    }

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL achieved = D3D_FEATURE_LEVEL_11_0;
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
        levels, static_cast<UINT>(sizeof(levels) / sizeof(levels[0])),
        D3D11_SDK_VERSION, &surf->device, &achieved, &surf->context);
    surf->is_warp = false;

    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
            levels, static_cast<UINT>(sizeof(levels) / sizeof(levels[0])),
            D3D11_SDK_VERSION, &surf->device, &achieved, &surf->context);
        surf->is_warp = true;
    }
    if (FAILED(hr) || !surf->device || !surf->context) {
        std::fprintf(stderr, "[pet_host] D3D11CreateDevice failed (hr=0x%08X)\n", static_cast<unsigned>(hr));
        dcomp_surface_destroy(surf);
        return false;
    }
    std::fprintf(stdout, "[pet_host] D3D11 device created (%s, FL=0x%X)\n",
                 surf->is_warp ? "WARP" : "HARDWARE", static_cast<unsigned>(achieved));

    hr = surf->device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&surf->dxgi_device));
    if (FAILED(hr) || !surf->dxgi_device) {
        dcomp_surface_destroy(surf);
        return false;
    }

    IDXGIAdapter* adapter = nullptr;
    hr = surf->dxgi_device->GetAdapter(&adapter);
    if (FAILED(hr) || !adapter) {
        dcomp_surface_destroy(surf);
        return false;
    }

    IDXGIFactory2* factory = nullptr;
    hr = adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory));
    adapter->Release();
    if (FAILED(hr) || !factory) {
        dcomp_surface_destroy(surf);
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 sc_desc{};
    sc_desc.Width = width;
    sc_desc.Height = height;
    sc_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sc_desc.SampleDesc.Count = 1;
    sc_desc.SampleDesc.Quality = 0;
    sc_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc_desc.BufferCount = 2;
    sc_desc.Scaling = DXGI_SCALING_STRETCH;
    sc_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    sc_desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    hr = factory->CreateSwapChainForComposition(surf->dxgi_device, &sc_desc, nullptr, &surf->swapchain);
    factory->Release();
    if (FAILED(hr) || !surf->swapchain) {
        std::fprintf(stderr, "[pet_host] CreateSwapChainForComposition failed (hr=0x%08X)\n", static_cast<unsigned>(hr));
        dcomp_surface_destroy(surf);
        return false;
    }
    std::fprintf(stdout, "[pet_host] DXGI swapchain created (%ux%u, BGRA8, PREMULTIPLIED)\n", width, height);

    hr = DCompositionCreateDevice(surf->dxgi_device, __uuidof(IDCompositionDevice),
                                  reinterpret_cast<void**>(&surf->dcomp_device));
    if (FAILED(hr) || !surf->dcomp_device) {
        std::fprintf(stderr, "[pet_host] DCompositionCreateDevice failed (hr=0x%08X)\n", static_cast<unsigned>(hr));
        dcomp_surface_destroy(surf);
        return false;
    }

    hr = surf->dcomp_device->CreateTargetForHwnd(hwnd, TRUE, &surf->dcomp_target);
    if (FAILED(hr) || !surf->dcomp_target) {
        std::fprintf(stderr, "[pet_host] CreateTargetForHwnd failed (hr=0x%08X)\n", static_cast<unsigned>(hr));
        dcomp_surface_destroy(surf);
        return false;
    }

    hr = surf->dcomp_device->CreateVisual(&surf->dcomp_visual);
    if (FAILED(hr) || !surf->dcomp_visual) {
        std::fprintf(stderr, "[pet_host] CreateVisual failed (hr=0x%08X)\n", static_cast<unsigned>(hr));
        dcomp_surface_destroy(surf);
        return false;
    }

    hr = surf->dcomp_visual->SetContent(surf->swapchain);
    if (FAILED(hr)) {
        dcomp_surface_destroy(surf);
        return false;
    }
    hr = surf->dcomp_target->SetRoot(surf->dcomp_visual);
    if (FAILED(hr)) {
        dcomp_surface_destroy(surf);
        return false;
    }
    hr = surf->dcomp_device->Commit();
    if (FAILED(hr)) {
        dcomp_surface_destroy(surf);
        return false;
    }
    std::fprintf(stdout, "[pet_host] DirectComposition target+visual committed\n");
    std::fflush(stdout);

    if (!create_size_dependent_resources(surf, width, height)) {
        dcomp_surface_destroy(surf);
        return false;
    }

    surf->device_lost = false;
    surf->frame_count = 0;
    return true;
}

void dcomp_surface_destroy(DCompSurface* surf) {
    if (!surf) return;
    release_size_dependent_resources(surf);
    safe_release(surf->dcomp_visual);
    safe_release(surf->dcomp_target);
    safe_release(surf->dcomp_device);
    safe_release(surf->swapchain);
    safe_release(surf->dxgi_device);
    safe_release(surf->context);
    safe_release(surf->device);
    surf->width = 0;
    surf->height = 0;
    surf->hit_mask.alpha.clear();
    surf->hit_mask.width = 0;
    surf->hit_mask.height = 0;
}

bool dcomp_surface_resize(DCompSurface* surf, UINT width, UINT height) {
    if (!surf || !surf->swapchain || width == 0 || height == 0) {
        return false;
    }
    if (width == surf->width && height == surf->height) {
        return true;
    }
    release_size_dependent_resources(surf);
    HRESULT hr = surf->swapchain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) {
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            surf->device_lost = true;
        }
        return false;
    }
    if (!create_size_dependent_resources(surf, width, height)) {
        return false;
    }
    if (surf->dcomp_device) {
        surf->dcomp_device->Commit();
    }
    return true;
}

void dcomp_surface_begin_frame(DCompSurface* surf) {
    if (!surf || !surf->context || !surf->rtv || !surf->dsv) {
        return;
    }
    const float clear_rgba[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    surf->context->ClearRenderTargetView(surf->rtv, clear_rgba);
    surf->context->ClearDepthStencilView(surf->dsv, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 1.0f, 0);
    surf->context->OMSetRenderTargets(1, &surf->rtv, surf->dsv);

    D3D11_VIEWPORT vp{};
    vp.TopLeftX = 0.0f;
    vp.TopLeftY = 0.0f;
    vp.Width = static_cast<float>(surf->width);
    vp.Height = static_cast<float>(surf->height);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    surf->context->RSSetViewports(1, &vp);
}

bool dcomp_surface_update_hit_mask(DCompSurface* surf, double now_ms, bool want_readback) {
    if (!surf || !surf->context || !surf->swapchain || !surf->staging[0] || !surf->staging[1]) {
        return false;
    }

    bool mask_updated = false;

    // 1. Try non-blocking read of the older staging slot if a copy is pending.
    int read_idx = 1 - surf->staging_write_idx;
    if (surf->staging_pending[read_idx]) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        HRESULT hr = surf->context->Map(surf->staging[read_idx], 0, D3D11_MAP_READ,
                                        D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (SUCCEEDED(hr) && mapped.pData) {
            downsample_rgba_to_alpha_mask(
                static_cast<const uint8_t*>(mapped.pData),
                surf->width, surf->height, mapped.RowPitch,
                kHitMaskWidth, kHitMaskHeight, &surf->hit_mask);
            surf->context->Unmap(surf->staging[read_idx], 0);
            surf->staging_pending[read_idx] = false;
            surf->mask_initialized = true;
            mask_updated = true;
        }
        // If DXGI_ERROR_WAS_STILL_DRAWING, skip without stalling and retry on a later frame.
    }

    // 2. Throttle new GPU->CPU copies to at most ~15 Hz (66 ms), and only when needed.
    constexpr double kReadbackIntervalMs = 66.0;
    bool need_copy = (!surf->mask_initialized) || (want_readback && (now_ms - surf->last_readback_ms >= kReadbackIntervalMs));
    if (need_copy && !surf->staging_pending[surf->staging_write_idx]) {
        ID3D11Texture2D* backbuffer = nullptr;
        HRESULT hr = surf->swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                                reinterpret_cast<void**>(&backbuffer));
        if (SUCCEEDED(hr) && backbuffer) {
            surf->context->CopyResource(surf->staging[surf->staging_write_idx], backbuffer);
            backbuffer->Release();
            surf->staging_pending[surf->staging_write_idx] = true;
            surf->staging_write_idx = 1 - surf->staging_write_idx;
            surf->last_readback_ms = now_ms;
        }
    }

    return mask_updated;
}

bool dcomp_surface_present(DCompSurface* surf, bool vsync) {
    if (!surf || !surf->swapchain) {
        return false;
    }
    HRESULT hr = surf->swapchain->Present(vsync ? 1u : 0u, 0u);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        surf->device_lost = true;
        std::fprintf(stderr, "[pet_host] Present device lost (hr=0x%08X)\n", static_cast<unsigned>(hr));
        return false;
    }
    if (FAILED(hr)) {
        return false;
    }
    surf->frame_count++;
    return true;
}

} // namespace pethost
