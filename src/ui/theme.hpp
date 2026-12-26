#pragma once
#include "imgui.h"
#include "imgui_internal.h"

// Every color, size, radius and timing in the app. Screens use these names and never a number of their own.
namespace ui {

constexpr ImU32 rgb(unsigned v, float a = 1) { return IM_COL32(v >> 16 & 255, v >> 8 & 255, v & 255, int(a * 255 + 0.5f)); }

namespace color {
constexpr ImU32 canvas = rgb(0x0D0D0F), bar = rgb(0x101012), surface = rgb(0x161619), raised = rgb(0x1C1C20), recessed = rgb(0x121215);
constexpr ImU32 line = rgb(0x222226), line_hover = rgb(0x3A3A42), fill = rgb(0x242428), backdrop = rgb(0x000000, 0.6f);
constexpr ImU32 text = rgb(0xFFFFFF), soft = rgb(0xC4C4CA), muted = rgb(0x8E8E97), dim = rgb(0x5E5E68);
constexpr ImU32 on_light = rgb(0x0D0D0F), light_hover = rgb(0xE4E4E8), light_press = rgb(0xCDCDD3);
constexpr ImU32 accent = rgb(0xFFB454);        // something needs attention, and nothing else
constexpr ImU32 hello[] = {rgb(0xE62828), rgb(0xE0641B), rgb(0xB4BE04), rgb(0x10B176), rgb(0x50B4FF)}; // the cues of the first screen
constexpr ImU32 selection = rgb(0xFFFFFF, 0.20f);
constexpr float off = 0.4f, close_press = 0.35f; // strength of a track that is left out, and of the pressed close button
constexpr float cue_min = 0.11f;                // least luminance of a cue on screen: 3 to 1 against the canvas
constexpr ImU32 focus = rgb(0xFFFFFF), shadow = rgb(0x000000, 0.012f), glow = rgb(0xFFFFFF, 0.13f);
constexpr ImU32 row_hover = rgb(0xFFFFFF, 0.035f), row_selected = rgb(0xFFFFFF, 0.075f);
constexpr ImU32 rail = rgb(0x2C2C32), rail_off = rgb(0x1C1C20);
constexpr ImU32 close_hover = rgb(0xC42B1C);   // what Windows uses
}

namespace size { // logical pixels, multiplied by the monitor scale when drawn
constexpr float window_w = 1280, window_h = 840, min_w = 960, min_h = 620;
constexpr float half = 4, gap = 8, step = 12, pad = 16, page = 24, wide = 32; // the spacing steps
constexpr float line = 20;                                                     // from one line of body text to the next
constexpr float pair = 10;                                                     // two lines around one middle: each this far from it
constexpr float column = 960;                                                  // pages without a cue strip do not get wider than this
constexpr float title_bar = 48, caption_w = 46, control = 36, control_pad = 14;
constexpr float header = 88, toolbar = 52, list_head = 40, row = 52, inspector = 180, inspector_comment = 28;
constexpr float col_title_min = 236, col_title_max = 420, col_title_share = 0.25f, col_length = 56, col_status = 172, status_icon = 24;
constexpr float rail_gap = 20, rail_h = 2, cue_w = 4, cue_h = 12, cue_reach = 6, pad_badge = 20, pad_label_w = 76;
constexpr float scrollbar = 6, scrollbar_edge = 3, scrollbar_min = 32;
constexpr float icon = 16, icon_small = 14, hairline = 1, focus_ring = 2;
constexpr float segment_in = 3;                 // between a group of choices and the plate on the chosen one
constexpr float hello_at[] = {0.02f, 0.21f, 0.46f, 0.63f, 0.88f};
constexpr float dialog_from = 0.96f;            // a dialog grows from this part of its size
constexpr float search_w = 280, search_left = 38, search_right = 34, search_icon = 20, search_share = 0.3f, sync_w = 184, tooltip_h = 30, notice = 44, progress_up = 9, ghost = 0.25f, nav_pad = 12, nav_h = 32, rise = 8;
constexpr float title_up = 13, title_down = 15;                                // a page title and the line under it, from the middle of the header
constexpr float button_min = 88, caption_icon = 10, brand_x = 21, badge_gap = 6, icon_big = 24;
constexpr float toggle_w = 40, toggle_h = 22, knob = 16;
constexpr float menu_w = 216, menu_row = 36, menu_pad = 6;
constexpr float dialog_w = 440, dialog_pad = 24, toast_h = 44, toast_up = 24, toast_max = 640;
constexpr float folder_row = 92, folder_gap = 12, setting_row = 72, stat = 96, small_row = 40, change_row = 64, section = 44, footer = 72;
constexpr float col_pad = 48, col_cue = 190, col_state = 250, pair_big = 10, col_use = 168, col_button = 104, chip = 10;
constexpr float pads_top = 34, pads_name = 64, pads_serato = 106, pads_rekordbox = 134, pads_comment = 162; // lines of the pad table, from its top
constexpr float bone = 8, bone_short = 30, bone_long = 84;                           // placeholders while loading
constexpr float tooltip_w = 380;
constexpr float flyout_w = 360, flyout_h = 520, flyout_edge = 12, flyout_shadow = 12, flyout_rise = 10, flyout_most = 4; // the small window above the tray
constexpr float update_w = 400;                                                      // the card about a new version
constexpr float about_w = 400, about_mark = 4, about_top = 48, about_glow = 104, about_apart = 1.5f;       // the card behind the logo: its mark is this many times the one in the title bar
constexpr float hello_w = 360, hello_h = 96, start_w = 680;
constexpr float checkbox = 18, checkbox_tick = 14, radio = 18, radio_dot = 8, hints = 4;                                // the folders to choose from in the setup
constexpr float overlay_w = 300, overlay_h = 96;
constexpr float shadow_layers = 8, shadow_step = 1, shadow_drop = 1;
}

namespace radius { constexpr float control = 8, panel = 12, small = 6, check = 5, pill = 2; }

namespace type { constexpr float eyebrow = 12, body = 14, strong = 16, brand = 17, title = 24; }

namespace time { // seconds
constexpr float hover = 0.12f, press = 0.10f, change = 0.20f, enter = 0.24f, scroll = 0.22f;
constexpr float travel = 0.50f, travel_bounce = 0.22f, stagger = 0.045f, segment = 0.30f;
constexpr float caret_wake = 0.25f, make_room = 0.09f;
constexpr float page = 0.22f, dialog = 0.20f, dialog_out = 0.14f, menu = 0.14f, toast = 4.5f, catch_up = 0.45f;
constexpr float flyout = 0.18f, flyout_out = 0.12f, keep_graphics = 5;
}

struct Fonts { ImFont *regular, *medium, *semibold, *display, *icons; };
inline Fonts fonts{};
inline float scale = 1;
inline bool reduced_motion = false, windows_reduces_motion = false;

inline float px(float v) { return ImFloor(v * scale + 0.5f); }  // whole pixels at every scale
inline float line_px(float v) { return ImMax(1.0f, ImFloor(v * scale)); }

ImU32 fade(ImU32 c, float a);
ImU32 mix(ImU32 a, ImU32 b, float t);
void apply_style();

} // namespace ui
