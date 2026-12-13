#include <acl/decompression/decompress.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

struct FrameWriter : public acl::track_writer {
    float* out_frame = nullptr;   // num_tracks * 10 floats: qx,qy,qz,qw, tx,ty,tz, sx,sy,sz
    uint8_t* flags = nullptr;     // bit0=rot, bit1=trans, bit2=scale

    static constexpr acl::default_sub_track_mode get_default_rotation_mode() {
        return acl::default_sub_track_mode::skipped;
    }
    static constexpr acl::default_sub_track_mode get_default_translation_mode() {
        return acl::default_sub_track_mode::skipped;
    }
    static constexpr acl::default_sub_track_mode get_default_scale_mode() {
        return acl::default_sub_track_mode::skipped;
    }

    void RTM_SIMD_CALL write_rotation(uint32_t track_index, rtm::quatf_arg0 rotation) {
        alignas(16) float tmp[4];
        rtm::quat_store(rotation, tmp);
        float* dst = out_frame + static_cast<size_t>(track_index) * 10;
        dst[0] = tmp[0];
        dst[1] = tmp[1];
        dst[2] = tmp[2];
        dst[3] = tmp[3];
        if (flags) flags[track_index] |= 1u;
    }

    void RTM_SIMD_CALL write_translation(uint32_t track_index, rtm::vector4f_arg0 translation) {
        alignas(16) float tmp[4];
        rtm::vector_store(translation, tmp);
        float* dst = out_frame + static_cast<size_t>(track_index) * 10;
        dst[4] = tmp[0];
        dst[5] = tmp[1];
        dst[6] = tmp[2];
        if (flags) flags[track_index] |= 2u;
    }

    void RTM_SIMD_CALL write_scale(uint32_t track_index, rtm::vector4f_arg0 scale) {
        alignas(16) float tmp[4];
        rtm::vector_store(scale, tmp);
        float* dst = out_frame + static_cast<size_t>(track_index) * 10;
        dst[7] = tmp[0];
        dst[8] = tmp[1];
        dst[9] = tmp[2];
        if (flags) flags[track_index] |= 4u;
    }
};

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "Usage: acl_decode <in_acl.bin> <out_raw.bin> [max_fps]\n");
        return 2;
    }
    const char* in_path = argv[1];
    const char* out_path = argv[2];
    float target_fps = (argc >= 4) ? static_cast<float>(std::atof(argv[3])) : 0.0f;

    FILE* fin = std::fopen(in_path, "rb");
    if (!fin) {
        std::fprintf(stderr, "Failed to open input: %s\n", in_path);
        return 1;
    }
    std::fseek(fin, 0, SEEK_END);
    long fsize = std::ftell(fin);
    std::fseek(fin, 0, SEEK_SET);
    if (fsize <= 0) {
        std::fclose(fin);
        std::fprintf(stderr, "Empty input file\n");
        return 1;
    }

    // 16-byte aligned buffer required by ACL
    void* buf = _aligned_malloc(static_cast<size_t>(fsize), 16);
    if (!buf) {
        std::fclose(fin);
        return 1;
    }
    if (std::fread(buf, 1, static_cast<size_t>(fsize), fin) != static_cast<size_t>(fsize)) {
        _aligned_free(buf);
        std::fclose(fin);
        return 1;
    }
    std::fclose(fin);

    const auto* tracks = reinterpret_cast<const acl::compressed_tracks*>(buf);
    const acl::error_result err = tracks->is_valid(false);
    if (err.any()) {
        std::fprintf(stderr, "Invalid ACL compressed_tracks: %s\n", err.c_str());
        _aligned_free(buf);
        return 1;
    }

    acl::decompression_context<acl::default_transform_decompression_settings> ctx;
    if (!ctx.initialize(*tracks)) {
        std::fprintf(stderr, "Failed to initialize ACL decompression context\n");
        _aligned_free(buf);
        return 1;
    }

    const uint32_t num_tracks = tracks->get_num_tracks();
    const uint32_t src_samples = tracks->get_num_samples_per_track();
    const float src_rate = tracks->get_sample_rate();
    const float duration = tracks->get_duration();

    uint32_t out_samples = src_samples;
    float out_rate = src_rate;
    if (target_fps > 0.0f && target_fps < src_rate && duration > 0.0f) {
        out_rate = target_fps;
        out_samples = static_cast<uint32_t>(duration * out_rate + 0.5f) + 1;
        if (out_samples < 2) out_samples = 2;
    }

    std::vector<float> times(out_samples);
    std::vector<float> frames(static_cast<size_t>(out_samples) * num_tracks * 10, 0.0f);
    std::vector<uint8_t> flags(num_tracks, 0);

    for (uint32_t s = 0; s < out_samples; ++s) {
        float t = (out_samples > 1) ? (duration * static_cast<float>(s) / static_cast<float>(out_samples - 1)) : 0.0f;
        if (t > duration) t = duration;
        times[s] = t;

        float* frame_ptr = frames.data() + static_cast<size_t>(s) * num_tracks * 10;
        for (uint32_t i = 0; i < num_tracks; ++i) {
            float* dst = frame_ptr + static_cast<size_t>(i) * 10;
            dst[3] = 1.0f; // identity quat w
            dst[7] = 1.0f; dst[8] = 1.0f; dst[9] = 1.0f; // identity scale
        }

        ctx.seek(t, acl::sample_rounding_policy::none);
        FrameWriter writer;
        writer.out_frame = frame_ptr;
        writer.flags = flags.data();
        ctx.decompress_tracks(writer);
    }

    FILE* fout = std::fopen(out_path, "wb");
    if (!fout) {
        std::fprintf(stderr, "Failed to open output: %s\n", out_path);
        _aligned_free(buf);
        return 1;
    }
    const uint32_t magic = 0x444C4341u; // 'ACLD'
    std::fwrite(&magic, 4, 1, fout);
    std::fwrite(&num_tracks, 4, 1, fout);
    std::fwrite(&out_samples, 4, 1, fout);
    std::fwrite(&out_rate, 4, 1, fout);
    std::fwrite(&duration, 4, 1, fout);
    std::fwrite(flags.data(), 1, num_tracks, fout);
    std::fwrite(times.data(), sizeof(float), out_samples, fout);
    std::fwrite(frames.data(), sizeof(float), frames.size(), fout);
    std::fclose(fout);

    _aligned_free(buf);
    return 0;
}
