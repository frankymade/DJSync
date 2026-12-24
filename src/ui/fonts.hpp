#pragma once
#ifndef RC_INVOKED
#include "ui/theme.hpp"
#include <vector>
namespace ui {
void load_fonts(); // from the exe; call once after ImGui is created
float kerning(ImFont* f, float size, unsigned a, unsigned b); // how much closer b stands to a, in pixels
// Which way the colored stripes of the screen run: 1 red first, -1 blue first, 0 plain gray smoothing.
inline int stripes = 0;
void smooth_text(); // first thing in every frame: draws the letters of this frame with their edges on those stripes
void release_text(); // before the graphics device goes
}
#endif
#define font_regular 101
#define font_medium 102
#define font_semibold 103
#define font_display 104
#define font_icons 105
#define text_license 201
#define text_third_party 202
#define app_icon 1
