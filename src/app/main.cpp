#include "app/app.hpp"
#include "ui/window.hpp"
#include <Windows.h>

static bool supported_windows() {
    using Query = LONG(WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW v{sizeof v};
    auto q = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll"), "RtlGetVersion"));
    return q && q(&v) == 0 && (v.dwMajorVersion > 10 || (v.dwMajorVersion == 10 && v.dwBuildNumber >= 17763));
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    if (!supported_windows()) {
        MessageBoxW(nullptr, L"DJSync needs Windows 10 (version 1809 or later) or Windows 11.", L"DJSync", MB_ICONINFORMATION);
        return 1;
    }
    // The screens run on made-up tracks until they are connected to the sync engine.
    static app::LibraryView view;
    app::fill_sample(view.lib, 1248);
    view.changed();
    app::SampleSync sync(view);
    return ui::run_window(L"DJSync", [&] {
        sync.step(ui::anim::dt());
        app::frame(view);
    });
}
