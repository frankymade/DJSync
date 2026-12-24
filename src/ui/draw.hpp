#pragma once
#include "ui/anim.hpp"
#include <string>
#include <string_view>

namespace ui {

namespace icon {
constexpr const char *back = "\xEE\x81\x88", *search = "\xEE\x85\x91", *close = "\xEE\x86\xB2", *minimize = "\xEE\x84\x9C", *maximize = "\xEE\x85\xA7", *restore = "\xEE\x82\x9E",
    *check = "\xEE\x81\xAC", *warning = "\xEE\x86\x93", *clock = "\xEE\x82\x87", *sync = "\xEE\x85\x85", *down = "\xEE\x81\x82", *up = "\xEE\x81\x8A", *folder = "\xEE\x83\x97",
    *undo = "\xEE\x8A\xA1", *unlinked = "\xEE\x84\x84", *blocked = "\xEE\x81\x91", *lock = "\xEE\x84\x8B";
}

ImU32 ink_on(ImU32 fill); // black or white, whichever reads better
float width(ImFont* f, float size, std::string_view s);
// Drawn on whole pixels, centered on `cy` by the height of its capitals. Returns the x where it ends.
float text(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float max_w = 0); // `max_w`: cut with an ellipsis
float digits(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float align = 0); // every digit as wide as the next
float digits_width(ImFont* f, float size, std::string_view s);
void icon_at(ImDrawList* d, const char* i, float cx, float cy, ImU32 c, float size = size::icon);

struct Hit { ImGuiID id; bool hovered, held, clicked, focused; float hover, press; ImRect r; };
Hit hit(const char* id, ImRect r, bool enabled = true); // an invisible control; everything visible is drawn by the caller
void focus_ring(ImDrawList* d, const Hit& h, float round);

enum class Look { primary, quiet };
bool button(const char* id, ImRect r, const char* label, const char* glyph, Look look, bool enabled = true);
void tooltip(ImVec2 anchor, std::string_view s, float alpha = 1); // centered above `anchor`

struct Segment { const char* label; int count; bool warn; };
// Returns the index clicked, or -1.
int segments(const char* id, ImVec2 at, const Segment* s, int n, int selected);
bool search_box(const char* id, ImRect r, char* buf, size_t n, const char* hint);

} // namespace ui
