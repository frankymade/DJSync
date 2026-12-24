#include "ui/window.hpp"
#include "ui/fonts.hpp"
#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"
#include <Windows.h>
#include <windowsx.h>
#include <d3d11.h>
#include <avrt.h>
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
HWND hwnd = nullptr;
ComPtr<ID3D11Device> device;
ComPtr<ID3D11DeviceContext> context;
ComPtr<IDXGISwapChain1> swap;
ComPtr<ID3D11RenderTargetView> target;
std::function<void()> draw_frame;
bool in_frame = false, hidden = false;
int wake = 0; // frames still to draw after the last event, so hover and focus settle
std::chrono::steady_clock::time_point last;
bool was_idle = true;
float owed = 0; // time that passed and was not shown as motion yet
Place* where = nullptr;
constexpr UINT kWake = WM_APP + 1;

UINT dpi_of(HWND h) {
    static auto f = reinterpret_cast<UINT(WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32"), "GetDpiForWindow"));
    return f ? f(h) : 96;
}
int metric(int i, UINT dpi) {
    static auto f = reinterpret_cast<int(WINAPI*)(int, UINT)>(GetProcAddress(GetModuleHandleW(L"user32"), "GetSystemMetricsForDpi"));
    return f ? f(i, dpi) : GetSystemMetrics(i);
}
int resize_border() { UINT d = dpi_of(hwnd); return metric(SM_CYSIZEFRAME, d) + metric(SM_CXPADDEDBORDER, d); }

void read_motion_setting() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    windows_reduces_motion = !on;
}
// Its refresh rate, and how Windows smooths letters on it.
void read_screen() {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof mi;
    DEVMODEW m{};
    m.dmSize = sizeof m;
    if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &m) && m.dmDisplayFrequency > 1) frame_times.refresh = 1.0f / float(m.dmDisplayFrequency);
    BOOL smooth = FALSE;
    UINT kind = 0, order = FE_FONTSMOOTHINGORIENTATIONRGB;
    SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &smooth, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHINGTYPE, 0, &kind, 0);
    SystemParametersInfoW(SPI_GETFONTSMOOTHINGORIENTATION, 0, &order, 0);
    const bool upright = m.dmDisplayOrientation == DMDO_DEFAULT; // on a turned screen the stripes lie flat
    stripes = !smooth || kind != FE_FONTSMOOTHINGCLEARTYPE || !upright ? 0 : order == FE_FONTSMOOTHINGORIENTATIONBGR ? -1 : 1;
}
void remember_place() {
    if (!where || !hwnd || IsIconic(hwnd)) return;
    WINDOWPLACEMENT p{sizeof p};
    if (!GetWindowPlacement(hwnd, &p)) return;
    const RECT& r = p.rcNormalPosition;
    *where = {r.left, r.top, r.right - r.left, r.bottom - r.top, IsZoomed(hwnd) != 0};
}

bool create_graphics() {
    target.Reset(); swap.Reset(); context.Reset(); device.Reset();
    if (!create_device(&device, &context)) return false;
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
    d.Scaling = DXGI_SCALING_NONE;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(factory->CreateSwapChainForHwnd(device.Get(), hwnd, &d, nullptr, nullptr, &swap))) return false;
    factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    return ImGui_ImplDX11_Init(device.Get(), context.Get());
}
// The graphics driver was updated or reset. ImGui sends its textures again by itself.
void recover_graphics() {
    ImGui_ImplDX11_Shutdown();
    for (int i = 0; i < 50 && !create_graphics(); i++) Sleep(100);
    wake = 3;
}

// Windows tells which refresh each picture was shown at.
void count_missed(bool first) {
    static UINT since = 0;
    static DXGI_FRAME_STATISTICS seen{};
    if (first) { swap->GetLastPresentCount(&since); seen = {}; }
    DXGI_FRAME_STATISTICS s;
    if (FAILED(swap->GetFrameStatistics(&s)) || s.PresentCount < since || s.PresentCount == seen.PresentCount) return;
    if (seen.PresentCount) frame_times.missed += ImMax(0, int(s.PresentRefreshCount - seen.PresentRefreshCount) - int(s.PresentCount - seen.PresentCount));
    seen = s;
}

void render() {
    if (in_frame || !swap || hidden) return;
    in_frame = true;
    RECT rc;
    GetClientRect(hwnd, &rc);
    DXGI_SWAP_CHAIN_DESC1 d;
    swap->GetDesc1(&d);
    const UINT w = UINT(ImMax(1L, rc.right)), h = UINT(ImMax(1L, rc.bottom));
    if (!target || d.Width != w || d.Height != h) {
        target.Reset();
        ComPtr<ID3D11Texture2D> back;
        if (FAILED(swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0)) || FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&back))) || FAILED(device->CreateRenderTargetView(back.Get(), nullptr, &target))) {
            recover_graphics();
            in_frame = false;
            return;
        }
    }
    auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - last).count();
    last = now;
    if (!was_idle) { frame_times.interval[frame_times.at] = dt; }
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    // After a pause the elapsed time says nothing about the motion that starts now.
    // Pictures reach the screen in even steps, even when this thread woke up a little early or late. So motion moves
    // in whole refreshes, and the rest is carried over.
    const float step = frame_times.refresh;
    owed = was_idle ? 0 : owed + ImMin(dt, 0.1f);
    const float steps = was_idle ? 1.0f : owed < -2 * step ? 0.0f : ImMax(1.0f, ImFloor(owed / step + 0.25f));
    if (!was_idle) owed -= steps * step;
    ImGui::GetIO().DeltaTime = ImClamp(steps * step, 0.0005f, 0.1f);
    const bool first = was_idle;
    was_idle = false;
    ImGui::NewFrame();
    anim::new_frame(ImGui::GetIO().DeltaTime);
    smooth_text();
    draw_frame();
    ImGui::Render();
    ImVec4 c = ImGui::ColorConvertU32ToFloat4(color::canvas);
    context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    context->ClearRenderTargetView(target.Get(), &c.x);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    frame_times.work[frame_times.at] = std::chrono::duration<float>(std::chrono::steady_clock::now() - now).count();
    frame_times.at = (frame_times.at + 1) % IM_ARRAYSIZE(frame_times.work);
    HRESULT hr = swap->Present(1, 0);
    count_missed(first);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) recover_graphics();
    if (hr == DXGI_STATUS_OCCLUDED) Sleep(50);
    in_frame = false;
}

bool key_down() {
    for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; k++) if (ImGui::IsKeyDown(ImGuiKey(k))) return true;
    return false;
}

LRESULT hit_test(LPARAM lp) {
    POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    ScreenToClient(hwnd, &p);
    RECT rc;
    GetClientRect(hwnd, &rc);
    ImVec2 at(float(p.x), float(p.y));
    if (!IsZoomed(hwnd) && p.y < resize_border() / 2) return p.x < resize_border() ? HTTOPLEFT : p.x > rc.right - resize_border() ? HTTOPRIGHT : HTTOP;
    if (shell.maximize_button.Contains(at)) return HTMAXBUTTON;
    if (p.y >= px(size::title_bar)) return HTCLIENT;
    for (auto& r : shell.controls) if (r.Contains(at)) return HTCLIENT;
    return HTCAPTION;
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    hwnd = h;
    if (ImGui::GetCurrentContext()) {
        if (m != WM_TIMER && m != WM_NCHITTEST) wake = 3;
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
        hidden = w == SIZE_MINIMIZED;
        shell.maximized = w == SIZE_MAXIMIZED;
        if (!hidden && draw_frame) render();
        return 0;
    case WM_ENTERSIZEMOVE: SetTimer(h, 1, USER_TIMER_MINIMUM, nullptr); return 0; // Windows runs its own loop while dragging
    case WM_EXITSIZEMOVE: KillTimer(h, 1); return 0;
    case WM_TIMER: render(); return 0;
    case WM_ACTIVATE: shell.active = LOWORD(w) != WA_INACTIVE; shell.focused_now |= shell.active; break;
    case kWake: return 0; // `wake` is set above
    case WM_MOVE: read_screen(); return 0;
    case WM_DISPLAYCHANGE: read_screen(); break;
    case WM_SETTINGCHANGE: read_motion_setting(); read_screen(); break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: ValidateRect(h, nullptr); render(); return 0;
    case WM_SYSCOMMAND: if ((w & 0xFFF0) == SC_KEYMENU) return 0; break; // Alt alone must not freeze the window
    case WM_DESTROY: remember_place(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
} // namespace

void wake_up() { if (hwnd) PostMessageW(hwnd, kWake, 0, 0); }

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
    if (FAILED(d->Show(hwnd)) || FAILED(d->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) return {};
    std::filesystem::path p = path;
    CoTaskMemFree(path);
    return p;
}
std::filesystem::path pick_folder(const wchar_t* title) { return pick(false, true, title, nullptr, nullptr, nullptr); }
std::filesystem::path pick_file(const wchar_t* title, const wchar_t* kind, const wchar_t* pattern) { return pick(false, false, title, kind, pattern, nullptr); }
std::filesystem::path pick_save(const wchar_t* title, const wchar_t* kind, const wchar_t* pattern, const wchar_t* name) { return pick(true, false, title, kind, pattern, name); }
void show_in_explorer(const std::filesystem::path& p) {
    std::error_code e;
    if (std::filesystem::is_directory(p, e)) { ShellExecuteW(hwnd, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
    if (PIDLIST_ABSOLUTE id = ILCreateFromPathW(p.c_str())) { SHOpenFolderAndSelectItems(id, 0, nullptr, 0); ILFree(id); }
}

int run_window(const wchar_t* title, Place& place, const std::function<void()>& frame) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    read_motion_setting();
    setup_imgui();
    WNDCLASSEXW c{sizeof c};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hbrBackground = CreateSolidBrush(color::canvas & 0xFFFFFF);
    c.lpszClassName = L"DJSyncWindow";
    RegisterClassExW(&c);
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO mi{sizeof mi};
    // Back to where it was, if that place is still on a screen.
    const RECT was{place.x, place.y, place.x + place.w, place.y + place.h};
    const bool known = place.w > 0 && MonitorFromPoint({place.x + place.w / 2, place.y + 24}, MONITOR_DEFAULTTONULL);
    GetMonitorInfoW(known ? MonitorFromRect(&was, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &mi);
    CreateWindowExW(0, c.lpszClassName, title, WS_OVERLAPPEDWINDOW, mi.rcWork.left + 8, mi.rcWork.top + 8, 400, 300, nullptr, nullptr, c.hInstance, nullptr);
    if (!hwnd) return 1;
    scale = dpi_of(hwnd) / 96.0f;
    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* dark frame */, &dark, sizeof dark);
    COLORREF edge = color::line & 0xFFFFFF;
    DwmSetWindowAttribute(hwnd, 34 /* border color, Windows 11 only */, &edge, sizeof edge);
    MARGINS shadow{0, 0, 1, 0};
    DwmExtendFrameIntoClientArea(hwnd, &shadow);
    ImGui_ImplWin32_Init(hwnd);
    if (!create_graphics()) { MessageBoxW(nullptr, L"DJSync could not start its graphics. Update your graphics driver, then try again.", title, MB_ICONERROR); return 1; }
    const RECT& area = mi.rcWork;
    RECT outer{0, 0, LONG(px(size::window_w)), LONG(px(size::window_h))};
    AdjustWindowRectEx(&outer, WS_OVERLAPPEDWINDOW, FALSE, 0);
    const int w = ImMin(int(outer.right - outer.left), int(area.right - area.left)), h = ImMin(int(px(size::window_h) + outer.bottom - px(size::window_h)), int(area.bottom - area.top));
    SetWindowPos(hwnd, nullptr, area.left + (area.right - area.left - w) / 2, area.top + (area.bottom - area.top - h) / 2, w, h, SWP_NOZORDER | SWP_FRAMECHANGED);
    if (known) {
        WINDOWPLACEMENT p{sizeof p};
        GetWindowPlacement(hwnd, &p);
        p.rcNormalPosition = was;
        p.showCmd = SW_HIDE;
        SetWindowPlacement(hwnd, &p);
    }
    where = &place;
    read_screen();
    draw_frame = frame;
    last = std::chrono::steady_clock::now();
    render(); // the first picture is ready before the window shows
    // Drawing needs little time, but at the right moment.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    DWORD task = 0;
    AvSetMmThreadCharacteristicsW(L"Window Manager", &task);
    ShowWindow(hwnd, place.maximized && known ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    wake = 3;

    for (MSG msg{};;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                draw_frame = nullptr;
                ImGui_ImplDX11_Shutdown();
                ImGui_ImplWin32_Shutdown();
                ImGui::DestroyContext();
                return int(msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!shell.later.empty()) {
            auto run = std::move(shell.later);
            shell.later.clear();
            for (auto& f : run) f();
            wake = 3;
            was_idle = true;
        }
        if (shell.minimize) { shell.minimize = false; ShowWindow(hwnd, SW_MINIMIZE); continue; }
        if (shell.toggle_maximize) { shell.toggle_maximize = false; ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE); continue; }
        if (shell.close) { shell.close = false; DestroyWindow(hwnd); continue; }
        if (!GImGui->InputEventsQueue.empty()) wake = 3; // a quick burst of input is handled over several frames
        const bool busy = !hidden && (wake > 0 || anim::active() || ImGui::IsAnyMouseDown() || key_down());
        if (busy) { if (wake > 0) wake--; render(); continue; }
        // Nothing moves: sleep until something happens. A text cursor still has to blink.
        was_idle = true;
        const bool typing = !hidden && shell.active && ImGui::GetIO().WantTextInput;
        if (MsgWaitForMultipleObjectsEx(0, nullptr, typing ? DWORD(time::caret_wake * 1000) : INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_TIMEOUT) render();
    }
}

} // namespace ui
