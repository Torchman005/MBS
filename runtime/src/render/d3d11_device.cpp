#include "renderer.h"

#include <new>

namespace petd3d {
void renderer_clear_scene(Renderer* r) {
    if (!r) return;
    for (auto& m : r->meshes) {
        if (m.vertex_buffer) m.vertex_buffer->Release();
        if (m.index_buffer) m.index_buffer->Release();
    }
    r->meshes.clear();
    for (auto& t : r->textures) {
        if (t.srv) t.srv->Release();
        if (t.texture) t.texture->Release();
    }
    r->textures.clear();
    r->materials.clear();
}

Renderer* renderer_create(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    return renderer_create(dev, ctx, 512);
}

Renderer* renderer_create(ID3D11Device* dev, ID3D11DeviceContext* ctx, int max_bones) {
    if (!dev || !ctx || max_bones < 1 || max_bones > 512) return nullptr;
    Renderer* r = new (std::nothrow) Renderer();
    if (!r) return nullptr;
    r->device = dev;
    r->context = ctx;
    r->device->AddRef();
    r->context->AddRef();
    r->max_bones = max_bones;
    if (FAILED(renderer_create_pipeline(r))) {
        renderer_destroy(r);
        return nullptr;
    }
    const uint8_t white[4] = {255, 255, 255, 255};
    GpuTexture fb{};
    if (SUCCEEDED(renderer_create_texture_resource(r, 1, 1, white, &fb))) {
        r->fallback_texture = fb.texture;
        r->fallback_srv = fb.srv;
    }
    return r;
}

void renderer_destroy(Renderer* r) {
    if (!r) return;
    renderer_clear_scene(r);
#define RELEASE_FIELD(x) do { if (r->x) r->x->Release(); } while (0)
    RELEASE_FIELD(vertex_shader);
    RELEASE_FIELD(pixel_shader);
    RELEASE_FIELD(input_layout);
    RELEASE_FIELD(frame_buffer);
    RELEASE_FIELD(bone_buffer);
    RELEASE_FIELD(sampler);
    RELEASE_FIELD(blend);
    RELEASE_FIELD(depth_state);
    RELEASE_FIELD(rasterizer);
    RELEASE_FIELD(fallback_srv);
    RELEASE_FIELD(fallback_texture);
    RELEASE_FIELD(context);
    RELEASE_FIELD(device);
#undef RELEASE_FIELD
    delete r;
}
}
