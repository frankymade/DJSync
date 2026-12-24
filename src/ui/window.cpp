#include "ui/window.hpp"
#include "ui/fonts.hpp"
#include "ui/tray.hpp"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include <Windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <avrt.h>
#include <dbt.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <chrono>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace ui {
using Microsoft::WRL::ComPtr;

Shell shell;
FrameTimes frame_times;

bool create_device(ID3D11Device** device, ID3D11DeviceContext** context, bool software) {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    for (D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (software && type == D3D_DRIVER_TYPE_HARDWARE) continue;
        if (SUCCEEDED(D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 3, D3D11_SDK_VERSION, device, nullptr, context))) return true;
    }
    return false;
}

void setup_imgui() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    apply_style();
    load_fonts();
}

namespace {
// One window with its own ImGui, letters and motion: the main window, or the small one above the tray icon.
struct Surface {
    HWND hwnd = nullptr;
    ImGuiContext* imgui = nullptr;
    Fonts fonts{};
    float scale = 1, refresh = 1 / 60.0f;
    int stripes = 0;
    anim::State* motion = nullptr;
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID3D11RenderTargetView> target;
    // Only the small window: Windows itself moves and fades it as one picture, with real transparency around it.
    ComPtr<IDCompositionDevice> comp;
    ComPtr<IDCompositionTarget> comp_target;
    ComPtr<IDCompositionVisual> visual;
    ComPtr<IDCompositionEffectGroup> effect;
    bool shown = false, minimized = false, in_frame = false, was_idle = true;
    int wake = 0; // frames still to draw after the last event, so hover and focus settle
    std::chrono::steady_clock::time_point last;
    float owed = 0; // time that passed and was not shown as motion yet

    bool visible() const { return shown && !minimized; }
};
Surface window, popup;
Surface* current = nullptr; // whose fonts, scale and motion are in use
ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;
const Host* host = nullptr;
Popup open_popup = Popup::none, drawn_popup = Popup::none; // drawn: still fading out when no longer open
bool popup_from_top = false;
ULONGLONG popup_closed = 0;
bool big_at_first = false, closed_by_click = false, was_double = false;
Place* where = nullptr;
constexpr UINT kWake = WM_APP + 1, kCool = 7; // a message, and a timer
UINT taskbar_created = 0, show_again = 0;

void use(Surface& s) {
    if (current == &s) return;
    if (current) { current->fonts = fonts; current->scale = scale; current->stripes = stripes; }
    current = &s;
    fonts = s.fonts; scale = s.scale; stripes = s.stripes;
    ImGui::SetCurrentContext(s.imgui);
    anim::use(s.motion);
}
// Windows calls one window in the middle of another's work.
struct Use {
    Surface* before = current;
    explicit Use(Surface& s) { use(s); }
    ~Use() { if (before) use(*before); }
};

UINT dpi_of(HWND h) {
    static auto f = reinterpret_cast<UINT(WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32"), "GetDpiForWindow"));
    return f ? f(h) : 96;
}
int metric(int i, UINT dpi) {
    static auto f = reinterpret_cast<int(WINAPI*)(int, UINT)>(GetProcAddress(GetModuleHandleW(L"user32"), "GetSystemMetricsForDpi"));
    return f ? f(i, dpi) : GetSystemMetrics(i);
}
int resize_border() { UINT d = dpi_of(window.hwnd); return metric(SM_CYSIZEFRAME, d) + metric(SM_CXPADDEDBORDER, d); }

void read_motion_setting() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    windows_reduces_motion = !on;
}
// The screen this window is on: its refresh rate, and how Windows smooths letters there.
void read_screen() {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof mi;
    DEVMODEW m{};
    m.dmSize = sizeof m;
    if (GetMonitorInfoW(MonitorFromWindow(current->hwnd, MONITOR_DEFAULTTONEAREST), &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &m) && m.dmDisplayFrequency > 1) current->refresh = 1.0f / float(m.dmDisplayFrequency);
    if (current == &window) frame_times.refresh = current->refresh;
    BOOL smooth = FALSE;
    UINT kind = 0, order = FE_FONTSMOOTHINGORIENTATIONRGB;
    SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &smooth, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0, &kind, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHINGORIENTATION, 0, &order, 0);
    const bool upright = m.dmDisplayOrientation == DMDO_DEFAULT; // on a turned screen the stripes lie flat
    stripes = !smooth || kind != FE_FONTSMOOTHINGCLEARTYPE || !upright ? 0 : order == FE_FONTSMOOTHINGORIENTATIONBGR ? -1 : 1;
}
void remember_place() {
    if (!where || !window.hwnd || IsIconic(window.hwnd) || big_at_first) return;
    WINDOWPLACEMENT p{sizeof p};
    if (!GetWindowPlacement(window.hwnd, &p)) return;
    const RECT& r = p.rcNormalPosition;
    *where = {r.left, r.top, r.right - r.left, r.bottom - r.top, IsZoomed(window.hwnd) != 0};
}

void stop_graphics(Surface& s) {
    if (!s.swap) return;
    Use u(s);
    ImGui_ImplDX11_Shutdown();
    s.target.Reset(); s.swap.Reset();
    s.effect.Reset(); s.visual.Reset(); s.comp_target.Reset(); s.comp.Reset();
}
// Connecting to the graphics card takes far longer than drawing, so it is kept for a moment after its last use,
// and made when the mouse reaches the tray icon.
void release_device() {
    if (!device || window.swap || popup.swap) return;
    release_text();
    context->ClearState();
    context->Flush();
    context.Reset(); device.Reset();
}
void release_device_later() { SetTimer(window.hwnd, kCool, UINT(time::keep_graphics * 1000), nullptr); }
bool start_graphics(Surface& s) {
    if (s.swap) return true;
    Use u(s);
    if (!device && !create_device(&device, &context)) return false;
    ComPtr<IDXGIDevice1> dx;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(device.As(&dx)) || FAILED(dx->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) return false;
    dx->SetMaximumFrameLatency(2); // one picture is always ready in advance, so a busy PC does not make the motion stutter
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 3;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> made;
    if (&s == &window) {
        d.Scaling = DXGI_SCALING_NONE;
        if (FAILED(factory->CreateSwapChainForHwnd(device.Get(), s.hwnd, &d, nullptr, nullptr, &made))) return false;
        factory->MakeWindowAssociation(s.hwnd, DXGI_MWA_NO_ALT_ENTER);
    } else {
        RECT rc;
        GetClientRect(s.hwnd, &rc);
        d.Width = UINT(ImMax(1L, rc.right)); d.Height = UINT(ImMax(1L, rc.bottom));
        d.Scaling = DXGI_SCALING_STRETCH;
        d.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        if (FAILED(factory->CreateSwapChainForComposition(device.Get(), &d, nullptr, &made)) || FAILED(DCompositionCreateDevice(dx.Get(), IID_PPV_ARGS(&s.comp))) || FAILED(s.comp->CreateTargetForHwnd(s.hwnd, TRUE, &s.comp_target))
            || FAILED(s.comp->CreateVisual(&s.visual)) || FAILED(s.comp->CreateEffectGroup(&s.effect))) return false;
        s.visual->SetContent(made.Get());
        s.visual->SetEffect(s.effect.Get());
        s.comp_target->SetRoot(s.visual.Get());
    }
    if (!ImGui_ImplDX11_Init(device.Get(), context.Get())) return false;
    s.swap = made;
    s.was_idle = true;
    return true;
}
// The graphics driver was updated or reset. ImGui sends its textures again by itself.
void recover_graphics() {
    const bool a = window.swap != nullptr, b = popup.swap != nullptr;
    stop_graphics(window);
    stop_graphics(popup);
    release_device();
    for (int i = 0; i < 50 && ((a && !start_graphics(window)) || (b && !start_graphics(popup))); i++) Sleep(100);
    window.wake = popup.wake = 3;
}

// Windows tells which refresh each picture was shown at.
void count_missed(bool first) {
    static UINT since = 0;
    static DXGI_FRAME_STATISTICS seen{};
    IDXGISwapChain1* swap = window.swap.Get();
    if (first) { swap->GetLastPresentCount(&since); seen = {}; }
    DXGI_FRAME_STATISTICS s;
    if (FAILED(swap->GetFrameStatistics(&s)) || s.PresentCount < since || s.PresentCount == seen.PresentCount) return;
    if (seen.PresentCount) frame_times.missed += ImMax(0, int(s.PresentRefreshCount - seen.PresentRefreshCount) - int(s.PresentCount - seen.PresentCount));
    seen = s;
}

void hide_popup() {
    drawn_popup = open_popup = Popup::none;
    popup.shown = false;
    ShowWindow(popup.hwnd, SW_HIDE);
    stop_graphics(popup);
    release_device_later();
}
void draw_popup() {
    RECT rc;
    GetClientRect(popup.hwnd, &rc);
    const bool open = open_popup != Popup::none;
    ImGui::BeginDisabled(!open);
    host->popup(drawn_popup, {0, 0, float(rc.right), float(rc.bottom)}, popup_from_top);
    ImGui::EndDisabled();
    // It rises out of the taskbar, and leaves the same way but quicker.
    const float in = anim::to(ImHashStr("shown"), open ? 1.0f : 0.0f, open ? time::flyout : time::flyout_out);
    popup.effect->SetOpacity(in);
    popup.visual->SetOffsetY(reduced_motion ? 0 : px(size::flyout_rise) * (1 - in) * (popup_from_top ? -1 : 1));
    popup.comp->Commit();
    if (!open && in <= 0) shell.later.push_back([] { if (open_popup == Popup::none) hide_popup(); });
}

void render(Surface& s) {
    if (s.in_frame || !s.swap || !s.visible()) return;
    Use u(s);
    s.in_frame = true;
    RECT rc;
    GetClientRect(s.hwnd, &rc);
    DXGI_SWAP_CHAIN_DESC1 d;
    s.swap->GetDesc1(&d);
    const UINT w = UINT(ImMax(1L, rc.right)), h = UINT(ImMax(1L, rc.bottom));
    if (!s.target || d.Width != w || d.Height != h) {
        s.target.Reset();
        ComPtr<ID3D11Texture2D> back;
        if (FAILED(s.swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0)) || FAILED(s.swap->GetBuffer(0, IID_PPV_ARGS(&back))) || FAILED(device->CreateRenderTargetView(back.Get(), nullptr, &s.target))) {
            recover_graphics();
            s.in_frame = false;
            return;
        }
    }
    const bool main = &s == &window;
    auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - s.last).count();
    s.last = now;
    if (main && !s.was_idle) { frame_times.interval[frame_times.at] = dt; }
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    // After a pause the elapsed time says nothing about the motion that starts now.
    // Pictures reach the screen in even steps, even when this thread woke up a little early or late. So motion moves
    // in whole refreshes, and the rest is carried over.
    const float step = s.refresh;
    s.owed = s.was_idle ? 0 : s.owed + ImMin(dt, 0.1f);
    const float steps = s.was_idle ? 1.0f : s.owed < -2 * step ? 0.0f : ImMax(1.0f, ImFloor(s.owed / step + 0.25f));
    if (!s.was_idle) s.owed -= steps * step;
    ImGui::GetIO().DeltaTime = ImClamp(steps * step, 0.0005f, 0.1f);
    const bool first = s.was_idle;
    s.was_idle = false;
    ImGui::NewFrame();
    anim::new_frame(ImGui::GetIO().DeltaTime);
    smooth_text();
    if (main) host->frame(); else draw_popup();
    ImGui::Render();
    ImVec4 c = main ? ImGui::ColorConvertU32ToFloat4(color::canvas) : ImVec4();
    context->OMSetRenderTargets(1, s.target.GetAddressOf(), nullptr);
    context->ClearRenderTargetView(s.target.Get(), &c.x);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    if (main) {
        frame_times.work[frame_times.at] = std::chrono::duration<float>(std::chrono::steady_clock::now() - now).count();
        frame_times.at = (frame_times.at + 1) % IM_ARRAYSIZE(frame_times.work);
    }
    HRESULT hr = s.swap->Present(1, 0);
    if (main) count_missed(first);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) recover_graphics();
    if (hr == DXGI_STATUS_OCCLUDED) Sleep(50);
    s.in_frame = false;
}

void show_window() {
    popup_closed = 0;
    open_popup = Popup::none;
    if (!start_graphics(window)) return;
    Use u(window);
    const bool first = !window.shown;
    window.shown = true;
    window.wake = 3;
    if (first && !window.minimized) render(window); // the picture is ready before the window shows
    if (IsIconic(window.hwnd)) ShowWindow(window.hwnd, SW_RESTORE);
    else if (first) ShowWindow(window.hwnd, std::exchange(big_at_first, false) ? SW_SHOWMAXIMIZED : SW_SHOW);
    SetForegroundWindow(window.hwnd);
    popup.wake = 3;
}
void hide_window() {
    Use u(window);
    remember_place();
    ShowWindow(window.hwnd, SW_HIDE);
    window.shown = false;
    ImGui::GetIO().ClearInputKeys();
    ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    stop_graphics(window);
    release_device_later();
    window.last = std::chrono::steady_clock::now();
}

void show_popup(Popup what, bool keyboard) {
    Use u(popup);
    const RECT icon = tray::where();
    POINT at{(icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2};
    if (what == Popup::menu && !keyboard) GetCursorPos(&at);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& work = mi.rcWork;
    if (popup.swap) hide_popup();
    SetWindowPos(popup.hwnd, HWND_TOPMOST, work.left, work.top, 1, 1, SWP_NOACTIVATE); // on that screen first, for its scaling
    scale = dpi_of(popup.hwnd) / 96.0f;
    read_screen();
    const ImVec2 full = host->popup_size(what);
    const int w = int(full.x), h = int(full.y), edge = int(px(size::flyout_edge)), room = int(px(size::flyout_shadow));
    // `room` is the transparent margin for the shadow; what is visible keeps its distance from the taskbar and the screen edge.
    popup_from_top = work.top > mi.rcMonitor.top;
    const int gap = what == Popup::menu ? int(px(size::half)) : edge, inside_w = w - room * 2, inside_h = h - room * 2;
    int x = what == Popup::menu ? at.x : at.x - inside_w / 2, y = popup_from_top ? (what == Popup::menu ? at.y : work.top + gap) : (what == Popup::menu ? at.y : work.bottom - gap) - inside_h;
    x = ImClamp(x, int(work.left) + edge, ImMax(int(work.left) + edge, int(work.right) - edge - inside_w));
    y = ImClamp(y, int(work.top) + gap, ImMax(int(work.top) + gap, int(work.bottom) - gap - inside_h));
    SetWindowPos(popup.hwnd, HWND_TOPMOST, x - room, y - room, w, h, SWP_NOACTIVATE);
    open_popup = drawn_popup = what;
    if (!start_graphics(popup)) { open_popup = drawn_popup = Popup::none; return; }
    { Use m(window); host->popup_opened(what, keyboard); }
    ImGui::GetIO().ClearInputKeys();
    ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    anim::new_frame(0);
    anim::jump(ImHashStr("shown"), 0);
    popup.shown = true;
    popup.wake = 3;
    render(popup);
    ShowWindow(popup.hwnd, SW_SHOWNA);
    SetForegroundWindow(popup.hwnd);
}

bool key_down() {
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; k++) if (ImGui::IsKeyDown(ImGuiKey(k))) return true;
    return false;
}

LRESULT hit_test(LPARAM lp) {
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(window.hwnd, &p);
    RECT rc;
    GetClientRect(window.hwnd, &rc);
    ImVec2 at(float(p.x), float(p.y));
    if (!IsZoomed(window.hwnd) && p.y < resize_border() / 2) return p.x < resize_border() ? HTTOPLEFT : p.x > rc.right - resize_border() ? HTTOPRIGHT : HTTOP;
    if (shell.maximize_button.Contains(at)) return HTMAXBUTTON;
    if (p.y >= px(size::title_bar)) return HTCLIENT;
    for (auto& r : shell.controls) if (r.Contains(at)) return HTCLIENT;
    return HTCAPTION;
}

void on_tray(UINT event) {
    switch (event) {
    case WM_MOUSEMOVE:
        if (!device) create_device(&device, &context);
        release_device_later();
        break;
    case WM_LBUTTONDOWN: // this click has already closed the flyout by taking the focus from it
        closed_by_click = open_popup == Popup::flyout || (popup_closed && GetTickCount64() - popup_closed < 300);
        was_double = false;
        break;
    case WM_LBUTTONDBLCLK: was_double = true; show_window(); break;
    case NIN_SELECT:
        if (was_double) break;
        if (!closed_by_click) show_popup(Popup::flyout, false); else { open_popup = Popup::none; popup.wake = 3; }
        break;
    case NIN_KEYSELECT: show_popup(Popup::flyout, true); break;
    case WM_CONTEXTMENU: show_popup(Popup::menu, GetKeyState(VK_SHIFT) < 0 || GetKeyState(VK_APPS) < 0); break;
    }
}

LRESULT CALLBACK popup_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (!popup.imgui || !popup.hwnd) return DefWindowProcW(h, m, w, l);
    Use u(popup);
    if (m != WM_NCHITTEST) popup.wake = 3;
    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return 1;
    switch (m) {
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && open_popup != Popup::none) { popup_closed = GetTickCount64(); open_popup = Popup::none; }
        return 0;
    case WM_CLOSE: open_popup = Popup::none; return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect(h, nullptr); return 0;
    case WM_SYSCOMMAND: if ((w & 0xFFF0) == SC_KEYMENU) return 0; break;
    }
    return DefWindowProcW(h, m, w, l);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    window.hwnd = h;
    if (!window.imgui) return DefWindowProcW(h, m, w, l);
    Use u(window);
    if (m == taskbar_created) { tray::again(); return 0; }
    if (m == show_again) { if (shell.quit) return 0; show_window(); return 1; } // the answer tells the second start that it is done
    {
        if (m != WM_TIMER && m != WM_NCHITTEST) window.wake = 3;
        if (m != WM_SETCURSOR || LOWORD(l) == HTCLIENT) if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return 1;
    }
    switch (m) {
    case WM_NCCALCSIZE:
        if (w) {
            // Keep the borders Windows draws and resizes on the sides, and take over the title bar.
            RECT& r = reinterpret_cast<NCCALCSIZE_PARAMS*>(l)->rgrc[0];
            const LONG top = r.top;
            DefWindowProcW(h, m, w, l);
            r.top = top + (IsZoomed(h) ? resize_border() : 0);
            if (IsZoomed(h)) {
                // An automatically hidden taskbar only comes back if a line of pixels is left free for it.
                MONITORINFO mi{sizeof mi};
                GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
                for (UINT edge : {ABE_BOTTOM, ABE_TOP, ABE_LEFT, ABE_RIGHT}) {
                    APPBARDATA a{sizeof a};
                    a.uEdge = edge; a.rc = mi.rcMonitor;
                    if (!SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &a)) continue;
                    if (edge == ABE_BOTTOM) r.bottom -= 2; else if (edge == ABE_TOP) r.top += 2; else if (edge == ABE_LEFT) r.left += 2; else r.right -= 2;
                }
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: {
        LRESULT side = DefWindowProcW(h, m, w, l);
        if (side == HTLEFT || side == HTRIGHT || side == HTBOTTOM || side == HTBOTTOMLEFT || side == HTBOTTOMRIGHT || side == HTTOPLEFT || side == HTTOPRIGHT) return side;
        return hit_test(l);
    }
    case WM_NCLBUTTONDOWN: case WM_NCLBUTTONDBLCLK: if (w == HTMAXBUTTON) return 0; break;
    case WM_NCLBUTTONUP: if (w == HTMAXBUTTON) { shell.toggle_maximize = true; return 0; } break;
    case WM_NCRBUTTONUP:
        if (w == HTCAPTION) {
            HMENU menu = GetSystemMenu(h, FALSE);
            const bool big = IsZoomed(h);
            EnableMenuItem(menu, SC_RESTORE, big ? MF_ENABLED : MF_GRAYED);
            EnableMenuItem(menu, SC_MOVE, big ? MF_GRAYED : MF_ENABLED);
            EnableMenuItem(menu, SC_SIZE, big ? MF_GRAYED : MF_ENABLED);
            EnableMenuItem(menu, SC_MAXIMIZE, big ? MF_GRAYED : MF_ENABLED);
            if (int cmd = TrackPopupMenu(menu, TPM_RETURNCMD, GET_X_LPARAM(l), GET_Y_LPARAM(l), 0, h, nullptr)) PostMessageW(h, WM_SYSCOMMAND, cmd, 0);
            return 0;
        }
        break;
    case WM_GETMINMAXINFO: {
        RECT frame{};
        AdjustWindowRectEx(&frame, WS_OVERLAPPEDWINDOW, FALSE, 0);
        auto& t = reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize;
        t = {LONG(px(size::min_w)) + frame.right - frame.left, LONG(px(size::min_h)) + frame.bottom};
        return 0;
    }
    case WM_DPICHANGED: {
        scale = HIWORD(w) / 96.0f;
        const RECT& r = *reinterpret_cast<RECT*>(l);
        SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SIZE:
        window.minimized = w == SIZE_MINIMIZED;
        if (!window.minimized) shell.maximized = w == SIZE_MAXIMIZED;
        render(window);
        return 0;
    case WM_ENTERSIZEMOVE: SetTimer(h, 1, USER_TIMER_MINIMUM, nullptr); return 0; // Windows runs its own loop while dragging
    case WM_EXITSIZEMOVE: KillTimer(h, 1); return 0;
    case WM_TIMER:
        if (w == kCool) { KillTimer(h, kCool); release_device(); } else render(window);
        return 0;
    case WM_ACTIVATE: shell.active = LOWORD(w) != WA_INACTIVE; shell.focused_now |= shell.active; break;
    case kWake: popup.wake = 3; return 0; // the window's own is set above
    case tray::kMessage: on_tray(LOWORD(l)); return 0;
    case WM_MOVE: read_screen(); return 0;
    case WM_DISPLAYCHANGE: read_screen(); tray::again(); break;
    case WM_SETTINGCHANGE: read_motion_setting(); read_screen(); if (l && !lstrcmpW(reinterpret_cast<LPCWSTR>(l), L"ImmersiveColorSet")) tray::again(); break;
    case WM_DEVICECHANGE: // a drive came or went
        if ((w == DBT_DEVICEARRIVAL || w == DBT_DEVICEREMOVECOMPLETE) && l && reinterpret_cast<DEV_BROADCAST_HDR*>(l)->dbch_devicetype == DBT_DEVTYP_VOLUME) host->drives_changed();
        break;
    case WM_CLOSE: if (window.shown) shell.close = true; else shell.quit = true; return 0;
    case WM_ENDSESSION: if (w) { remember_place(); host->ending(); } return 0; // Windows ends the program right after this
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect(h, nullptr); render(window); return 0;
    case WM_SYSCOMMAND: if ((w & 0xFFF0) == SC_KEYMENU) return 0; break; // Alt alone must not freeze the window
    case WM_DESTROY: remember_place(); tray::remove(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
} // namespace

void wake_up() { if (window.hwnd) PostMessageW(window.hwnd, kWake, 0, 0); }
void close_popup() { open_popup = Popup::none; popup.wake = 3; }

static std::filesystem::path pick(bool save, bool folder, const wchar_t* title, const wchar_t* kind, const wchar_t* pattern, const wchar_t* name) {
    ComPtr<IFileDialog> d;
    if (FAILED(CoCreateInstance(save ? CLSID_FileSaveDialog : CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return {};
    DWORD o = 0;
    d->GetOptions(&o);
    d->SetOptions(o | FOS_FORCEFILESYSTEM | (folder ? DWORD(FOS_PICKFOLDERS) : 0) | (save ? DWORD(FOS_OVERWRITEPROMPT) : DWORD(FOS_PATHMUSTEXIST)));
    d->SetTitle(title);
    if (pattern) { COMDLG_FILTERSPEC f{kind, pattern}; d->SetFileTypes(1, &f); }
    if (name) { d->SetFileName(name); d->SetDefaultExtension(std::filesystem::path(name).extension().c_str() + 1); }
    ComPtr<IShellItem> item;
    PWSTR path = nullptr;
    if (FAILED(d->Show(window.hwnd)) || FAILED(d->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    std::filesystem::path p = path;
    CoTaskMemFree(path);
    return p;
}
std::filesystem::path pick_folder(const wchar_t* title) { return pick(false, true, title, nullptr, nullptr, nullptr); }
std::filesystem::path pick_file(const wchar_t* title, const wchar_t* kind, const wchar_t* pattern) { return pick(false, false, title, kind, pattern, nullptr); }
std::filesystem::path pick_save(const wchar_t* title, const wchar_t* kind, const wchar_t* pattern, const wchar_t* name) { return pick(true, false, title, kind, pattern, name); }
void show_in_explorer(const std::filesystem::path& p) {
    std::error_code e;
    if (std::filesystem::is_directory(p, e)) { ShellExecuteW(window.hwnd, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
    if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(p.c_str())) { SHOpenFolderAndSelectItems(id, 0, nullptr, 0); ILFree(id); }
}
void open_page(const std::string& https) { ShellExecuteW(window.hwnd, L"open", std::wstring(https.begin(), https.end()).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
void open_text(const std::filesystem::path& p) { ShellExecuteW(window.hwnd, nullptr, p.c_str(), nullptr, nullptr, SW_SHOWNORMAL); }

int run_window(const Host& h, Place& place, bool in_tray) {
    host = &h;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    read_motion_setting();
    for (Surface* s : {&popup, &window}) {
        s->motion = anim::new_state();
        use(*s);
        setup_imgui();
        s->imgui = ImGui::GetCurrentContext();
        s->fonts = fonts;
    }
    taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    show_again = RegisterWindowMessageW(kShowMessage);
    WNDCLASSEXW c{sizeof c};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(c.hInstance, MAKEINTRESOURCEW(app_icon));
    c.hbrBackground = CreateSolidBrush(color::canvas & 0xFFFFFF);
    c.lpszClassName = kWindowClass;
    RegisterClassExW(&c);
    c.lpfnWndProc = popup_proc;
    c.hbrBackground = nullptr;
    c.lpszClassName = L"DJSyncFlyout";
    RegisterClassExW(&c);
    c.lpszClassName = kWindowClass;
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO mi{sizeof mi};
    // Back to where it was, if that place is still on a screen.
    const RECT was{place.x, place.y, place.x + place.w, place.y + place.h};
    const bool known = place.w > 0 && MonitorFromPoint({place.x + place.w / 2, place.y + 24}, MONITOR_DEFAULTTONULL);
    GetMonitorInfoW(known ? MonitorFromRect(&was, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &mi);
    HWND hwnd = window.hwnd = CreateWindowExW(0, c.lpszClassName, h.title, WS_OVERLAPPEDWINDOW, mi.rcWork.left + 8, mi.rcWork.top + 8, 400, 300, nullptr, nullptr, c.hInstance, nullptr);
    popup.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOREDIRECTIONBITMAP, L"DJSyncFlyout", h.title, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, c.hInstance, nullptr);
    if (!hwnd || !popup.hwnd) return 1;
    SetPropW(hwnd, h.mark.c_str(), HANDLE(1));
    scale = dpi_of(hwnd) / 96.0f;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* dark frame */, &dark, sizeof dark);
    COLORREF edge = color::line & 0xFFFFFF;
    DwmSetWindowAttribute(hwnd, 34 /* border color, Windows 11 only */, &edge, sizeof edge);
    MARGINS shadow{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(hwnd, &shadow);
    ImGui_ImplWin32_Init(hwnd);
    { Use u(popup); ImGui_ImplWin32_Init(popup.hwnd); }
    if (!start_graphics(window)) { MessageBoxW(nullptr, L"DJSync could not start its graphics. Update your graphics driver, then try again.", h.title, MB_ICONERROR); return 1; }
    const RECT& area = mi.rcWork;
    RECT outer{0, 0, LONG(px(size::window_w)), LONG(px(size::window_h))};
    AdjustWindowRectEx(&outer, WS_OVERLAPPEDWINDOW, FALSE, 0);
    const int w = ImMin(int(outer.right - outer.left), int(area.right - area.left)), high = ImMin(int(outer.bottom), int(area.bottom - area.top));
    SetWindowPos(hwnd, nullptr, area.left + (area.right - area.left - w) / 2, area.top + (area.bottom - area.top - high) / 2, w, high, SWP_NOZORDER | SWP_FRAMECHANGED);
    if (known) {
        WINDOWPLACEMENT p{sizeof p};
        GetWindowPlacement(hwnd, &p);
        p.rcNormalPosition = was;
        p.showCmd = SW_HIDE;
        SetWindowPlacement(hwnd, &p);
    }
    where = &place;
    read_screen();
    window.last = std::chrono::steady_clock::now();
    // Drawing needs little time, but at the right moment.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    DWORD task = 0;
    AvSetMmThreadCharacteristicsW(L"Window Manager", &task);
    if (in_tray) {
        big_at_first = place.maximized && known;
        stop_graphics(window);
        release_device();
    } else {
        window.shown = true;
        render(window); // the first picture is ready before the window shows
        ShowWindow(hwnd, place.maximized && known ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    }
    window.wake = 3;

    for (MSG msg{};;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                for (Surface* s : {&popup, &window}) {
                    stop_graphics(*s);
                    use(*s);
                    ImGui_ImplWin32_Shutdown();
                    ImGui::DestroyContext();
                }
                release_device();
                current = nullptr;
                return int(msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        use(window);
        if (!shell.later.empty()) {
            auto run = std::move(shell.later);
            shell.later.clear();
            for (auto& f : run) f();
            window.wake = 3;
            window.was_idle = true;
        }
        if (std::exchange(shell.minimize, false)) { ShowWindow(hwnd, SW_MINIMIZE); continue; }
        if (std::exchange(shell.toggle_maximize, false)) { ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); continue; }
        if (std::exchange(shell.close, false)) { h.closing(); window.wake = 3; }
        if (std::exchange(shell.hide, false)) { hide_window(); continue; }
        if (std::exchange(shell.show, false)) { show_window(); continue; }
        if (shell.quit) { DestroyWindow(popup.hwnd); DestroyWindow(hwnd); continue; }
        const TrayState icon = h.tray();
        tray::show(hwnd, icon.text, icon.alert);
        auto busy = [](Surface& s) {
            if (!s.visible()) return false;
            use(s);
            if (!GImGui->InputEventsQueue.empty()) s.wake = 3; // a quick burst of input is handled over several frames
            return s.wake > 0 || anim::active() || ImGui::IsAnyMouseDown() || key_down();
        };
        const bool draw_popup_now = busy(popup), draw_window_now = busy(window);
        // Nobody sees the window: finished work is still picked up, without drawing anything.
        if (!window.visible() && (window.wake > 0 || anim::active())) {
            const auto now = std::chrono::steady_clock::now();
            anim::pass(std::chrono::duration<float>(now - window.last).count());
            window.last = now;
            window.wake = 0;
            h.unseen();
            continue;
        }
        if (draw_window_now) { if (window.wake > 0) window.wake--; render(window); }
        if (draw_popup_now) { if (popup.wake > 0) popup.wake--; render(popup); }
        if (draw_window_now || draw_popup_now) continue;
        // Nothing moves: sleep until something happens. A text cursor still has to blink.
        window.was_idle = popup.was_idle = true;
        const bool typing = window.visible() && shell.active && ImGui::GetIO().WantTextInput;
        if (MsgWaitForMultipleObjectsEx(0, nullptr, typing ? DWORD(time::caret_wake * 1000) : INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_TIMEOUT) render(window);
    }
}

} // namespace ui
