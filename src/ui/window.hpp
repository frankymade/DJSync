#pragma once
#include "ui/draw.hpp"
#include <functional>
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
};
extern Shell shell;

void setup_imgui(); // context, style and fonts; shared with the screenshot tool
bool create_device(ID3D11Device** device, ID3D11DeviceContext** context, bool software = false); // falls back to software when there is no usable GPU
int run_window(const wchar_t* title, const std::function<void()>& frame);

} // namespace ui
