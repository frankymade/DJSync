#include "app/worker.hpp"
#include <Windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <fstream>

static bool supported_windows() {
    using Query = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW v{sizeof v};
    auto q = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll"), "RtlGetVersion"));
    return q && q(&v) == 0 && (v.dwMajorVersion > 10 || (v.dwMajorVersion == 10 && v.dwBuildNumber >= 17763));
}

// DJSync.exe [--data <folder>] [--rekordbox <master.db>] [--frame-log <file>]
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    if (!supported_windows()) {
        MessageBoxW(nullptr, L"DJSync needs Windows 10 (version 1809 or later) or Windows 11.", L"DJSync", MB_ICONINFORMATION);
        return 1;
    }
    std::filesystem::path data, rekordbox, frame_log;
    int n = 0;
    wchar_t** a = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; i + 1 < n; i += 2) {
        const std::wstring_view k = a[i];
        if (k == L"--data") data = a[i + 1]; else if (k == L"--rekordbox") rekordbox = a[i + 1]; else if (k == L"--frame-log") frame_log = a[i + 1];
    }
    LocalFree(a);
    if (data.empty()) {
        if (HWND other = FindWindowW(L"DJSyncWindow", nullptr)) { // already running: show that window
            if (IsIconic(other)) ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
            return 0;
        }
        PWSTR p = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) return 1;
        data = std::filesystem::path(p) / "DJSync";
        CoTaskMemFree(p);
    }
    std::vector<float> log;
    app::App app;
    app::Worker worker(app, data, rekordbox);
    const int r = ui::run_window(L"DJSync", worker.place, [&] {
        app.frame();
        const auto& f = ui::frame_times;
        const int last = (f.at + IM_ARRAYSIZE(f.interval) - 1) % IM_ARRAYSIZE(f.interval);
        if (!frame_log.empty()) { log.push_back(f.interval[f.at] * 1000); log.push_back(f.work[last] * 1000); log.push_back(float(app.folders.empty() ? 0 : app.folders[0]->phase == app::Phase::syncing)); log.push_back(float(f.missed)); }
    });
    if (!frame_log.empty()) {
        std::ofstream o(frame_log);
        for (size_t i = 0; i + 3 < log.size(); i += 4) o << log[i] << "," << log[i + 1] << "," << log[i + 2] << "," << log[i + 3] << "\n";
    }
    return r;
}
