#include "host_internal.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

int g_failures = 0;

void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] line %d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(x) check((x), #x, __LINE__)

void test_desc_validation() {
    using namespace pethost;

    // Null desc -> defaults
    NormalizedHostDesc norm{};
    CHECK(validate_and_normalize_desc(nullptr, &norm));
    CHECK(norm.width == 500);
    CHECK(norm.height == 700);
    CHECK(norm.x == -1 && norm.y == -1);
    CHECK(std::fabs(norm.scale - 1.0f) < 1e-6f);
    CHECK((norm.flags & PET_HOST_TOPMOST) != 0);
    CHECK((norm.flags & PET_HOST_CLICK_THROUGH_DEFAULT) != 0);
    CHECK(norm.parent_hwnd == nullptr);

    // Invalid struct_size
    pet_host_desc bad{};
    bad.struct_size = 4;
    CHECK(!validate_and_normalize_desc(&bad, &norm));

    // Negative dimensions
    pet_host_desc neg_w{};
    neg_w.struct_size = sizeof(pet_host_desc);
    neg_w.width = -10;
    CHECK(!validate_and_normalize_desc(&neg_w, &norm));

    // Negative / NaN scale
    pet_host_desc neg_s{};
    neg_s.struct_size = sizeof(pet_host_desc);
    neg_s.scale = -1.0f;
    CHECK(!validate_and_normalize_desc(&neg_s, &norm));
    neg_s.scale = std::nanf("");
    CHECK(!validate_and_normalize_desc(&neg_s, &norm));

    // Valid desc with 0 width/height/scale -> default 500x700 and scale 1.0
    pet_host_desc ok{};
    ok.struct_size = sizeof(pet_host_desc);
    ok.x = 120;
    ok.y = 240;
    ok.width = 0;
    ok.height = 0;
    ok.scale = 0.0f;
    ok.flags = PET_HOST_VSYNC;
    CHECK(validate_and_normalize_desc(&ok, &norm));
    CHECK(norm.x == 120 && norm.y == 240);
    CHECK(norm.width == 500 && norm.height == 700);
    CHECK(std::fabs(norm.scale - 1.0f) < 1e-6f);
    CHECK(norm.flags == PET_HOST_VSYNC);

    std::fprintf(stdout, "[host_test] desc validation passed\n");
}

void test_dpi_conversion() {
    using namespace pethost;

    CHECK(std::fabs(dpi_scale_factor(96) - 1.0f) < 1e-6f);
    CHECK(std::fabs(dpi_scale_factor(144) - 1.5f) < 1e-6f);
    CHECK(std::fabs(dpi_scale_factor(192) - 2.0f) < 1e-6f);
    CHECK(std::fabs(dpi_scale_factor(0) - 1.0f) < 1e-6f);

    CHECK(logical_to_physical(500, 96, 1.0f) == 500);
    CHECK(logical_to_physical(700, 96, 1.0f) == 700);
    CHECK(logical_to_physical(500, 144, 1.0f) == 750);
    CHECK(logical_to_physical(700, 144, 1.0f) == 1050);
    CHECK(logical_to_physical(500, 192, 1.0f) == 1000);
    CHECK(logical_to_physical(500, 96, 1.5f) == 750);
    CHECK(logical_to_physical(0, 96, 1.0f) == 0);

    CHECK(physical_to_logical(750, 144, 1.0f) == 500);
    CHECK(physical_to_logical(1050, 144, 1.0f) == 700);
    CHECK(physical_to_logical(1000, 192, 1.0f) == 500);

    std::fprintf(stdout, "[host_test] DPI conversion passed\n");
}

void test_hit_test_and_downsample() {
    using namespace pethost;

    // Empty mask -> always click-through
    AlphaMask empty{};
    CHECK(should_click_through(empty, 100, 100, 500, 700, kDefaultAlphaThreshold));

    // 4x4 mask with explicit alpha values
    AlphaMask mask{};
    mask.width = 4;
    mask.height = 4;
    mask.alpha.assign(16, 0);
    mask.alpha[1 * 4 + 1] = 8;   // == threshold -> click-through
    mask.alpha[1 * 4 + 2] = 9;   // > threshold -> interactive
    mask.alpha[2 * 4 + 2] = 255; // opaque -> interactive

    // Map 400x400 client rect to 4x4 mask (each cell = 100x100)
    CHECK(should_click_through(mask, 50, 50, 400, 400, 8));       // (0,0) alpha=0
    CHECK(should_click_through(mask, 150, 150, 400, 400, 8));     // (1,1) alpha=8 <= 8
    CHECK(!should_click_through(mask, 250, 150, 400, 400, 8));    // (2,1) alpha=9 > 8
    CHECK(!should_click_through(mask, 250, 250, 400, 400, 8));    // (2,2) alpha=255 > 8
    // Out-of-bounds -> always click-through
    CHECK(should_click_through(mask, -1, 250, 400, 400, 8));
    CHECK(should_click_through(mask, 400, 250, 400, 400, 8));

    // Downsample 128x128 RGBA image: top-left quadrant opaque (alpha=255), rest transparent (0)
    const uint32_t sw = 128, sh = 128;
    std::vector<uint8_t> rgba(sw * sh * 4, 0);
    for (uint32_t y = 0; y < 64; ++y) {
        for (uint32_t x = 0; x < 64; ++x) {
            rgba[(y * sw + x) * 4 + 3] = 255;
        }
    }
    AlphaMask down{};
    downsample_rgba_to_alpha_mask(rgba.data(), sw, sh, sw * 4, 64, 64, &down);
    CHECK(down.width == 64 && down.height == 64);
    CHECK(!should_click_through(down, 100, 100, 500, 700, 8)); // top-left opaque
    CHECK(should_click_through(down, 400, 600, 500, 700, 8));  // bottom-right transparent

    std::fprintf(stdout, "[host_test] hit-test & downsample passed\n");
}

void test_camera_matrices() {
    float view[16], proj[16];
    pethost::build_default_camera(500, 700, view, proj);
    for (int i = 0; i < 16; ++i) {
        CHECK(std::isfinite(view[i]));
        CHECK(std::isfinite(proj[i]));
    }
    CHECK(std::fabs(view[15] - 1.0f) < 1e-6f);
    CHECK(proj[0] > 0.0f && proj[5] > 0.0f);
    std::fprintf(stdout, "[host_test] camera matrices passed\n");
}

void test_windowed_smoke() {
    // Ensure deterministic auto-close if not already set in environment.
    const char* env = std::getenv("PET_AUTOCLOSE_MS");
    if (!env || !env[0]) {
        _putenv_s("PET_AUTOCLOSE_MS", "1500");
    }

    pet_host_desc desc{};
    desc.struct_size = sizeof(pet_host_desc);
    desc.x = -1;
    desc.y = -1;
    desc.width = 500;
    desc.height = 700;
    desc.scale = 1.0f;
    desc.flags = PET_HOST_TOPMOST | PET_HOST_CLICK_THROUGH_DEFAULT | PET_HOST_NO_TASKBAR | PET_HOST_VSYNC;
    desc.parent_hwnd = nullptr;

    pet_host* host = pet_host_create(nullptr, &desc);
    if (!host) {
        std::fprintf(stdout, "[host_test] SKIP windowed smoke test (CreateDevice/DComp unavailable)\n");
        return;
    }

    HWND hwnd = static_cast<HWND>(pet_host_native_window(host));
    CHECK(hwnd != nullptr);
    if (hwnd) {
        // Ctrl + Left-Click initiates window dragging (not camera orbit)
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_CONTROL | MK_LBUTTON, MAKELPARAM(100, 100));
        CHECK(host->window.dragging);
        CHECK(!host->window.orbiting);
        SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(100, 100));
        CHECK(!host->window.dragging);
        CHECK(!host->window.orbiting);

        // Ctrl + Left-Double-Click also drags instead of resetting camera
        host->window.camera.yaw_deg = 25.0f;
        SendMessageW(hwnd, WM_LBUTTONDBLCLK, MK_CONTROL | MK_LBUTTON, MAKELPARAM(100, 100));
        CHECK(host->window.dragging);
        CHECK(std::fabs(host->window.camera.yaw_deg - 25.0f) < 1e-5f);
        SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(100, 100));
        host->window.camera = pethost::OrbitCamera{};
    }
    int rc = pet_host_run(host);
    CHECK(rc == PET_OK);
    CHECK(pet_host_last_frame_ms(host) >= 0.0);
    std::fprintf(stdout, "[host_test] windowed smoke passed: frames=%llu, last_frame_ms=%.3f\n",
                 static_cast<unsigned long long>(host->surface.frame_count),
                 pet_host_last_frame_ms(host));
    pet_host_destroy(host);
}

} // namespace

int main() {
    test_desc_validation();
    test_dpi_conversion();
    test_hit_test_and_downsample();
    test_camera_matrices();
    test_windowed_smoke();

    if (g_failures > 0) {
        std::fprintf(stderr, "[host_test] FAILED with %d error(s)\n", g_failures);
        return 1;
    }
    std::fprintf(stdout, "[host_test] ALL PASSED\n");
    return 0;
}
