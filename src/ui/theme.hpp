#pragma once
#include "imgui.h"
#include "imgui_internal.h"

// Every color, size, radius and timing in the app. Screens use these names and never a number of their own.
namespace ui {

constexpr ImU32 rgb(unsigned v, float a = 1) { return IM_COL32(v >> 16 & 255, v >> 8 & 255, v & 255, int(a * 255 + 0.5f)); }

namespace color {
constexpr ImU32 canvas = rgb(0x0D0D0F), bar = rgb(0x101012), surface = rgb(0x161619), raised = rgb(0x1C1C20), recessed = rgb(0x121215);
constexpr ImU32 line = rgb(0x222226), line_hover = rgb(0x3A3A42), fill = rgb(0x242428);
constexpr ImU32 text = rgb(0xFFFFFF), soft = rgb(0xC4C4CA), muted = rgb(0x8E8E97), dim = rgb(0x5E5E68);
constexpr ImU32 on_light = rgb(0x0D0D0F), light_hover = rgb(0xE4E4E8), light_press = rgb(0xCDCDD3);
constexpr ImU32 accent = rgb(0xFFB454);        // something needs attention, and nothing else
constexpr ImU32 focus = rgb(0xFFFFFF), shadow = rgb(0x000000, 0.10f);
constexpr ImU32 row_hover = rgb(0xFFFFFF, 0.035f), row_selected = rgb(0xFFFFFF, 0.075f);
constexpr ImU32 rail = rgb(0x2C2C32), rail_off = rgb(0x1C1C20);
constexpr ImU32 close_hover = rgb(0xC42B1C);   // what Windows uses
}

namespace size { // logical pixels, multiplied by the monitor scale when drawn
constexpr float window_w = 1280, window_h = 840, min_w = 960, min_h = 620;
constexpr float gap = 8, pad = 16, page = 24;
constexpr float title_bar = 48, caption_w = 46, control = 36, control_pad = 14;
constexpr float header = 88, toolbar = 52, list_head = 40, row = 52, inspector = 164;
constexpr float col_title_min = 236, col_title_max = 420, col_title_share = 0.25f, col_length = 56, col_status = 172, status_icon = 24;
constexpr float rail_gap = 18, rail_h = 2, cue_w = 4, cue_h = 12, cue_reach = 6, pad_badge = 20, pad_label_w = 84;
constexpr float scrollbar = 6, scrollbar_edge = 3, scrollbar_min = 32;
constexpr float icon = 16, icon_small = 14, hairline = 1, focus_ring = 2;
constexpr float search_w = 280, sync_w = 168, tooltip_h = 30, notice = 44, progress_up = 9, ghost = 0.25f, nav_pad = 12, rise = 8;
}

namespace radius { constexpr float control = 8, panel = 12, small = 6, pill = 2; }

namespace type { constexpr float eyebrow = 11, body = 13, strong = 15, brand = 17, title = 24; }

namespace time { // seconds
constexpr float hover = 0.12f, press = 0.10f, change = 0.20f, enter = 0.24f, scroll = 0.22f;
constexpr float travel = 0.50f, travel_bounce = 0.22f, stagger = 0.045f, segment = 0.30f;
constexpr float caret_wake = 0.25f, make_room = 0.09f;
}

struct Fonts { ImFont *regular, *medium, *semibold, *display, *icons; };
inline Fonts fonts{};
inline float scale = 1;
inline bool reduced_motion = false;

inline float px(float v) { return ImFloor(v * scale + 0.5f); }  // whole pixels at every scale
inline float line_px(float v) { return ImMax(1.0f, ImFloor(v * scale)); }

ImU32 fade(ImU32 c, float a);
ImU32 mix(ImU32 a, ImU32 b, float t);
void apply_style();

} // namespace ui
