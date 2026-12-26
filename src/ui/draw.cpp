#include "ui/draw.hpp"
#include "ui/fonts.hpp"
#include <cstdio>

namespace ui {

ImU32 fade(ImU32 c, float a) { return (c & ~IM_COL32_A_MASK) | ImU32((c >> IM_COL32_A_SHIFT) * ImSaturate(a) + 0.5f) << IM_COL32_A_SHIFT; }
ImU32 mix(ImU32 a, ImU32 b, float t) { return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), ImSaturate(t))); }

ImU32 ink_on(ImU32 c) {
    const float l = 0.299f * (c & 255) + 0.587f * (c >> 8 & 255) + 0.114f * (c >> 16 & 255);
    return l > 120 ? color::on_light : color::text;
}

void apply_style() {
    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();
    s.WindowPadding = s.FramePadding = s.ItemSpacing = {0, 0};
    s.WindowBorderSize = s.FrameBorderSize = 0;
    s.WindowMinSize = {1, 1};
    s.CircleTessellationMaxError = 0.15f;
    for (auto& c : s.Colors) c = {0, 0, 0, 0}; // nothing stock may show
    s.Colors[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(color::text);
    s.Colors[ImGuiCol_InputTextCursor] = s.Colors[ImGuiCol_Text];
    s.Colors[ImGuiCol_TextSelectedBg] = ImGui::ColorConvertU32ToFloat4(color::selection);
}

// Draws or only measures one line. Letters stand at their exact place, not on whole pixels, with pairs like "Vo" moved together.
// `cells` gives every digit the same room, so a number does not wobble while it counts. Stops before `max_w`.
static float run(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 c, std::string_view s, bool cells = false, float max_w = FLT_MAX, size_t* fits = nullptr) {
    ImFontBaked* b = f->GetFontBaked(px(size));
    float x = 0, cell = 0;
    if (cells) for (ImWchar n = '0'; n <= '9'; n++) cell = ImMax(cell, b->FindGlyph(n)->AdvanceX);
    unsigned before = 0;
    size_t i = 0;
    while (i < s.size()) {
        unsigned ch = 0;
        const size_t n = size_t(ImMax(1, ImTextCharFromUtf8(&ch, s.data() + i, s.data() + s.size())));
        const ImFontGlyph* g = b->FindGlyph(ImWchar(ch));
        const bool digit = cells && ch >= '0' && ch <= '9';
        if (before && !digit) x += kerning(f, b->Size, before, ch);
        const float w = digit ? cell : g->AdvanceX, in = at.x + x + (w - g->AdvanceX) / 2;
        if (x + w > max_w) break;
        if (d && g->Visible) {
            d->PrimReserve(6, 4);
            d->PrimRectUV({in + g->X0, at.y + g->Y0}, {in + g->X1, at.y + g->Y1}, {g->U0, g->V0}, {g->U1, g->V1}, c);
        }
        x += w;
        before = digit ? 0 : ch;
        i += n;
    }
    if (fits) *fits = i;
    return x;
}
float width(ImFont* f, float size, std::string_view s) { return run(nullptr, f, size, {}, 0, s); }

// Capitals of Inter and Sora are about 0.73 of the size and sit on a baseline at about 0.97.
static float top_of(ImFont* f, float size, float cy) {
    ImFontBaked* b = f->GetFontBaked(px(size));
    return ImFloor(cy + px(size) * 0.365f - b->Ascent + 0.5f);
}
float text(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float max_w) {
    if (s.empty() || (c & IM_COL32_A_MASK) == 0) return x;
    const ImVec2 p(ImFloor(x), top_of(f, size, cy));
    if (max_w <= 0 || width(f, size, s) <= max_w) return x + run(d, f, size, p, c, s);
    constexpr std::string_view dots = "\xE2\x80\xA6";
    size_t end = 0;
    run(nullptr, f, size, {}, 0, s, false, ImMax(1.0f, max_w - width(f, size, dots)), &end);
    while (end && s[end - 1] == ' ') end--;
    const float cut = run(d, f, size, p, c, s.substr(0, end));
    return x + cut + run(d, f, size, {p.x + cut, p.y}, c, dots);
}

float digits_width(ImFont* f, float size, std::string_view s) { return run(nullptr, f, size, {}, 0, s, true); }
float numbers(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float max_w) {
    return digits_width(f, size, s) <= max_w ? digits(d, f, size, x, cy, c, s) : text(d, f, size, x, cy, c, s, max_w);
}
float digits(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float align) {
    x -= digits_width(f, size, s) * align;
    return x + run(d, f, size, {ImFloor(x + 0.5f), top_of(f, size, cy)}, c, s, true);
}
void icon_at(ImDrawList* d, const char* i, float cx, float cy, ImU32 c, float size) {
    const float s = px(size); // every icon is drawn in a square of this size, with its middle in the middle
    d->AddText(fonts.icons, s, {ImFloor(cx - s / 2 + 0.5f), ImFloor(cy - s / 2 + 0.5f)}, c, i);
}

// Native window buttons are crisp because they are made of whole pixels. So are these.
void caption_icon(ImDrawList* d, int which, ImVec2 m, ImU32 c) {
    const float n = px(size::caption_icon), t = ImMax(1.0f, ImFloor(scale + 0.25f)), x = ImFloor(m.x - n / 2), y = ImFloor(m.y - n / 2);
    auto frame = [&](float l, float u, float w) {
        d->AddRectFilled({l, u}, {l + w, u + t}, c); d->AddRectFilled({l, u + w - t}, {l + w, u + w}, c);
        d->AddRectFilled({l, u + t}, {l + t, u + w - t}, c); d->AddRectFilled({l + w - t, u + t}, {l + w, u + w - t}, c);
    };
    if (which == 0) d->AddRectFilled({x, ImFloor(m.y - t / 2)}, {x + n, ImFloor(m.y - t / 2) + t}, c);
    else if (which == 1) frame(x, y, n);
    else if (which == 2) {
        const float o = ImMax(2.0f, ImFloor(n / 5)), w = n - o; // a second window looks out from behind
        frame(x, y + o, w);
        d->AddRectFilled({x + o, y}, {x + n, y + t}, c);
        d->AddRectFilled({x + n - t, y + t}, {x + n, y + w}, c);
        d->AddRectFilled({x + o, y + t}, {x + o + t, y + o}, c);
        d->AddRectFilled({x + w, y + w - t}, {x + n - t, y + w}, c);
    } else {
        const float h = (n - 1) / 2, cx = x + n / 2, cy = y + n / 2;
        d->AddLine({cx - h, cy - h}, {cx + h, cy + h}, c, t * 1.1f);
        d->AddLine({cx + h, cy - h}, {cx - h, cy + h}, c, t * 1.1f);
    }
}

Group group() { ImDrawList* d = ImGui::GetWindowDrawList(); return {d, d->VtxBuffer.Size}; }
void end(Group g, float a, ImVec2 move, float s, ImVec2 around) {
    if (a >= 1 && move.x == 0 && move.y == 0 && s == 1) return;
    for (int i = g.from; i < g.d->VtxBuffer.Size; i++) {
        ImDrawVert& v = g.d->VtxBuffer[i];
        v.pos = around + (v.pos - around) * s + move;
        v.col = fade(v.col, a);
    }
}

// Calls `out` with each line of text that fits in `max_w`.
template <class F> static int wrap(ImFont* f, float size, std::string_view s, float max_w, F out) {
    const char *b = s.data(), *e = b + s.size();
    int n = 0;
    while (b < e) {
        const char* stop = f->CalcWordWrapPosition(px(size), b, e, max_w);
        if (stop == b) stop++;
        const char* end = stop;
        while (end > b && end[-1] == ' ') end--;
        out(n++, std::string_view(b, size_t(end - b)));
        while (stop < e && *stop == ' ') stop++;
        if (stop < e && *stop == '\n') stop++;
        b = stop;
    }
    return n;
}
float paragraph(ImDrawList* d, ImFont* f, float size, float x, float top, ImU32 c, std::string_view s, float max_w, bool centered) {
    const float h = px(size::line);
    return top + h * float(wrap(f, size, s, max_w, [&](int i, std::string_view l) { text(d, f, size, centered ? ImFloor(x + (max_w - width(f, size, l)) / 2) : x, top + h * (float(i) + 0.5f), c, l, max_w); }));
}
float paragraph_height(ImFont* f, float size, std::string_view s, float max_w) { return px(size::line) * float(wrap(f, size, s, max_w, [](int, std::string_view) {})); }

void shadow(ImDrawList* d, ImRect r, float round, float alpha) {
    const float drop = px(size::shadow_drop);
    for (float i = size::shadow_layers; i > 0; i--) { const float o = px(i * size::shadow_step); d->AddRectFilled(r.Min - ImVec2(o, o - drop), r.Max + ImVec2(o, o + drop), fade(color::shadow, alpha), px(round) + o); }
}

void glow(ImDrawList* d, ImVec2 middle, float radius) {
    constexpr int rings = 12, sides = 64;
    const ImVec2 white = d->_Data->TexUvWhitePixel;
    d->PrimReserve(rings * sides * 6, (rings + 1) * (sides + 1));
    const auto first = d->_VtxCurrentIdx;
    for (int r = 0; r <= rings; r++) {
        const float t = float(r) / rings, left = (1 - t * t) * (1 - t * t);
        for (int i = 0; i <= sides; i++) {
            const float a = IM_PI * 2 * float(i) / sides;
            d->PrimWriteVtx(middle + ImVec2(ImCos(a), ImSin(a)) * (radius * t), white, fade(color::glow, left));
        }
    }
    for (int r = 0; r < rings; r++) for (int i = 0; i < sides; i++) {
        const auto a = first + ImDrawIdx(r * (sides + 1) + i), b = a + ImDrawIdx(sides + 1);
        for (auto v : {a, a + 1, b + 1, a, b + 1, b}) d->PrimWriteIdx(ImDrawIdx(v));
    }
}
void mark(ImDrawList* d, float x, float cy, float times, ImU32 c, float apart) {
    const float w = px(size::cue_w * times), h = px(size::cue_h * times), off = px(size::cue_h * times) / 4, far = off * apart, round = px(radius::pill * times);
    d->AddRectFilled({x, cy - off - far - h / 2}, {x + w, cy - off - far + h / 2}, c, round);
    d->AddRectFilled({x + w + off, cy + off + far - h / 2}, {x + w * 2 + off, cy + off + far + h / 2}, c, round);
}
bool link(const char* id, float right, float cy, std::string_view s) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float w = ImCeil(width(fonts.medium, type::body, s)), x = right - w, half = px(size::line) / 2;
    Hit h = hit(id, {x - px(size::half), cy - half, right + px(size::half), cy + half});
    if (h.hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const ImU32 c = mix(color::soft, color::text, h.hover);
    text(d, fonts.medium, type::body, x, cy, c, s);
    const float y = cy + half - px(size::half) / 2;
    d->AddRectFilled({x, y}, {right, y + line_px(size::hairline)}, mix(color::line_hover, c, h.hover));
    focus_ring(d, h, radius::small);
    return h.clicked;
}

bool by_keyboard() { return GImGui->NavActivateId != 0 && GImGui->NavInputSource == ImGuiInputSource_Keyboard; }

Hit hit(const char* id, ImRect r, bool enabled) {
    ImGui::SetCursorScreenPos(r.Min);
    if (!enabled) ImGui::BeginDisabled();
    ImGui::SetNextItemAllowOverlap(); // a button may sit on a row that takes clicks itself
    bool clicked = ImGui::InvisibleButton(id, {ImMax(1.0f, r.GetWidth()), ImMax(1.0f, r.GetHeight())}, ImGuiButtonFlags_EnableNav);
    Hit h{ImGui::GetItemID(), ImGui::IsItemHovered(), ImGui::IsItemActive(), clicked, ImGui::IsItemFocused() && GImGui->NavCursorVisible, 0, 0, r};
    if (!enabled) ImGui::EndDisabled();
    h.hover = anim::to(h.id ^ 0x1u, h.hovered ? 1.0f : 0.0f, time::hover);
    h.press = anim::to(h.id ^ 0x2u, h.held && h.hovered ? 1.0f : 0.0f, time::press);
    return h;
}
void focus_ring(ImDrawList* d, const Hit& h, float round) {
    if (!h.focused) return;
    float o = px(size::focus_ring);
    d->AddRect(h.r.Min - ImVec2(o, o), h.r.Max + ImVec2(o, o), color::focus, px(round) + o, line_px(size::focus_ring) * 0.75f);
}

bool button(const char* id, ImRect r, const char* label, const char* glyph, Look look, bool enabled) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    Hit h = hit(id, r, enabled);
    if (look == Look::plain) {
        d->AddRectFilled(r.Min, r.Max, fade(mix(color::fill, color::line, h.press), ImMax(h.hover, h.press)), px(radius::control));
        const ImU32 c = enabled ? mix(label ? color::soft : color::muted, color::text, h.hover) : color::dim;
        const float x = label ? text(d, fonts.medium, type::body, ImFloor(r.GetCenter().x - (width(fonts.medium, type::body, label) + (glyph ? px(size::icon + size::gap) : 0)) / 2) + (glyph ? px(size::icon + size::gap) : 0), r.GetCenter().y, c, label) : 0;
        if (glyph) icon_at(d, glyph, label ? x - width(fonts.medium, type::body, label) - px(size::gap) - px(size::icon) / 2 : r.GetCenter().x, r.GetCenter().y, c);
        focus_ring(d, h, radius::control);
        return h.clicked && enabled;
    }
    const bool lit = look == Look::primary;
    float on = anim::to(h.id ^ 0x3u, enabled ? 1.0f : 0.0f, time::change), solid = anim::to(h.id ^ 0x4u, lit ? 1.0f : 0.0f, time::change);
    ImU32 light = mix(mix(color::text, color::light_hover, h.hover), color::light_press, h.press);
    ImU32 dark = mix(mix(color::surface, color::raised, h.hover), color::recessed, h.press);
    d->AddRectFilled(r.Min, r.Max, mix(color::surface, mix(dark, light, solid), on), px(radius::control));
    if (solid < 1 || on < 1) d->AddRect(r.Min, r.Max, fade(mix(color::line, color::line_hover, h.hover * on), 1 - solid * on), px(radius::control), line_px(size::hairline));
    ImU32 ink = mix(color::dim, mix(color::text, color::on_light, solid), on);
    float w = width(fonts.medium, type::body, label), g = glyph ? px(size::icon + size::gap) : 0, x = ImFloor(r.GetCenter().x - (w + g) / 2);
    if (glyph) icon_at(d, glyph, x + px(size::icon) / 2, r.GetCenter().y, ink);
    text(d, fonts.medium, type::body, x + g, r.GetCenter().y, ink, label);
    focus_ring(d, h, radius::control);
    return h.clicked && enabled;
}
float button_width(const char* label, const char* glyph) { return ImMax(px(size::button_min), ImCeil(width(fonts.medium, type::body, label)) + (glyph ? px(size::icon + size::gap) : 0) + px(size::control_pad) * 2); }

bool toggle(const char* id, ImVec2 at, bool on) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float w = px(size::toggle_w), h = px(size::toggle_h), k = px(size::knob), in = ImFloor((h - k) / 2);
    const float y = ImFloor(at.y - h / 2);
    Hit c = hit(id, {at.x - w, y, at.x, y + h});
    const float t = anim::spring(c.id ^ 0x3u, on ? 1.0f : 0.0f, time::change), f = anim::to(c.id ^ 0x4u, on ? 1.0f : 0.0f, time::change);
    d->AddRectFilled(c.r.Min, c.r.Max, mix(mix(color::fill, color::line_hover, c.hover), mix(color::text, color::light_hover, c.hover), f), h / 2);
    const float x = ImFloor(ImLerp(c.r.Min.x + in, c.r.Max.x - in - k, t) + 0.5f);
    d->AddRectFilled({x, y + in}, {x + k, y + in + k}, mix(color::muted, color::on_light, f), k / 2);
    focus_ring(d, c, size::toggle_h / 2);
    return c.clicked;
}

bool checkbox(const char* id, float x, float cy, const char* label, bool on) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float n = px(size::checkbox), half = ImFloor(px(size::control) / 2), y = ImFloor(cy - n / 2), tx = x + n + px(size::step);
    const Hit c = hit(id, {x, cy - half, tx + ImCeil(width(fonts.medium, type::body, label)), cy + half});
    const float t = anim::to(c.id ^ 0x3u, on ? 1.0f : 0.0f, time::change);
    const ImRect b(x, y, x + n, y + n);
    d->AddRectFilled(b.Min, b.Max, mix(mix(color::fill, color::line_hover, c.hover), mix(color::text, color::light_hover, c.hover), t), px(radius::check));
    d->AddRect(b.Min, b.Max, fade(mix(color::line_hover, color::dim, c.hover), 1 - t), px(radius::check), line_px(size::hairline));
    if (t > 0) icon_at(d, icon::check, b.GetCenter().x, b.GetCenter().y, fade(color::on_light, t), size::checkbox_tick);
    text(d, fonts.medium, type::body, tx, cy, mix(color::soft, color::text, c.hover), label);
    Hit ring = c;
    ring.r = {c.r.Min - ImVec2(px(size::half), 0), c.r.Max + ImVec2(px(size::half), 0)};
    focus_ring(d, ring, radius::small);
    return c.clicked;
}

ImVec2 menu_size(int n) { return {px(size::menu_w), px(size::menu_pad) * 2 + px(size::menu_row) * float(n)}; }
int menu_plate(ImVec2 p, const MenuItem* items, int n) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float pad = px(size::menu_pad), rh = px(size::menu_row);
    const ImVec2 full = menu_size(n);
    int chosen = -1;
    shadow(d, {p, p + full}, radius::control, 1);
    d->AddRectFilled(p, p + full, color::raised, px(radius::control));
    d->AddRect(p, p + full, color::line_hover, px(radius::control), line_px(size::hairline));
    for (int i = 0; i < n; i++) {
        ImRect r(p.x + pad, p.y + pad + rh * float(i), p.x + full.x - pad, p.y + pad + rh * float(i + 1));
        Hit c = hit(items[i].label, r, items[i].enabled);
        d->AddRectFilled(r.Min, r.Max, fade(color::row_selected, c.hover), px(radius::small));
        const ImU32 ink = items[i].enabled ? mix(color::soft, color::text, c.hover) : color::dim;
        if (items[i].glyph) icon_at(d, items[i].glyph, r.Min.x + px(size::pad + size::half / 2), r.GetCenter().y, items[i].enabled ? mix(color::muted, color::text, c.hover) : color::dim, size::icon_small);
        text(d, fonts.regular, type::body, r.Min.x + px(size::wide + size::half), r.GetCenter().y, ink, items[i].label, r.GetWidth() - px(size::wide + size::pad));
        focus_ring(d, c, radius::small);
        if (c.clicked) chosen = i;
    }
    return chosen;
}
void open_menu(const char* id) { ImGui::OpenPopup(id); }
int menu(const char* id, ImVec2 at, const MenuItem* items, int n) {
    if (!ImGui::IsPopupOpen(id)) return -1;
    const ImVec2 s = menu_size(n), full = ImGui::GetIO().DisplaySize;
    const float edge = px(size::gap);
    ImVec2 p(ImFloor(ImClamp(at.x - s.x, edge, full.x - s.x - edge)), ImFloor(at.y));
    if (p.y + s.y > full.y - edge) p.y = ImFloor(full.y - edge - s.y);
    ImGui::SetNextWindowPos(p);
    ImGui::SetNextWindowSize(s);
    if (!ImGui::BeginPopup(id, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) return -1;
    const float in = anim::enter(ImGui::GetID("in"), time::menu);
    Group g = group();
    ImGui::PushClipRect({0, 0}, full, false);
    const int chosen = menu_plate(p, items, n);
    if (chosen >= 0) ImGui::CloseCurrentPopup();
    ImGui::PopClipRect();
    // It grows out of the button that opened it.
    end(g, in, {}, reduced_motion ? 1.0f : 0.97f + 0.03f * in, {at.x, p.y});
    ImGui::EndPopup();
    return chosen;
}

void tooltip(ImVec2 a, std::string_view s, float alpha) {
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const float side = px(size::step), full = width(fonts.medium, type::body, s), room = ImMin(px(size::tooltip_w), ImGui::GetIO().DisplaySize.x - px(size::page) * 2);
    const bool one = full <= room;
    const float w = ImCeil(one ? full : room) + side * 2, h = one ? px(size::tooltip_h) : paragraph_height(fonts.medium, type::body, s, room) + side, edge = px(size::gap);
    const ImVec2 p(ImFloor(ImClamp(a.x - w / 2, edge, ImMax(edge, ImGui::GetIO().DisplaySize.x - w - edge))), ImFloor(ImMax(edge, a.y - h - edge)));
    shadow(d, {p, p + ImVec2(w, h)}, radius::small, alpha * 0.7f);
    d->AddRectFilled(p, p + ImVec2(w, h), fade(color::raised, alpha), px(radius::small));
    d->AddRect(p, p + ImVec2(w, h), fade(color::line_hover, alpha), px(radius::small), line_px(size::hairline));
    if (one) text(d, fonts.medium, type::body, p.x + side, p.y + h / 2, fade(color::text, alpha), s);
    else paragraph(d, fonts.medium, type::body, p.x + side, p.y + side / 2, fade(color::text, alpha), s, room);
}

float segments_width(const Segment* s, int n) {
    float w = 0;
    for (int i = 0; i < n; i++) {
        char b[16];
        snprintf(b, sizeof b, s[i].count < 1000 ? "%d" : "%d,%03d", s[i].count < 1000 ? s[i].count : s[i].count / 1000, s[i].count % 1000);
        w += px(size::control_pad) * 2 + ImCeil(width(fonts.medium, type::body, s[i].label)) + (s[i].count < 0 ? 0 : px(size::badge_gap) + digits_width(fonts.medium, type::body, b));
    }
    return w;
}
int segments(const char* id, ImVec2 at, const Segment* s, int n, int selected, bool enabled) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    float h = px(size::control), x = at.x, pad = px(size::control_pad), sx = 0, sw = 0;
    ImVec2 pos[8];
    float w[8];
    char num[8][16];
    IM_ASSERT(n <= 8);
    for (int i = 0; i < n; i++) {
        if (s[i].count < 0) num[i][0] = 0;
        else if (s[i].count < 1000) snprintf(num[i], sizeof num[i], "%d", s[i].count);
        else snprintf(num[i], sizeof num[i], "%d,%03d", s[i].count / 1000, s[i].count % 1000);
        w[i] = pad * 2 + ImCeil(width(fonts.medium, type::body, s[i].label)) + (num[i][0] ? px(size::badge_gap) + digits_width(fonts.medium, type::body, num[i]) : 0);
        pos[i] = {x, at.y};
        if (i == selected) { sx = x - at.x; sw = w[i]; }
        x += w[i];
    }
    d->AddRectFilled(at, {x, at.y + h}, color::surface, px(radius::control));
    // One plate slides between the choices, so it is clear where the selection went.
    ImGuiID plate = ImGui::GetID("plate");
    float bx = at.x + anim::spring(plate, sx, time::segment), bw = anim::spring(plate + 1, sw, time::segment);
    float in = px(size::segment_in);
    d->AddRectFilled({ImFloor(bx + in), at.y + in}, {ImFloor(bx + bw - in), at.y + h - in}, color::fill, px(radius::small));
    int clicked = -1;
    for (int i = 0; i < n; i++) {
        ImGui::PushID(i);
        Hit c = hit("s", {pos[i], pos[i] + ImVec2(w[i], h)}, enabled);
        float on = anim::to(c.id ^ 0x3u, i == selected ? 1.0f : 0.0f, time::change);
        float cy = at.y + h / 2, e = text(d, fonts.medium, type::body, pos[i].x + pad, cy, mix(mix(color::muted, color::soft, c.hover), color::text, on), s[i].label);
        if (num[i][0]) digits(d, fonts.medium, type::body, e + px(size::badge_gap), cy, s[i].warn && s[i].count ? color::accent : color::muted, num[i]);
        focus_ring(d, c, radius::control);
        if (c.clicked) clicked = i;
        ImGui::PopID();
    }
    ImGui::PopID();
    return clicked;
}

bool search_box(const char* id, ImRect r, char* buf, size_t n, const char* hint) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    float cy = r.GetCenter().y, left = px(size::search_left), right = px(size::search_right);
    bool over = ImGui::IsMouseHoveringRect(r.Min, r.Max);
    ImGuiID iid = ImGui::GetID("##in");
    bool on = ImGui::GetActiveID() == iid;
    float h = anim::to(iid ^ 0x1u, over ? 1.0f : 0.0f, time::hover), f = anim::to(iid ^ 0x2u, on ? 1.0f : 0.0f, time::hover);
    d->AddRectFilled(r.Min, r.Max, color::recessed, px(radius::control));
    d->AddRect(r.Min, r.Max, mix(mix(color::line, color::line_hover, h), color::muted, f), px(radius::control), line_px(size::hairline));
    icon_at(d, icon::search, r.Min.x + px(size::search_icon), cy, mix(color::dim, color::soft, f));
    if (!buf[0]) text(d, fonts.regular, type::body, r.Min.x + left, cy, color::muted, hint);
    ImGui::PushFont(fonts.regular, px(type::body));
    // The field is higher than its letters, or the tail of a g would be cut off.
    const float above = px(size::half);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {0, above});
    ImGui::SetCursorScreenPos({r.Min.x + left, top_of(fonts.regular, type::body, cy) - above});
    ImGui::SetNextItemWidth(r.GetWidth() - left - right);
    bool changed = ImGui::InputText("##in", buf, n, ImGuiInputTextFlags_EscapeClearsAll);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    if (over && !buf[0] && ImGui::IsMouseClicked(0) && !on) ImGui::SetKeyboardFocusHere(-1);
    if (over) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    if (buf[0]) {
        Hit x = hit("clear", {{r.Max.x - right, r.Min.y}, r.Max});
        icon_at(d, icon::close, r.Max.x - ImFloor(right / 2), cy, mix(color::muted, color::text, x.hover), size::icon_small);
        focus_ring(d, x, radius::control);
        if (x.hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
        if (x.clicked) { buf[0] = 0; changed = true; }
    }
    ImGui::PopID();
    return changed;
}

float Scroller::run(const char* id, ImRect v, float content, float step) {
    ImGuiIO& io = ImGui::GetIO();
    view_ = v;
    content_ = content;
    most_ = ImMax(0.0f, content - v.GetHeight());
    over_ = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(v.Min, v.Max);
    if (over_ && io.MouseWheel != 0) to_ -= io.MouseWheel * step;
    bar_ = {};
    if (most_ > 0) {
        const float in = px(size::half), top = v.Min.y + in, room = v.GetHeight() - in * 2, thumb = ImMax(px(size::scrollbar_min), room * v.GetHeight() / content);
        const float y = top + (room - thumb) * ImSaturate(s_.x / most_);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        bar_ = hit(id, {v.Max.x - px(size::scrollbar + size::scrollbar_edge * 2), top, v.Max.x, top + room});
        ImGui::PopItemFlag();
        if (bar_.held) {
            if (grab_ < 0) grab_ = io.MousePos.y >= y && io.MousePos.y <= y + thumb ? io.MousePos.y - y : thumb / 2;
            to_ = (io.MousePos.y - grab_ - top) / ImMax(1.0f, room - thumb) * most_;
            jump_ = true;
        } else grab_ = -1;
    }
    to_ = ImFloor(ImClamp(to_, 0.0f, most_));
    s_.target = to_;
    if (!jump_ && !reduced_motion && ImFabs(s_.x - to_) > 0.5f) { s_.step(anim::dt(), time::scroll, 0); anim::keep_moving(); }
    else s_ = {to_, 0, to_};
    jump_ = false;
    return ImFloor(s_.x + 0.5f);
}
void Scroller::show(float top, float bottom) {
    const float h = view_.GetHeight();
    if (h <= 0) return;
    const float soft = px(size::pad); // clear of the ends, where rows fade out
    if (top - soft < to_) go(top - soft); else if (bottom + soft > to_ + h) go(bottom + soft - h);
}
void Scroller::draw() {
    ImDrawList* d = ImGui::GetWindowDrawList();
    // Rows fade out at both ends instead of being cut off there.
    const float soft = px(size::pad);
    if (most_ - s_.x > 0.5f) d->AddRectFilledMultiColor({view_.Min.x, view_.Max.y - soft}, view_.Max, fade(color::canvas, 0), fade(color::canvas, 0), color::canvas, color::canvas);
    if (s_.x > 0) d->AddRectFilledMultiColor(view_.Min, {view_.Max.x, view_.Min.y + soft}, color::canvas, color::canvas, fade(color::canvas, 0), fade(color::canvas, 0));
    if (most_ <= 0) return;
    const float in = px(size::half), top = view_.Min.y + in, room = view_.GetHeight() - in * 2, thumb = ImMax(px(size::scrollbar_min), room * view_.GetHeight() / content_);
    const float y = ImFloor(top + (room - thumb) * ImSaturate(s_.x / most_)), x = view_.Max.x - px(size::scrollbar + size::scrollbar_edge);
    const float o = anim::to(bar_.id ^ 0x9u, over_ || bar_.held ? 1.0f : 0.0f, time::change);
    d->AddRectFilled({x, y}, {x + px(size::scrollbar), ImFloor(y + thumb)}, mix(color::line, mix(color::line_hover, color::dim, ImMax(bar_.hover, bar_.press)), o), px(size::scrollbar) / 2);
}

} // namespace ui
