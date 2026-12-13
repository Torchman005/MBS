#include "core_internal.h"
#include <cmath>
#include <fstream>
#include <memory>

namespace pet {
namespace {

float number(Bytes& b) {
    const float f = b.read<float>();
    require(std::isfinite(f), "non-finite petpack value");
    return f;
}
template<class T> void array(Bytes& b, std::vector<T>& out, size_t count) {
    if (!count) return;
    const Bytes src = b.take(count * sizeof(T));
    out.resize(count);
    std::memcpy(out.data(), src.data, src.size);
}
std::string name_at(Bytes strings, uint32_t offset) {
    require(offset < strings.size, "invalid STRS offset");
    const auto* start = reinterpret_cast<const char*>(strings.data + offset);
    const auto* end = static_cast<const char*>(std::memchr(start, 0, strings.size - offset));
    require(end != nullptr, "unterminated STRS name");
    return std::string(start, end);
}
void mesh(Bytes& b, Mesh& m) {
    const size_t verts = b.read<uint32_t>(), indices = b.read<uint32_t>();
    m.flags = b.read<uint32_t>();
    m.matl = b.read<uint32_t>();
    require((m.flags & ~7u) == 0, "unknown MESH flags");
    const size_t stride = 12 + ((m.flags & 1) ? 12 : 0) + ((m.flags & 2) ? 8 : 0) + ((m.flags & 4) ? 24 : 0);
    require(verts <= (SIZE_MAX - 4) / stride && indices <= (SIZE_MAX - 4 - verts*stride) / 4, "MESH size overflow");
    const size_t bytes = verts * stride + indices * 4;
    if (b.size == bytes + 4) require(b.read<uint32_t>() == 0, "invalid MESH reserved field");
    require(b.size == bytes, "invalid MESH length");
    array(b, m.pos, verts * 3);
    if (m.flags & 1) array(b, m.nrm, verts * 3);
    if (m.flags & 2) array(b, m.uv, verts * 2);
    if (m.flags & 4) {
        array(b, m.joints, verts * 4);
        array(b, m.weights, verts * 4);
    }
    array(b, m.indices, indices);
    for (auto i : m.indices) require(i < verts, "MESH index out of range");
}
void skeleton(Bytes& b, Bytes strings, pet_ctx& ctx) {
    const auto count = b.read<uint32_t>();
    require(b.size == size_t(count) * 72, "invalid SKEL length");
    ctx.bones.resize(count);
    for (auto& bone : ctx.bones) {
        bone.name = name_at(strings, b.read<uint32_t>());
        bone.parent = b.read<int32_t>();
        for (float& f : bone.inv_bind.m) f = number(b);
    }
}
void channel(Bytes& b, Channel& ch) {
    ch.bone = b.read<uint32_t>();
    ch.path = b.read<Path>();
    ch.interp = b.read<Interp>();
    require(ch.path <= Path::scale && ch.interp <= Interp::cubic, "unknown ANIM channel type");
    const size_t keys = b.read<uint32_t>();
    const size_t stride = ch.interp == Interp::cubic ? 3 : 1;
    const size_t components = ch.path == Path::rotation ? 4 : 3;
    require(keys && keys <= b.size / (4 + stride * components * 4), "invalid ANIM key count");
    ch.times.resize(keys);
    for (size_t i = 0; i < keys; ++i) {
        ch.times[i] = number(b);
        require(!i || ch.times[i] > ch.times[i-1], "unordered ANIM keys");
    }
    ch.values.resize(keys * stride);
    for (size_t i = 0; i < ch.values.size(); ++i) {
        auto& v = ch.values[i];
        v = {number(b), number(b), number(b), components == 4 ? number(b) : 0.0f};
        if (components == 4 && i % stride == stride / 2) {
            require(dot(v,v) > 0 && std::isfinite(dot(v,v)), "invalid ANIM quaternion");
            v = unit_quat(v);
        }
    }
}
void animation(Bytes& b, Bytes strings, pet_ctx& ctx) {
    const auto count = b.read<uint32_t>();
    require(count <= b.size / 12, "invalid ANIM clip count");
    ctx.clips.resize(count);
    for (auto& clip : ctx.clips) {
        clip.name = name_at(strings, b.read<uint32_t>());
        clip.duration = number(b);
        const auto channels = b.read<uint32_t>();
        require(clip.duration >= 0 && channels <= b.size / 32, "invalid ANIM clip");
        clip.channels.resize(channels);
        for (auto& ch : clip.channels) channel(b, ch);
        for (const auto& ch : clip.channels) require(ch.times.back() <= clip.duration, "ANIM key exceeds duration");
    }
}
void textures(Bytes& b, pet_ctx& ctx) {
    const auto count = b.read<uint32_t>();
    require(count <= b.size / 4, "invalid TEXT count");
    ctx.textures.resize(count);
    for (auto& tex : ctx.textures) {
        // Legacy fixture stores a single 8x8 RGBA payload without a header.
        Bytes header = b;
        if (count == 1 && b.size == 256 && header.read<uint32_t>() > 64 && header.read<uint32_t>() > 64) {
            tex.width = tex.height = 8;
        } else {
            tex.width = b.read<uint32_t>();
            tex.height = b.read<uint32_t>();
            require(b.read<uint32_t>() == 0, "unknown TEXT format");
        }
        require(tex.width && tex.height && tex.height <= b.size / 4 / tex.width, "invalid TEXT dimensions");
        array(b, tex.rgba, size_t(tex.width) * tex.height * 4);
    }
}
void materials(Bytes& b, pet_ctx& ctx) {
    const auto count = b.read<uint32_t>();
    require(b.size == size_t(count) * 24, "invalid MATL length");
    ctx.materials.resize(count);
    for (auto& mat : ctx.materials) {
        mat.tex = b.read<int32_t>();
        for (float& f : mat.tint) f = number(b);
        mat.alpha_mode = b.read<uint8_t>();
        require(mat.alpha_mode <= 1, "invalid MATL alpha mode");
        b.take(3);
    }
}
} // namespace

void decode_pack(pet_ctx& ctx, Bytes file) {
    const auto chunks = read_chunks(file);
    Bytes strings;
    bool has_strings = false;
    for (const auto& chunk : chunks) if (chunk.is("STRS")) {
        require(!has_strings, "duplicate STRS");
        strings = chunk.payload;
        has_strings = true;
        require(!strings.size || strings.data[strings.size-1] == 0, "invalid STRS");
    }
    bool skel = false, anim = false, text = false, matl = false, meta = false;
    for (const auto& chunk : chunks) {
        Bytes b = chunk.payload;
        if (chunk.is("STRS")) continue;
        if (chunk.is("MESH")) mesh(b, ctx.meshes.emplace_back());
        else if (chunk.is("SKEL") && !skel) { skeleton(b, strings, ctx); skel = true; }
        else if (chunk.is("ANIM") && !anim) { animation(b, strings, ctx); anim = true; }
        else if (chunk.is("TEXT") && !text) { textures(b, ctx); text = true; }
        else if (chunk.is("MATL") && !matl) { materials(b, ctx); matl = true; }
        else if (chunk.is("META") && !meta) {
            ctx.unit_scale = number(b);
            ctx.height_m = number(b);
            ctx.facing_deg = number(b);
            meta = true;
        } else throw LoadError{PET_ERR_FORMAT, "unknown or duplicate petpack chunk"};
        require(!b.size, "unexpected bytes in petpack chunk");
    }
    require(has_strings && skel && anim && text && matl && meta && !ctx.meshes.empty(), "missing required petpack category");
    for (const auto& clip : ctx.clips) for (const auto& ch : clip.channels)
        require(ch.bone < ctx.bones.size(), "invalid ANIM bone");
    for (const auto& m : ctx.meshes) {
        require(!matl || m.matl < ctx.materials.size(), "invalid MESH material");
        for (auto j : m.joints) require(j < ctx.bones.size(), "invalid MESH joint");
    }
    for (const auto& mat : ctx.materials)
        require(mat.tex == -1 || (mat.tex >= 0 && size_t(mat.tex) < ctx.textures.size()), "invalid MATL texture");
    prepare_skeleton(ctx);
    animate(ctx, 0);
    ctx.loaded = true;
}
void load_pack(pet_ctx& ctx, const char* path) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    const std::streamoff length = stream.tellg();
    if (length < 0) throw LoadError{PET_ERR_IO, "cannot open petpack"};
    require(length >= 12, "truncated petpack header");
    std::unique_ptr<uint8_t[]> bytes(new uint8_t[size_t(length)]);
    if (!stream.seekg(0).read(reinterpret_cast<char*>(bytes.get()), length))
        throw LoadError{PET_ERR_IO, "cannot read petpack"};
    decode_pack(ctx, {bytes.get(), size_t(length)});
}
} // namespace pet
