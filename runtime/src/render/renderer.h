#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>

namespace petd3d {
struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
    uint16_t joints[4];
    float weights[4];
};

struct GpuMesh {
    ID3D11Buffer* vertex_buffer = nullptr;
    ID3D11Buffer* index_buffer = nullptr;
    UINT index_count = 0;
    uint32_t material = 0;
};

struct GpuTexture {
    ID3D11Texture2D* texture = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
};

struct GpuMaterial {
    int32_t tex = -1;
    float tint[4] = {1, 1, 1, 1};
    uint8_t alpha_mode = 0;
};

struct Renderer {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    int max_bones = 512;
    ID3D11VertexShader* vertex_shader = nullptr;
    ID3D11PixelShader* pixel_shader = nullptr;
    ID3D11InputLayout* input_layout = nullptr;
    ID3D11Buffer* frame_buffer = nullptr;
    ID3D11Buffer* bone_buffer = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11DepthStencilState* depth_state = nullptr;
    ID3D11RasterizerState* rasterizer = nullptr;
    ID3D11Texture2D* fallback_texture = nullptr;
    ID3D11ShaderResourceView* fallback_srv = nullptr;
    std::vector<GpuMesh> meshes;
    std::vector<GpuTexture> textures;
    std::vector<GpuMaterial> materials;
};

Renderer* renderer_create(ID3D11Device* dev, ID3D11DeviceContext* ctx);
Renderer* renderer_create(ID3D11Device* dev, ID3D11DeviceContext* ctx, int max_bones);
void renderer_destroy(Renderer* r);
int renderer_upload_petpack(Renderer* r, const void* pet_ctx);
int renderer_upload_petpack(Renderer* r, const char* petpack_path);
void renderer_draw(Renderer* r, void* pet_ctx,
                   ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv,
                   UINT w, UINT h, const float view[16], const float proj[16]);
void renderer_draw(Renderer* r, const float* bone_matrices, int bone_count,
                   ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv,
                   UINT w, UINT h, const float view[16], const float proj[16]);

HRESULT renderer_create_pipeline(Renderer* r);
HRESULT renderer_create_texture_resource(Renderer* r, UINT width, UINT height, const void* rgba, GpuTexture* out);
void renderer_clear_scene(Renderer* r);
}
