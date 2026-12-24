#include "ui/tray.hpp"
#include "ui/theme.hpp"
#include <shellapi.h>
#include <cmath>
#include <vector>

namespace ui::tray {
namespace {
HWND owner = nullptr;
HICON icon = nullptr;
std::wstring text;
bool dot = false, there = false;

UINT dpi_of(HWND h) {
    static auto f = reinterpret_cast<UINT(WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32"), "GetDpiForWindow"));
    return f && h ? f(h) : 96;
}
bool light_taskbar() {
    DWORD v = 0, n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &n) == ERROR_SUCCESS && v != 0;
}
// The mark of DJSync in the ink of the taskbar, on whole pixels, at exactly the size Windows shows.
HICON draw() {
    const int n = MulDiv(16, int(dpi_of(FindWindowW(L"Shell_TrayWnd", nullptr))), 96);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof bi.bmiHeader, n, -n, 1, 32, BI_RGB};
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    std::vector<BYTE> none(size_t((n + 15) / 16 * 2 * n));
    HBITMAP mask = CreateBitmap(n, n, 1, 1, none.data());
    if (!bits || !mask) { DeleteObject(color); DeleteObject(mask); return nullptr; }
    const float w = std::round(n * 0.25f), gap = std::round(n * 0.125f), h = std::round(n * 0.625f), step = std::round(n * 0.25f), r = w / 2;
    const float x0 = std::floor((n - w * 2 - gap) / 2), y0 = std::floor((n - h - step) / 2), size = std::round(n * 0.375f);
    const unsigned ink = light_taskbar() ? 0x000000 : 0xFFFFFF, amber = (ui::color::accent & 255) << 16 | (ui::color::accent & 0xFF00) | (ui::color::accent >> 16 & 255);
    auto bar = [&](float x, float y, float l, float t) { // inside a bar with round ends
        const float cx = l + r, cy = ImClamp(y, t + r, t + h - r);
        return x >= l && x < l + w && (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
    };
    for (int py = 0; py < n; py++) for (int px = 0; px < n; px++) {
        int in = 0, on = 0;
        for (int s = 0; s < 64; s++) {
            const float x = float(px) + (float(s % 8) + 0.5f) / 8, y = float(py) + (float(s / 8) + 0.5f) / 8;
            const float d = std::hypot(x - (float(n) - size / 2), y - size / 2);
            if (dot && d <= size / 2) on++;
            else if ((!dot || d > size / 2 + 1) && (bar(x, y, x0, y0) || bar(x, y, x0 + w + gap, y0 + step))) in++;
        }
        static_cast<unsigned*>(bits)[py * n + px] = unsigned((in + on) * 255 / 64) << 24 | (on > in ? amber : ink);
    }
    ICONINFO i{TRUE, 0, 0, mask, color};
    HICON out = CreateIconIndirect(&i);
    DeleteObject(color);
    DeleteObject(mask);
    return out;
}
NOTIFYICONDATAW data() {
    NOTIFYICONDATAW d{sizeof d};
    d.hWnd = owner;
    d.uID = 1;
    d.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    d.uCallbackMessage = kMessage;
    d.hIcon = icon;
    wcsncpy_s(d.szTip, text.c_str(), _TRUNCATE);
    d.uVersion = NOTIFYICON_VERSION_4;
    return d;
}
void apply(bool redraw) {
    HICON old = nullptr;
    if (redraw || !icon) { old = icon; icon = draw(); }
    NOTIFYICONDATAW d = data();
    // Adding fails while Explorer is not ready; it announces itself later, and then this runs again.
    if (!there || !Shell_NotifyIconW(NIM_MODIFY, &d)) { there = Shell_NotifyIconW(NIM_ADD, &d); if (there) Shell_NotifyIconW(NIM_SETVERSION, &d); }
    if (old) DestroyIcon(old);
}
}

void show(HWND h, const std::string& tip, bool alert) {
    wchar_t w[128] = L"";
    MultiByteToWideChar(CP_UTF8, 0, tip.c_str(), -1, w, 127);
    if (owner == h && text == w && dot == alert && icon) return;
    const bool redraw = dot != alert;
    owner = h;
    text = w;
    dot = alert;
    apply(redraw);
}
void again() { if (owner) apply(true); }
void remove() {
    NOTIFYICONDATAW d = data();
    if (there) Shell_NotifyIconW(NIM_DELETE, &d);
    if (icon) DestroyIcon(icon);
    icon = nullptr; owner = nullptr; there = false;
}
RECT where() {
    NOTIFYICONIDENTIFIER i{sizeof i};
    i.hWnd = owner;
    i.uID = 1;
    RECT r{};
    if (SUCCEEDED(Shell_NotifyIconGetRect(&i, &r)) && r.right > r.left) return r;
    POINT p{};
    GetCursorPos(&p);
    return {p.x, p.y, p.x + 1, p.y + 1};
}

} // namespace ui::tray
