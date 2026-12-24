#include "app/app.hpp"
#include "ui/window.hpp"

namespace app {
using namespace ui;

void title_bar(ImRect r, int page, int conflicts) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float cy = ImFloor(r.GetCenter().y), on = anim::to(ImHashStr("active"), shell.active ? 1.0f : 0.0f, time::change);
    shell.controls.clear();
    // The mark: one cue, in both programs.
    const float x = r.Min.x + px(size::page), bw = px(4), bh = px(12);
    d->AddRectFilled({x, cy - px(9)}, {x + bw, cy - px(9) + bh}, mix(color::muted, color::text, on), px(radius::pill));
    d->AddRectFilled({x + px(7), cy - px(3)}, {x + px(7) + bw, cy - px(3) + bh}, mix(color::muted, color::text, on), px(radius::pill));
    float nx = text(d, fonts.display, type::brand, x + px(21), cy, mix(color::muted, color::text, on), "DJSync") + px(size::page);
    const char* names[] = {"Libraries", "Conflicts", "History", "Settings"};
    for (int i = 0; i < 4; i++) {
        const std::string count = i == 1 && conflicts ? number(conflicts) : "";
        const float w = ImCeil(width(fonts.medium, type::body, names[i])) + px(size::nav_pad) * 2 + (count.empty() ? 0 : digits_width(fonts.medium, type::body, count) + px(6));
        ImRect b(nx, cy - px(16), nx + w, cy + px(16));
        Hit h = hit(names[i], b);
        shell.controls.push_back(b);
        const float cur = anim::to(h.id ^ 0x3u, i == page ? 1.0f : 0.0f, time::change);
        const float e = text(d, fonts.medium, type::body, nx + px(size::nav_pad), cy, mix(mix(color::muted, color::soft, h.hover), color::text, cur), names[i]);
        if (!count.empty()) digits(d, fonts.medium, type::body, e + px(6), cy, color::accent, count);
        focus_ring(d, h, radius::control);
        nx += w;
    }
    const float bwidth = px(size::caption_w);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    auto caption = [&](const char* id, int from_right, const char* glyph, bool close) {
        ImRect b(r.Max.x - bwidth * float(from_right), r.Min.y, r.Max.x - bwidth * float(from_right - 1), r.Max.y);
        Hit h = hit(id, b);
        shell.controls.push_back(b);
        d->AddRectFilled(b.Min, b.Max, fade(close ? color::close_hover : color::fill, h.hover));
        icon_at(d, glyph, b.GetCenter().x, cy, mix(mix(color::dim, color::soft, on), color::text, h.hover), size::icon_small);
        return h;
    };
    if (caption("minimize", 3, icon::minimize, false).clicked) shell.minimize = true;
    shell.maximize_button = caption("maximize", 2, shell.maximized ? icon::restore : icon::maximize, false).r;
    if (caption("close", 1, icon::close, true).clicked) shell.close = true;
    ImGui::PopItemFlag();
    d->AddRectFilled({r.Min.x, r.Max.y - line_px(1)}, r.Max, color::line);
}

void frame(LibraryView& view) {
    const ImVec2 full = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(full);
    ImGui::Begin("DJSync", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground);
    const float top = px(size::title_bar);
    ImRect body(0, top, full.x, full.y);
    int conflicts = 0;
    for (auto& t : view.lib.tracks) conflicts += t.state == State::conflict;
    title_bar({0, 0, full.x, top}, 0, conflicts);
    view.draw(body);
    // The screen comes in once: a short fade, no waiting.
    const float in = anim::enter(ImHashStr("screen"), time::enter);
    if (in < 1) ImGui::GetWindowDrawList()->AddRectFilled(body.Min, body.Max, fade(color::canvas, 1 - in));
    ImGui::End();
}

} // namespace app
