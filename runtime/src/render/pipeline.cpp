#include "renderer.h"

#include <cstring>

namespace petd3d {
namespace {
struct FrameConstants { float view[16]; float proj[16]; float tint[4]; };
const char* shader_source = R"(
cbuffer Frame : register(b0) { float4x4 view; float4x4 proj; float4 tint; };
cbuffer Bones : register(b1) { float4x4 bones[512]; };
struct VSIn { float3 pos:POSITION; float3 normal:NORMAL; float2 uv:TEXCOORD0; uint4 joints:BLENDINDICES; float4 weights:BLENDWEIGHT; };
struct VSOut { float4 pos:SV_POSITION; float3 normal:NORMAL; float2 uv:TEXCOORD0; float4 color:COLOR0; };
VSOut vs_main(VSIn i) {
 float4 p = float4(i.pos, 1);
 float4 skinned = mul(bones[i.joints.x], p) * i.weights.x
                + mul(bones[i.joints.y], p) * i.weights.y
                + mul(bones[i.joints.z], p) * i.weights.z
                + mul(bones[i.joints.w], p) * i.weights.w;
 float3 n = mul((float3x3)bones[i.joints.x], i.normal) * i.weights.x
          + mul((float3x3)bones[i.joints.y], i.normal) * i.weights.y
          + mul((float3x3)bones[i.joints.z], i.normal) * i.weights.z
          + mul((float3x3)bones[i.joints.w], i.normal) * i.weights.w;
 VSOut o;
 o.pos = mul(proj, mul(view, skinned));
 o.normal = normalize(n + float3(0, 0, 1e-5));
 o.uv = i.uv;
 o.color = tint;
 return o;
}
Texture2D tex0:register(t0); SamplerState samp0:register(s0);
float4 ps_main(VSOut i):SV_TARGET {
 float4 c = tex0.Sample(samp0, i.uv) * i.color;
 if (c.a < 0.05) discard;
 float3 L = normalize(float3(0.35, 0.6, 0.72));
 float ndl = dot(normalize(i.normal), L) * 0.5 + 0.5;
 float light = 0.65 + 0.35 * ndl;
 float3 rgb = c.rgb * light;
 return float4(rgb * c.a, c.a);
}
)";
}
PUT 50.=50:
    bd.ByteWidth = 512u * 64u;

HRESULT renderer_create_pipeline(Renderer* r) {
    ID3DBlob* vs = nullptr;
    ID3DBlob* ps = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT hr = D3DCompile(shader_source, std::strlen(shader_source), nullptr, nullptr, nullptr,
                            "vs_main", "vs_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &vs, &errors);
    if (errors) errors->Release();
    if (FAILED(hr)) return hr;
    hr = D3DCompile(shader_source, std::strlen(shader_source), nullptr, nullptr, nullptr,
                    "ps_main", "ps_5_0", D3DCOMPILE_ENABLE_STRICTNESS, 0, &ps, &errors);
    if (errors) errors->Release();
    if (FAILED(hr)) { vs->Release(); return hr; }
    hr = r->device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &r->vertex_shader);
    if (SUCCEEDED(hr)) hr = r->device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &r->pixel_shader);
    D3D11_INPUT_ELEMENT_DESC elements[] = {
      {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,static_cast<UINT>(offsetof(Vertex,position)),D3D11_INPUT_PER_VERTEX_DATA,0},
      {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,static_cast<UINT>(offsetof(Vertex,normal)),D3D11_INPUT_PER_VERTEX_DATA,0},
      {"TEXCOORD",0,DXGI_FORMAT_R32G32_FLOAT,0,static_cast<UINT>(offsetof(Vertex,uv)),D3D11_INPUT_PER_VERTEX_DATA,0},
      {"BLENDINDICES",0,DXGI_FORMAT_R16G16B16A16_UINT,0,static_cast<UINT>(offsetof(Vertex,joints)),D3D11_INPUT_PER_VERTEX_DATA,0},
      {"BLENDWEIGHT",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,static_cast<UINT>(offsetof(Vertex,weights)),D3D11_INPUT_PER_VERTEX_DATA,0}
    };
    if (SUCCEEDED(hr)) hr = r->device->CreateInputLayout(elements, static_cast<UINT>(_countof(elements)), vs->GetBufferPointer(), vs->GetBufferSize(), &r->input_layout);
    vs->Release(); ps->Release();
    if (FAILED(hr)) return hr;
    D3D11_BUFFER_DESC bd = {};
    bd.ByteWidth = sizeof(FrameConstants); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = r->device->CreateBuffer(&bd, nullptr, &r->frame_buffer);
    if (FAILED(hr)) return hr;
    bd.ByteWidth = 256u * 64u;
    hr = r->device->CreateBuffer(&bd, nullptr, &r->bone_buffer);
    if (FAILED(hr)) return hr;
    D3D11_SAMPLER_DESC sd = {}; sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX;
    hr = r->device->CreateSamplerState(&sd, &r->sampler);
    if (FAILED(hr)) return hr;
    D3D11_BLEND_DESC blend = {}; blend.RenderTarget[0].BlendEnable = TRUE; blend.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE; blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA; blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD; blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE; blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD; blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    hr = r->device->CreateBlendState(&blend, &r->blend);
    if (FAILED(hr)) return hr;
    D3D11_DEPTH_STENCIL_DESC ds = {}; ds.DepthEnable = TRUE; ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL; ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    hr = r->device->CreateDepthStencilState(&ds, &r->depth_state);
    if (FAILED(hr)) return hr;
    D3D11_RASTERIZER_DESC rs = {}; rs.FillMode = D3D11_FILL_SOLID; rs.CullMode = D3D11_CULL_NONE; rs.DepthClipEnable = TRUE;
    return r->device->CreateRasterizerState(&rs, &r->rasterizer);
}
}
