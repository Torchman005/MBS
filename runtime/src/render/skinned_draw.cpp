#include "renderer.h"
#include "core/core_internal.h"
#include "pet/pet.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace petd3d {

int renderer_upload_petpack(Renderer* r, const void* pet_ctx_ptr) {
    if (!r || !pet_ctx_ptr) return PET_ERR_ARG;
    const auto* ctx = static_cast<const pet_ctx*>(pet_ctx_ptr);
    if (!ctx->loaded || ctx->meshes.empty()) return PET_ERR_STATE;

    try {
        std::vector<GpuTexture> new_textures;
        new_textures.reserve(ctx->textures.size());
        for (const auto& t : ctx->textures) {
            GpuTexture gt{};
            if (t.width > 0 && t.height > 0 && t.rgba.size() >= static_cast<size_t>(t.width) * t.height * 4) {
                HRESULT hr = renderer_create_texture_resource(r, t.width, t.height, t.rgba.data(), &gt);
                if (FAILED(hr)) {
                    for (auto& x : new_textures) { if (x.srv) x.srv->Release(); if (x.texture) x.texture->Release(); }
                    return PET_ERR_DEVICE;
                }
            }
            new_textures.push_back(gt);
        }

        std::vector<GpuMaterial> new_materials;
        new_materials.reserve(ctx->materials.size());
        for (const auto& m : ctx->materials) {
            GpuMaterial gm{};
            gm.tex = m.tex;
            std::memcpy(gm.tint, m.tint, sizeof(gm.tint));
            gm.alpha_mode = m.alpha_mode;
            new_materials.push_back(gm);
        }
        if (new_materials.empty()) {
            new_materials.push_back(GpuMaterial{});
        }

        std::vector<GpuMesh> new_meshes;
        new_meshes.reserve(ctx->meshes.size());
        for (const auto& m : ctx->meshes) {
            const size_t nv = m.pos.size() / 3;
            const size_t ni = m.indices.size();
            if (nv == 0 || ni == 0) continue;
            std::vector<Vertex> verts(nv);
            const bool has_nrm = m.nrm.size() >= nv * 3;
            const bool has_uv = m.uv.size() >= nv * 2;
            const bool has_skin = m.joints.size() >= nv * 4 && m.weights.size() >= nv * 4;
            for (size_t i = 0; i < nv; ++i) {
                Vertex& v = verts[i];
                v.position[0] = m.pos[i * 3 + 0];
                v.position[1] = m.pos[i * 3 + 1];
                v.position[2] = m.pos[i * 3 + 2];
                if (has_nrm) {
                    v.normal[0] = m.nrm[i * 3 + 0];
                    v.normal[1] = m.nrm[i * 3 + 1];
                    v.normal[2] = m.nrm[i * 3 + 2];
                } else {
                    v.normal[0] = 0.0f; v.normal[1] = 0.0f; v.normal[2] = 1.0f;
                }
                if (has_uv) {
                    v.uv[0] = m.uv[i * 2 + 0];
                    v.uv[1] = m.uv[i * 2 + 1];
                } else {
                    v.uv[0] = 0.0f; v.uv[1] = 0.0f;
                }
                if (has_skin) {
                    for (int k = 0; k < 4; ++k) {
                        v.joints[k] = m.joints[i * 4 + k];
                        v.weights[k] = m.weights[i * 4 + k];
                    }
                } else {
                    v.joints[0] = v.joints[1] = v.joints[2] = v.joints[3] = 0;
                    v.weights[0] = 1.0f; v.weights[1] = v.weights[2] = v.weights[3] = 0.0f;
                }
            }

            D3D11_BUFFER_DESC bd = {};
            bd.Usage = D3D11_USAGE_DEFAULT;
            bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            bd.ByteWidth = static_cast<UINT>(verts.size() * sizeof(Vertex));
            D3D11_SUBRESOURCE_DATA init = {};
            init.pSysMem = verts.data();
            ID3D11Buffer* vb = nullptr;
            HRESULT hr = r->device->CreateBuffer(&bd, &init, &vb);
            if (FAILED(hr)) {
                for (auto& x : new_meshes) { if (x.vertex_buffer) x.vertex_buffer->Release(); if (x.index_buffer) x.index_buffer->Release(); }
                for (auto& x : new_textures) { if (x.srv) x.srv->Release(); if (x.texture) x.texture->Release(); }
                return PET_ERR_DEVICE;
            }

            bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
            bd.ByteWidth = static_cast<UINT>(ni * sizeof(uint32_t));
            init.pSysMem = m.indices.data();
            ID3D11Buffer* ib = nullptr;
            hr = r->device->CreateBuffer(&bd, &init, &ib);
            if (FAILED(hr)) {
                vb->Release();
                for (auto& x : new_meshes) { if (x.vertex_buffer) x.vertex_buffer->Release(); if (x.index_buffer) x.index_buffer->Release(); }
                for (auto& x : new_textures) { if (x.srv) x.srv->Release(); if (x.texture) x.texture->Release(); }
                return PET_ERR_DEVICE;
            }

            GpuMesh gm{};
            gm.vertex_buffer = vb;
            gm.index_buffer = ib;
            gm.index_count = static_cast<UINT>(ni);
            gm.material = m.matl < new_materials.size() ? m.matl : 0;
            new_meshes.push_back(gm);
        }

        if (new_meshes.empty()) {
            for (auto& x : new_textures) { if (x.srv) x.srv->Release(); if (x.texture) x.texture->Release(); }
            return PET_ERR_FORMAT;
        }

        renderer_clear_scene(r);
        r->meshes = std::move(new_meshes);
        r->textures = std::move(new_textures);
        r->materials = std::move(new_materials);
        return PET_OK;
    } catch (...) {
        return PET_ERR_STATE;
    }
}

int renderer_upload_petpack(Renderer* r, const char* path) {
    if (!r || !path) return 0;
    try {
        pet_ctx tmp{};
        pet::load_pack(tmp, path);
        return renderer_upload_petpack(r, static_cast<const void*>(&tmp)) == PET_OK ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

void renderer_draw(Renderer* r, void* pet_ctx_ptr,
                   ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv,
                   UINT w, UINT h, const float view[16], const float proj[16]) {
    if (!r || !pet_ctx_ptr) return;
    int count = 0;
    const float* matrices = pet_bone_matrices(static_cast<const pet_ctx*>(pet_ctx_ptr), &count);
    renderer_draw(r, matrices, count, rtv, dsv, w, h, view, proj);
}

void renderer_draw(Renderer* r, const float* matrices, int count,
                   ID3D11RenderTargetView* rtv, ID3D11DepthStencilView* dsv,
                   UINT w, UINT h, const float view[16], const float proj[16]) {
    if (!r || !rtv || !w || !h || !view || !proj || r->meshes.empty()) return;

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    std::vector<float> palette(512u * 16u, 0.0f);
    for (int i = 0; i < 512; ++i) {
        for (int k = 0; k < 4; ++k) palette[static_cast<size_t>(i) * 16 + k * 5] = 1.0f;
    }
    if (matrices && count > 0) {
        const int n = (std::min)(count, (std::min)(r->max_bones, 512));
        std::memcpy(palette.data(), matrices, static_cast<size_t>(n) * 64);
    }
    if (FAILED(r->context->Map(r->bone_buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return;
    std::memcpy(mapped.pData, palette.data(), palette.size() * sizeof(float));
    r->context->Unmap(r->bone_buffer, 0);

    ID3D11RenderTargetView* targets[] = {rtv};
    r->context->OMSetRenderTargets(1, targets, dsv);
    D3D11_VIEWPORT vp = {0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
    r->context->RSSetViewports(1, &vp);
    float factor[4] = {0, 0, 0, 0};
    r->context->OMSetBlendState(r->blend, factor, 0xffffffff);
    r->context->OMSetDepthStencilState(r->depth_state, 0);
    r->context->RSSetState(r->rasterizer);
    r->context->IASetInputLayout(r->input_layout);
    r->context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    r->context->VSSetShader(r->vertex_shader, nullptr, 0);
    ID3D11Buffer* cb0 = r->frame_buffer;
    ID3D11Buffer* cb1 = r->bone_buffer;
    r->context->VSSetConstantBuffers(0, 1, &cb0);
    r->context->VSSetConstantBuffers(1, 1, &cb1);
    r->context->PSSetShader(r->pixel_shader, nullptr, 0);
    r->context->PSSetConstantBuffers(0, 1, &cb0);
    r->context->PSSetSamplers(0, 1, &r->sampler);

    struct FC { float view[16]; float proj[16]; float tint[4]; } fc;
    std::memcpy(fc.view, view, 64);
    std::memcpy(fc.proj, proj, 64);

    const UINT stride = sizeof(Vertex);
    const UINT offset = 0;

    for (int pass = 0; pass < 2; ++pass) {
        for (const auto& mesh : r->meshes) {
            const GpuMaterial& mat = mesh.material < r->materials.size()
                ? r->materials[mesh.material]
                : GpuMaterial{};
            const bool is_alpha = mat.alpha_mode != 0;
            if ((pass == 0 && is_alpha) || (pass == 1 && !is_alpha)) continue;

            std::memcpy(fc.tint, mat.tint, 16);
            if (FAILED(r->context->Map(r->frame_buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) continue;
            std::memcpy(mapped.pData, &fc, sizeof(fc));
            r->context->Unmap(r->frame_buffer, 0);

            ID3D11ShaderResourceView* srv = r->fallback_srv;
            if (mat.tex >= 0 && static_cast<size_t>(mat.tex) < r->textures.size() && r->textures[mat.tex].srv) {
                srv = r->textures[mat.tex].srv;
            }
            r->context->PSSetShaderResources(0, 1, &srv);
            r->context->IASetVertexBuffers(0, 1, &mesh.vertex_buffer, &stride, &offset);
            r->context->IASetIndexBuffer(mesh.index_buffer, DXGI_FORMAT_R32_UINT, 0);
            r->context->DrawIndexed(mesh.index_count, 0, 0);
        }
    }
}

} // namespace petd3d
