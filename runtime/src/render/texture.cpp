#include "renderer.h"

namespace petd3d {
HRESULT renderer_create_texture_resource(Renderer* r, UINT width, UINT height, const void* rgba, GpuTexture* out) {
    if (!r || !width || !height || !rgba || !out) return E_INVALIDARG;
    out->texture = nullptr;
    out->srv = nullptr;
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = width;
    td.Height = height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = {};
    init.pSysMem = rgba;
    init.SysMemPitch = width * 4;
    HRESULT hr = r->device->CreateTexture2D(&td, &init, &out->texture);
    if (FAILED(hr)) return hr;
    D3D11_SHADER_RESOURCE_VIEW_DESC sd = {};
    sd.Format = td.Format;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    hr = r->device->CreateShaderResourceView(out->texture, &sd, &out->srv);
    if (FAILED(hr)) {
        out->texture->Release();
        out->texture = nullptr;
    }
    return hr;
}
}
