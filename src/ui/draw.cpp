#include "ui/draw.hpp"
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
    s.Colors[ImGuiCol_TextSelectedBg] = ImGui::ColorConvertU32ToFloat4(rgb(0xFFFFFF, 0.2f));
}

float width(ImFont* f, float size, std::string_view s) { return s.empty() ? 0 : f->CalcTextSizeA(px(size), FLT_MAX, 0, s.data(), s.data() + s.size()).x; }

// Capitals of Inter and Sora are about 0.73 of the size and sit on a baseline at about 0.97.
static float top_of(ImFont* f, float size, float cy) {
    ImFontBaked* b = f->GetFontBaked(px(size));
    return ImFloor(cy + px(size) * 0.365f - b->Ascent + 0.5f);
}
float text(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float max_w) {
    if (s.empty() || (c & IM_COL32_A_MASK) == 0) return x;
    ImVec2 p(ImFloor(x), top_of(f, size, cy));
    const char* b = s.data();
    float w = width(f, size, s);
    if (max_w <= 0 || w <= max_w) { d->AddText(f, px(size), p, c, b, b + s.size()); return x + w; }
    constexpr std::string_view dots = "\xE2\x80\xA6";
    float dw = width(f, size, dots);
    const char* end = b;
    float cut = f->CalcTextSizeA(px(size), ImMax(1.0f, max_w - dw), 0, b, b + s.size(), &end).x;
    while (end > b && end[-1] == ' ') { end--; cut = width(f, size, {b, size_t(end - b)}); }
    d->AddText(f, px(size), p, c, b, end);
    d->AddText(f, px(size), {ImFloor(p.x + cut), p.y}, c, dots.data(), dots.data() + dots.size());
    return x + cut + dw;
}

static size_t char_len(std::string_view s, size_t i) {
    size_t n = 1;
    while (i + n < s.size() && (s[i + n] & 0xC0) == 0x80) n++;
    return n;
}
static float digit_w(ImFont* f, float size) { return ImCeil(width(f, size, "0")); }
float digits_width(ImFont* f, float size, std::string_view s) {
    float w = 0;
    for (size_t i = 0, n; i < s.size(); i += n) { n = char_len(s, i); w += s[i] >= '0' && s[i] <= '9' ? digit_w(f, size) : width(f, size, s.substr(i, n)); }
    return w;
}
float digits(ImDrawList* d, ImFont* f, float size, float x, float cy, ImU32 c, std::string_view s, float align) {
    x -= digits_width(f, size, s) * align;
    for (size_t i = 0, n; i < s.size(); i += n) {
        n = char_len(s, i);
        std::string_view ch = s.substr(i, n);
        float w = width(f, size, ch), cell = ch[0] >= '0' && ch[0] <= '9' ? digit_w(f, size) : w;
        text(d, f, size, x + (cell - w) / 2, cy, c, ch);
        x += cell;
    }
    return x;
}
void icon_at(ImDrawList* d, const char* i, float cx, float cy, ImU32 c, float size) {
    float s = px(size);
    ImVec2 w = fonts.icons->CalcTextSizeA(s, FLT_MAX, 0, i);
    d->AddText(fonts.icons, s, {ImFloor(cx - w.x / 2 + 0.5f), ImFloor(cy - s / 2 + 0.5f)}, c, i);
}

Hit hit(const char* id, ImRect r, bool enabled) {
    ImGui::SetCursorScreenPos(r.Min);
    if (!enabled) ImGui::BeginDisabled();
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
void tooltip(ImVec2 a, std::string_view s, float alpha) {
    ImDrawList* d = ImGui::GetForegroundDrawList();
    float w = width(fonts.medium, type::body, s) + px(size::gap) * 2.5f, h = px(size::tooltip_h), edge = px(size::gap), sw = ImGui::GetIO().DisplaySize.x;
    ImVec2 p(ImFloor(ImClamp(a.x - w / 2, edge, ImMax(edge, sw - w - edge))), ImFloor(a.y - h - px(size::gap)));
    for (int i = 5; i > 0; i--) { float o = px(float(i)) * 1.5f; d->AddRectFilled(p - ImVec2(o, o - px(3)), p + ImVec2(w + o, h + o + px(3)), fade(color::shadow, alpha), px(radius::small) + o); }
    d->AddRectFilled(p, p + ImVec2(w, h), fade(color::raised, alpha), px(radius::small));
    d->AddRect(p, p + ImVec2(w, h), fade(color::line_hover, alpha), px(radius::small), line_px(size::hairline));
    text(d, fonts.medium, type::body, p.x + px(size::gap) * 1.25f, p.y + h / 2, fade(color::text, alpha), s);
}

int segments(const char* id, ImVec2 at, const Segment* s, int n, int selected) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    float h = px(size::control), x = at.x, pad = px(size::control_pad), sx = 0, sw = 0;
    ImVec2 pos[8];
    float w[8];
    char num[8][16];
    IM_ASSERT(n <= 8);
    for (int i = 0; i < n; i++) {
        if (s[i].count < 1000) snprintf(num[i], sizeof num[i], "%d", s[i].count);
        else snprintf(num[i], sizeof num[i], "%d,%03d", s[i].count / 1000, s[i].count % 1000);
        w[i] = pad * 2 + ImCeil(width(fonts.medium, type::body, s[i].label)) + px(6) + digits_width(fonts.medium, type::body, num[i]);
        pos[i] = {x, at.y};
        if (i == selected) { sx = x - at.x; sw = w[i]; }
        x += w[i];
    }
    d->AddRectFilled(at, {x, at.y + h}, color::surface, px(radius::control));
    // One plate slides between the choices, so it is clear where the selection went.
    ImGuiID plate = ImGui::GetID("plate");
    float bx = at.x + anim::spring(plate, sx, time::segment), bw = anim::spring(plate + 1, sw, time::segment);
    float in = px(3);
    d->AddRectFilled({ImFloor(bx + in), at.y + in}, {ImFloor(bx + bw - in), at.y + h - in}, color::fill, px(radius::small));
    int clicked = -1;
    for (int i = 0; i < n; i++) {
        ImGui::PushID(i);
        Hit c = hit("s", {pos[i], pos[i] + ImVec2(w[i], h)});
        float on = anim::to(c.id ^ 0x3u, i == selected ? 1.0f : 0.0f, time::change);
        float cy = at.y + h / 2, e = text(d, fonts.medium, type::body, pos[i].x + pad, cy, mix(mix(color::muted, color::soft, c.hover), color::text, on), s[i].label);
        digits(d, fonts.medium, type::body, e + px(6), cy, s[i].warn && s[i].count ? color::accent : color::muted, num[i]);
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
    float cy = r.GetCenter().y, left = px(38), right = px(34);
    bool over = ImGui::IsMouseHoveringRect(r.Min, r.Max);
    ImGuiID iid = ImGui::GetID("##in");
    bool on = ImGui::GetActiveID() == iid;
    float h = anim::to(iid ^ 0x1u, over ? 1.0f : 0.0f, time::hover), f = anim::to(iid ^ 0x2u, on ? 1.0f : 0.0f, time::hover);
    d->AddRectFilled(r.Min, r.Max, color::recessed, px(radius::control));
    d->AddRect(r.Min, r.Max, mix(mix(color::line, color::line_hover, h), color::muted, f), px(radius::control), line_px(1));
    icon_at(d, icon::search, r.Min.x + px(20), cy, mix(color::dim, color::soft, f));
    if (!buf[0]) text(d, fonts.regular, type::body, r.Min.x + left, cy, color::muted, hint);
    ImGui::PushFont(fonts.regular, px(type::body));
    ImGui::SetCursorScreenPos({r.Min.x + left, ImFloor(cy - ImGui::GetFontSize() / 2)});
    ImGui::SetNextItemWidth(r.GetWidth() - left - right);
    bool changed = ImGui::InputText("##in", buf, n, ImGuiInputTextFlags_EscapeClearsAll);
    ImGui::PopFont();
    if (over && !buf[0] && ImGui::IsMouseClicked(0) && !on) ImGui::SetKeyboardFocusHere(-1);
    if (over) ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
    if (buf[0]) {
        Hit x = hit("clear", {{r.Max.x - right, r.Min.y}, r.Max});
        icon_at(d, icon::close, r.Max.x - px(18), cy, mix(color::muted, color::text, x.hover), size::icon_small);
        focus_ring(d, x, radius::control);
        if (x.hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
        if (x.clicked) { buf[0] = 0; changed = true; }
    }
    ImGui::PopID();
    return changed;
}

} // namespace ui
