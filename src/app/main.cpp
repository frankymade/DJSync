#include "app/worker.hpp"
#include "core/library.hpp"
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

// Starts the new exe, which waits until this one has ended. If it fails right away, the old one comes back.
static int start_new_version(bool in_tray) {
    const std::filesystem::path exe = djsync::own_exe();
    std::wstring line = GetCommandLineW();
    if (const size_t at = line.find(L" --tray"); at != line.npos) line.erase(at, 7);
    if (in_tray) line += L" --tray";
    PROCESS_INFORMATION p{};
    auto start = [&] {
        STARTUPINFOW s{sizeof s};
        std::wstring l = line;
        return CreateProcessW(exe.c_str(), l.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &s, &p) != 0;
    };
    DWORD code = 1;
    if (start()) {
        AllowSetForegroundWindow(p.dwProcessId);
        const bool ended = WaitForSingleObject(p.hProcess, 10000) == WAIT_OBJECT_0;
        if (!ended || (GetExitCodeProcess(p.hProcess, &code) && code == 0)) return 0;
    }
    try { djsync::undo_update(exe); } catch (const std::exception&) {
        MessageBoxW(nullptr, L"The new version of DJSync did not start. Download DJSync again from its page on GitHub. Your cues were not changed.", L"DJSync", MB_ICONERROR);
        return 1;
    }
    MessageBoxW(nullptr, L"The new version did not start, so DJSync went back to the old one. Your cues were not changed. Try the update again later.", L"DJSync", MB_ICONWARNING);
    return start() ? 0 : 1;
}

// DJSync.exe [--tray] [--data <folder>] [--rekordbox <master.db>] [--serato <library>] [--frame-log <file>] [--startup-root <registry key>] [--desktop <folder>] [--update-from <address of the releases>] [--rekordbox-process <name.exe>]
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    if (!supported_windows()) {
        MessageBoxW(nullptr, L"DJSync needs Windows 10 (version 1809 or later) or Windows 11.", L"DJSync", MB_ICONINFORMATION);
        return 1;
    }
    std::filesystem::path data, rekordbox, serato, frame_log;
    std::string releases = djsync::kReleases;
    bool in_tray = false, counts = false;
    int n = 0;
    wchar_t** a = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; i < n; i++) {
        const std::wstring_view k = a[i];
        if (k == L"--tray") { in_tray = true; continue; }
        if (i + 1 == n) break;
        if (k == L"--data") data = a[++i]; else if (k == L"--rekordbox") rekordbox = a[++i]; else if (k == L"--serato") serato = a[++i]; else if (k == L"--frame-log") frame_log = a[++i]; else if (k == L"--startup-root") djsync::startup_root = a[++i]; else if (k == L"--desktop") djsync::desktop_folder = a[++i]; else if (k == L"--update-from") { releases = djsync::utf8(a[++i]); counts = true; } else if (k == L"--rekordbox-process") { static std::wstring name; name = a[++i]; djsync::rekordbox_exe = name.c_str(); }
    }
    LocalFree(a);
    if (data.empty()) {
        counts = true;
        PWSTR p = nullptr;
        if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) return 1;
        data = std::filesystem::path(p) / "DJSync";
        CoTaskMemFree(p);
    }
    // One DJSync per data folder. A second start only brings up the window of the first.
    const std::string id = djsync::path_key(data);
    djsync::Sha256 h;
    h.add(id);
    const std::string name = djsync::hex(h.done()).substr(0, 32);
    const std::wstring title = L"DJSync " + std::wstring(name.begin(), name.end());
    HANDLE only = CreateMutexW(nullptr, FALSE, (L"Local\\" + title).c_str());
    bool first = !only;
    for (int i = 0; i < 300 && !first; i++) {
        const DWORD r = WaitForSingleObject(only, 50);
        if (r != WAIT_TIMEOUT) { first = true; break; } // also when the other one ends right now: then this one takes over
        for (HWND w = nullptr; !in_tray && (w = FindWindowExW(nullptr, w, ui::kWindowClass, nullptr)) != nullptr;) {
            if (!GetPropW(w, title.c_str())) continue;
            DWORD process = 0;
            DWORD_PTR shown = 0;
            GetWindowThreadProcessId(w, &process);
            AllowSetForegroundWindow(process);
            if (SendMessageTimeoutW(w, RegisterWindowMessageW(ui::kShowMessage), 0, 0, SMTO_ABORTIFHUNG, 5000, &shown) && shown) return 0;
        }
    }
    if (!first) return 0;
    std::vector<float> log;
    app::App app;
    app::Worker worker(app, data, rekordbox, serato, releases, counts);
    ui::Host host;
    host.title = L"DJSync";
    host.mark = title;
    host.frame = [&] {
        app.frame();
        const auto& f = ui::frame_times;
        const int last = (f.at + IM_ARRAYSIZE(f.interval) - 1) % IM_ARRAYSIZE(f.interval);
        if (!frame_log.empty()) { log.push_back(f.interval[f.at] * 1000); log.push_back(f.work[last] * 1000); log.push_back(float(app.folders.empty() ? 0 : app.folders[0]->phase == app::Phase::syncing)); log.push_back(float(f.missed)); }
    };
    host.unseen = [&] { app.update(false); };
    host.tray = [&] { return ui::TrayState{app.tray_text(), app.needs_user()}; };
    host.popup_size = [&](ui::Popup p) { return app.popup_size(p); };
    host.popup_opened = [&](ui::Popup p, bool keyboard) { app.popup_opened(p, keyboard); };
    host.popup = [&](ui::Popup p, ImRect r, bool from_top) { app.popup(p, r, from_top); };
    host.closing = [&] { app.closing(); };
    host.ending = [&] { worker.shut_down(); };
    host.drives_changed = [&] { worker.drives_changed(); };
    const int r = ui::run_window(host, worker.place, in_tray);
    worker.shut_down();
    if (!frame_log.empty()) {
        std::ofstream o(frame_log);
        for (size_t i = 0; i + 3 < log.size(); i += 4) o << log[i] << "," << log[i + 1] << "," << log[i + 2] << "," << log[i + 3] << "\n";
    }
    if (worker.restart == app::Worker::Restart::no) return r;
    if (only) { ReleaseMutex(only); CloseHandle(only); }
    return start_new_version(worker.restart == app::Worker::Restart::tray);
}
