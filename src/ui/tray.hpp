#pragma once
#include <Windows.h>
#include <string>

// The icon next to the clock.
namespace ui::tray {

constexpr UINT kMessage = WM_APP + 2;
void show(HWND h, const std::string& tip, bool alert); // adds it, or changes what is different; `alert`: a dot, something needs the user
void again();                                         // Explorer restarted, or its colors or size changed
void remove();
RECT where();                                         // on the screen; the mouse if Windows does not say

} // namespace ui::tray
