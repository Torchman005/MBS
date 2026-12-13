#include "host_internal.h"

#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pethost {

namespace {

constexpr wchar_t kWindowClassName[] = L"PetHostWindowClass_v1";

void ensure_dpi_awareness() {
    // Enable Per-Monitor V2 DPI awareness; ignore failure if host already configured DPI.
    using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto fn = reinterpret_cast<SetDpiCtxFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (fn) {
            fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        }
    }
}

uint32_t query_window_dpi(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto fn = reinterpret_cast<GetDpiForWindowFn>(GetProcAddress(user32, "GetDpiForWindow"));
        if (fn && hwnd) {
            UINT d = fn(hwnd);
            if (d > 0) return static_cast<uint32_t>(d);
        }
    }
    HDC hdc = GetDC(hwnd);
    uint32_t d = kDefaultDpi;
    if (hdc) {
        int lx = GetDeviceCaps(hdc, LOGPIXELSX);
        if (lx > 0) d = static_cast<uint32_t>(lx);
        ReleaseDC(hwnd, hdc);
    }
    return d;
}

void apply_ws_ex_transparent(Win32PetWindow* win, bool transparent) {
    if (!win || !win->hwnd || win->parent_hwnd != nullptr) {
        return;
    }
    if (win->current_ws_ex_transparent == transparent) {
        return;
    }
    LONG_PTR ex = GetWindowLongPtrW(win->hwnd, GWL_EXSTYLE);
    if (transparent) {
        ex |= WS_EX_TRANSPARENT;
    } else {
        ex &= ~WS_EX_TRANSPARENT;
    }
    SetWindowLongPtrW(win->hwnd, GWL_EXSTYLE, ex);
    win->current_ws_ex_transparent = transparent;
}

LRESULT CALLBACK pet_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    Win32PetWindow* win = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        win = reinterpret_cast<Win32PetWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(win));
        if (win) {
            win->hwnd = hwnd;
        }
    } else {
        win = reinterpret_cast<Win32PetWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (!win) {
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    switch (msg) {
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            win->should_quit = true;
            return 0;
        }
        break;

    case WM_LBUTTONDOWN:
        if (((wParam & MK_CONTROL) != 0 || GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0) &&
            win->parent_hwnd == nullptr) {
            POINT cursor{}; RECT rc{};
            if (GetCursorPos(&cursor) && GetWindowRect(hwnd, &rc)) {
                win->dragging = true;
                win->drag_start_cursor_screen = cursor;
                win->drag_start_window_pos.x = rc.left;
                win->drag_start_window_pos.y = rc.top;
                SetCapture(hwnd);
            }
        } else {
            win->orbiting = true;
            win->orbit_start_cursor.x = GET_X_LPARAM(lParam);
            win->orbit_start_cursor.y = GET_Y_LPARAM(lParam);
            win->orbit_start_yaw = win->camera.yaw_deg;
            win->orbit_start_pitch = win->camera.pitch_deg;
            SetCapture(hwnd);
        }
        return 0;

    case WM_LBUTTONDBLCLK:
        if (((wParam & MK_CONTROL) != 0 || GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0) &&
            win->parent_hwnd == nullptr) {
            POINT cursor{}; RECT rc{};
            if (GetCursorPos(&cursor) && GetWindowRect(hwnd, &rc)) {
                win->dragging = true;
                win->drag_start_cursor_screen = cursor;
                win->drag_start_window_pos.x = rc.left;
                win->drag_start_window_pos.y = rc.top;
                SetCapture(hwnd);
            }
            return 0;
        }
        win->camera = OrbitCamera{};
        win->orbiting = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;

    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        if (win->parent_hwnd == nullptr) {
            POINT cursor{}; RECT rc{};
            if (GetCursorPos(&cursor) && GetWindowRect(hwnd, &rc)) {
                win->dragging = true;
                win->drag_start_cursor_screen = cursor;
                win->drag_start_window_pos.x = rc.left;
                win->drag_start_window_pos.y = rc.top;
                SetCapture(hwnd);
            }
            return 0;
        }
        break;

    case WM_MOUSEMOVE:
        if (win->orbiting) {
            const float dx = static_cast<float>(GET_X_LPARAM(lParam) - win->orbit_start_cursor.x);
            const float dy = static_cast<float>(GET_Y_LPARAM(lParam) - win->orbit_start_cursor.y);
            win->camera.yaw_deg = win->orbit_start_yaw - dx * 0.45f;
            win->camera.pitch_deg = std::max(-75.0f, std::min(75.0f, win->orbit_start_pitch + dy * 0.35f));
            return 0;
        }
        if (win->dragging && win->parent_hwnd == nullptr) {
            POINT cursor{};
            if (GetCursorPos(&cursor)) {
                int32_t nx = win->drag_start_window_pos.x + (cursor.x - win->drag_start_cursor_screen.x);
                int32_t ny = win->drag_start_window_pos.y + (cursor.y - win->drag_start_cursor_screen.y);
                win->pos_x = nx;
                win->pos_y = ny;
                SetWindowPos(hwnd, nullptr, nx, ny, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            return 0;
        }
        break;

    case WM_MOUSEWHEEL: {
        const float notches = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / WHEEL_DELTA;
        win->camera.distance = std::max(0.6f, std::min(6.0f, win->camera.distance * std::pow(0.9f, notches)));
        return 0;
    }

    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
        win->dragging = false;
        win->orbiting = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;

    case WM_CAPTURECHANGED:
        win->dragging = false;
        win->orbiting = false;
        return 0;

    case WM_DPICHANGED: {
        uint32_t new_dpi = static_cast<uint32_t>(HIWORD(wParam));
        if (new_dpi > 0) {
            win->dpi = new_dpi;
        }
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        int32_t new_pw = logical_to_physical(win->logical_w, win->dpi, win->scale);
        int32_t new_ph = logical_to_physical(win->logical_h, win->dpi, win->scale);
        if (suggested && win->parent_hwnd == nullptr) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, new_pw, new_ph,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        win->pending_phys_w = new_pw;
        win->pending_phys_h = new_ph;
        win->resized = true;
        return 0;
    }

    case WM_SIZE: {
        int32_t nw = static_cast<int32_t>(LOWORD(lParam));
        int32_t nh = static_cast<int32_t>(HIWORD(lParam));
        if (nw > 0 && nh > 0 && (nw != win->phys_w || nh != win->phys_h)) {
            win->pending_phys_w = nw;
            win->pending_phys_h = nh;
            win->resized = true;
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_CLOSE:
        win->should_quit = true;
        return 0;

    case WM_DESTROY:
        win->should_quit = true;
        return 0;

    default:
        break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool ensure_window_class(HINSTANCE hinst) {
    WNDCLASSEXW existing{};
    if (GetClassInfoExW(hinst, kWindowClassName, &existing)) {
        return true;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = pet_wnd_proc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClassName;
    return RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

} // namespace

bool win32_window_create(Win32PetWindow* win, const NormalizedHostDesc& desc) {
    if (!win) {
        return false;
    }
    ensure_dpi_awareness();

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    if (!ensure_window_class(hinst)) {
        return false;
    }

    win->parent_hwnd = reinterpret_cast<HWND>(desc.parent_hwnd);
    win->logical_w = desc.width;
    win->logical_h = desc.height;
    win->scale = desc.scale;
    win->flags = desc.flags;
    win->click_through_enabled = (desc.flags & PET_HOST_CLICK_THROUGH_DEFAULT) != 0;
    win->should_quit = false;
    win->dragging = false;
    win->orbiting = false;
    win->resized = false;

    // Query initial DPI (system DPI before HWND exists; refined immediately after create).
    uint32_t init_dpi = query_window_dpi(win->parent_hwnd);
    win->dpi = init_dpi;
    win->phys_w = logical_to_physical(win->logical_w, win->dpi, win->scale);
    win->phys_h = logical_to_physical(win->logical_h, win->dpi, win->scale);

    DWORD style = 0;
    DWORD ex_style = WS_EX_NOREDIRECTIONBITMAP;
    int32_t x = desc.x;
    int32_t y = desc.y;

    if (win->parent_hwnd != nullptr) {
        style = WS_CHILD | WS_VISIBLE;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        win->current_ws_ex_transparent = false;
    } else {
        style = WS_POPUP;
        if (desc.flags & PET_HOST_TOPMOST) {
            ex_style |= WS_EX_TOPMOST;
        }
        if (desc.flags & PET_HOST_NO_TASKBAR) {
            ex_style |= WS_EX_TOOLWINDOW;
        }
        if (win->click_through_enabled) {
            ex_style |= WS_EX_TRANSPARENT;
            win->current_ws_ex_transparent = true;
        } else {
            win->current_ws_ex_transparent = false;
        }

        RECT work{};
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
            if (x == -1) {
                x = work.left + ((work.right - work.left) - win->phys_w) / 2;
            }
            if (y == -1) {
                y = work.top + ((work.bottom - work.top) - win->phys_h) / 2;
            }
        } else {
            if (x == -1) x = 100;
            if (y == -1) y = 100;
        }
    }

    win->pos_x = x;
    win->pos_y = y;

    HWND hwnd = CreateWindowExW(
        ex_style,
        kWindowClassName,
        L"PetHost",
        style,
        x, y, win->phys_w, win->phys_h,
        win->parent_hwnd,
        nullptr,
        hinst,
        win);

    if (!hwnd) {
        return false;
    }

    win->hwnd = hwnd;

    // Refine DPI for the actual monitor this window landed on.
    uint32_t actual_dpi = query_window_dpi(hwnd);
    if (actual_dpi != win->dpi) {
        win->dpi = actual_dpi;
        win->phys_w = logical_to_physical(win->logical_w, win->dpi, win->scale);
        win->phys_h = logical_to_physical(win->logical_h, win->dpi, win->scale);
        SetWindowPos(hwnd, nullptr, 0, 0, win->phys_w, win->phys_h,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd);
    return true;
}

void win32_window_destroy(Win32PetWindow* win) {
    if (!win) {
        return;
    }
    if (win->hwnd) {
        if (GetCapture() == win->hwnd) {
            ReleaseCapture();
        }
        DestroyWindow(win->hwnd);
        win->hwnd = nullptr;
    }
}

void win32_window_pump_messages(Win32PetWindow* win) {
    if (!win) {
        return;
    }
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            win->should_quit = true;
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

bool win32_window_resize(Win32PetWindow* win, int32_t logical_w, int32_t logical_h) {
    if (!win || !win->hwnd || logical_w <= 0 || logical_h <= 0) {
        return false;
    }
    win->logical_w = logical_w;
    win->logical_h = logical_h;
    int32_t pw = logical_to_physical(logical_w, win->dpi, win->scale);
    int32_t ph = logical_to_physical(logical_h, win->dpi, win->scale);
    win->phys_w = pw;
    win->phys_h = ph;
    win->pending_phys_w = pw;
    win->pending_phys_h = ph;
    win->resized = false;
    SetWindowPos(win->hwnd, nullptr, 0, 0, pw, ph, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    return true;
}

void win32_window_set_position(Win32PetWindow* win, int32_t x, int32_t y) {
    if (!win || !win->hwnd) {
        return;
    }
    win->pos_x = x;
    win->pos_y = y;
    SetWindowPos(win->hwnd, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void win32_window_set_click_through_mode(Win32PetWindow* win, bool enabled) {
    if (!win) {
        return;
    }
    win->click_through_enabled = enabled;
    if (!enabled) {
        apply_ws_ex_transparent(win, false);
    }
    // Force re-evaluation on next tick.
    win->last_polled_cursor.x = -999999;
    win->last_polled_cursor.y = -999999;
}

bool win32_window_cursor_inside(const Win32PetWindow* win) {
    if (!win || !win->hwnd) {
        return false;
    }
    POINT pt{};
    RECT rc{};
    if (!GetCursorPos(&pt) || !GetWindowRect(win->hwnd, &rc)) {
        return false;
    }
    return pt.x >= rc.left && pt.x < rc.right && pt.y >= rc.top && pt.y < rc.bottom;
}

void win32_window_update_hit_test(Win32PetWindow* win, const AlphaMask& mask, bool mask_updated) {
    if (!win || !win->hwnd || win->parent_hwnd != nullptr) {
        return;
    }
    if (win->dragging || win->orbiting) {
        apply_ws_ex_transparent(win, false);
        return;
    }
    if (!win->click_through_enabled) {
        apply_ws_ex_transparent(win, false);
        return;
    }

    POINT cursor{};
    if (!GetCursorPos(&cursor)) {
        return;
    }
    if (!mask_updated && cursor.x == win->last_polled_cursor.x && cursor.y == win->last_polled_cursor.y) {
        return;
    }
    win->last_polled_cursor = cursor;

    POINT client = cursor;
    if (!ScreenToClient(win->hwnd, &client)) {
        return;
    }
    RECT crc{};
    if (!GetClientRect(win->hwnd, &crc)) {
        return;
    }
    int32_t cw = crc.right - crc.left;
    int32_t ch = crc.bottom - crc.top;
    bool pass_through = should_click_through(mask, client.x, client.y, cw, ch, kDefaultAlphaThreshold);
    apply_ws_ex_transparent(win, pass_through);
}

} // namespace pethost
