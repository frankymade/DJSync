#pragma once
#ifndef RC_INVOKED
#include "ui/theme.hpp"
#include <vector>
namespace ui {
void load_fonts(); // from the exe; call once after ImGui is created
}
#endif
#define font_regular 101
#define font_medium 102
#define font_semibold 103
#define font_display 104
#define font_icons 105
