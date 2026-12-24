#pragma once
#include "ui/draw.hpp"
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;

namespace ui {

// The custom title bar and Windows talk through this. The screen fills it in on every frame.
struct Shell {
    std::vector<ImRect> controls; // parts of the title bar that take clicks; the rest drags the window
    ImRect maximize_button;       // reported to Windows 11, which shows its snap menu over it
    bool maximized = false, active = true;
    bool minimize = false, toggle_maximize = false, close = false; // set by the title bar
    bool hide = false, show = false, quit = false; // the window goes to the tray, comes back, or DJSync ends
    bool focused_now = false;     // the window was just brought to the front
    std::vector<std::function<void()>> later; // run between two frames: dialogs of Windows have a loop of their own
};
extern Shell shell;

void setup_imgui(); // context, style and fonts; shared with the screenshot tool
bool create_device(ID3D11Device** device, ID3D11DeviceContext** context, bool software = false); // falls back to software when there is no usable GPU
void wake_up();                    // from any thread: draw a frame

// Where the window was. Zero width: not known yet.
struct Place { int x = 0, y = 0, w = 0, h = 0; bool maximized = false; };
struct FrameTimes { float interval[240], work[240]; int at = 0, missed = 0; float refresh = 1 / 60.0f; }; // seconds; `missed`: refreshes that really showed the old picture again, as Windows counts them
extern FrameTimes frame_times;

enum class Popup { none, flyout, menu }; // above the tray icon: left click, right click
// What the app does for its windows.
struct TrayState { std::string text; bool alert; };
struct Host {
    const wchar_t* title;
    std::wstring mark;                              // a property of the window, by which a second start finds it
    std::function<TrayState()> tray;                // what the icon shows
    std::function<void()> frame;                    // draws the window
    std::function<void()> unseen;                   // instead, while nobody can see it
    std::function<ImVec2(Popup)> popup_size;        // in pixels, with a margin for the shadow
    std::function<void(Popup, bool keyboard)> popup_opened;
    std::function<void(Popup, ImRect, bool from_top)> popup;
    std::function<void()> closing;                  // the user closed the window: hide it, or quit
    std::function<void()> ending;                   // Windows shuts down
    std::function<void()> drives_changed;
};
constexpr wchar_t kWindowClass[] = L"DJSyncWindow", kShowMessage[] = L"DJSync.Show"; // a second start sends this message to that window
int run_window(const Host& host, Place& place, bool in_tray);
void close_popup();

// Only from `shell.later`. Empty if the user cancelled.
std::filesystem::path pick_folder(const wchar_t* title);
std::filesystem::path pick_file(const wchar_t* title, const wchar_t* kind, const wchar_t* pattern);
std::filesystem::path pick_save(const wchar_t* title, const wchar_t* kind, const wchar_t* pattern, const wchar_t* name);
void show_in_explorer(const std::filesystem::path& p); // a folder is opened, a file is selected
void open_page(const std::string& https); // in the browser
void open_text(const std::filesystem::path& p); // in the program Windows uses for text files

} // namespace ui
