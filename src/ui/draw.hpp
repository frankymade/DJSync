#pragma once
#include "ui/anim.hpp"
#include <string>
#include <string_view>

namespace ui {

namespace icon {
constexpr const char *back = "\xEE\x81\x88", *search = "\xEE\x85\x91", *close = "\xEE\x86\xB2", *minimize = "\xEE\x84\x9C", *maximize = "\xEE\x85\xA7", *restore = "\xEE\x82\x9E",
    *check = "\xEE\x81\xAC", *warning = "\xEE\x86\x93", *clock = "\xEE\x82\x87", *sync = "\xEE\x85\x85", *down = "\xEE\x81\x82", *up = "\xEE\x81\x8A", *folder = "\xEE\x83\x97",
    *undo = "\xEE\x8A\xA1", *unlinked = "\xEE\x84\x84", *blocked = "\xEE\x81\x91", *lock = "\xEE\x84\x8B",
    *plus = "\xEE\x84\xBD", *more = "\xEE\x82\xB6", *next = "\xEE\x81\xAF", *trash = "\xEE\x86\x8E", *export_file = "\xEE\x8C\x98", *right = "\xEE\x81\x89";
}

ImU32 ink_on(ImU32 fill); // black or white, whichever reads better
float width(ImFont* f, float size, std::string_view s);
// Drawn on whole pixels, centered on `cy` by the height of its capitals. Returns the x where it ends.
float text(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float max_w = 0); // `max_w`: cut with an ellipsis
float digits(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float align = 0); // every digit as wide as the next
float digits_width(ImFont* f, float size, std::string_view s);
float numbers(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float max_w); // `digits`, or shortened `text` if there is no room
void icon_at(ImDrawList* d, const char* i, float cx, float cy, ImU32 c, float size = size::icon);

struct Hit { ImGuiID id; bool hovered, held, clicked, focused; float hover, press; ImRect r; };
Hit hit(const char* id, ImRect r, bool enabled = true); // an invisible control; everything visible is drawn by the caller
void focus_ring(ImDrawList* d, const Hit& h, float round);

// Everything drawn between these two fades and moves as one.
struct Group { ImDrawList* d; int from; };
Group group();
void end(Group g, float alpha, ImVec2 move = {}, float scale = 1, ImVec2 around = {});

float paragraph(ImDrawList* d, ImFont* f, float size, float x, float top, ImU32 c, std::string_view s, float max_w, bool centered = false); // wraps; returns the bottom
float paragraph_height(ImFont* f, float size, std::string_view s, float max_w);
void shadow(ImDrawList* d, ImRect r, float round, float alpha);
void glow(ImDrawList* d, ImVec2 middle, float radius); // soft light, strongest in the middle
void mark(ImDrawList* d, float x, float cy, float times, ImU32 c, float apart = 0); // DJSync's own: one cue, in both programs. `apart`: how far the two still have to go
bool link(const char* id, float right, float cy, std::string_view s); // ends at `right`

enum class Look { primary, quiet, plain };  // plain: only its plate on hover
bool button(const char* id, ImRect r, const char* label, const char* glyph, Look look, bool enabled = true); // no label: a square with an icon
float button_width(const char* label, const char* glyph = nullptr);
bool toggle(const char* id, ImVec2 right_middle, bool on);
bool checkbox(const char* id, float x, float cy, const char* label, bool on); // starts at `x`; its text takes clicks too
void caption_icon(ImDrawList* d, int which, ImVec2 middle, ImU32 c); // 0 minimize, 1 maximize, 2 restore, 3 close
void tooltip(ImVec2 anchor, std::string_view s, float alpha = 1); // centered above `anchor`

struct MenuItem { const char *label, *glyph; /* may be null */ bool enabled = true; };
ImVec2 menu_size(int items);
int menu_plate(ImVec2 top_left, const MenuItem* items, int n);           // only its picture and its clicks: the item chosen, or -1
void open_menu(const char* id);
int menu(const char* id, ImVec2 top_right, const MenuItem* items, int n); // the item chosen, or -1
bool by_keyboard();                                                       // the last click came from a key: do not animate

struct Segment { const char* label; int count; bool warn; };              // count -1: none
// Returns the index clicked, or -1.
int segments(const char* id, ImVec2 at, const Segment* s, int n, int selected, bool enabled = true);
float segments_width(const Segment* s, int n);
bool search_box(const char* id, ImRect r, char* buf, size_t n, const char* hint);

// A list that scrolls smoothly, with its own scrollbar.
class Scroller {
public:
    // Handles the wheel and the bar. Returns how far the content has moved up, in whole pixels.
    float run(const char* id, ImRect view, float content, float step);
    void draw();                                      // the bar, and the fade under whatever is above the list
    void go(float y) { to_ = y; jump_ = true; }       // at once
    void show(float top, float bottom);               // moves just enough to bring this part into view, at once
    float at() const { return s_.x; }
    bool over() const { return over_; }

private:
    Spring s_;
    ImRect view_;
    float to_ = 0, most_ = 0, content_ = 0, grab_ = -1;
    bool jump_ = true, over_ = false;
    Hit bar_{};
};

} // namespace ui
