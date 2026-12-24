#include "app/app.hpp"
#include "ui/window.hpp"
#include <algorithm>
#include <cstdio>

namespace app {
using namespace ui;

LibraryView* App::find(int64_t id) {
    for (auto& f : folders) if (f->lib.id == id) return f.get();
    return nullptr;
}
LibraryView& App::add_view(int64_t id) {
    auto v = std::make_unique<LibraryView>();
    LibraryView* p = v.get();
    p->lib.id = id;
    p->phase = Phase::loading;
    p->on_sync = [this, id] { backend->sync(id, false, ""); };
    p->on_stop = [this, id] { backend->stop(id); };
    p->on_retry = [this, id] { backend->check(id); };
    p->on_back = [this] { go(Page::libraries, !by_keyboard()); };
    p->on_export = [this, id] { backend->export_missing(id); };
    p->on_choose = [this](const Track& t, Program w) { backend->choose(t.file, t.conflict, w); };
    p->on_retry_track = [this, id](const Track& t) { backend->sync(id, false, t.file); };
    p->on_start_fresh = [this](const Track& t) {
        const std::string file = t.file;
        ask({"Start fresh for this track?", "DJSync forgets what it knew about this track and treats it as new. The next sync adds missing cues on both sides and deletes none.", "Start fresh", "Cancel", {t.title}, [this, file] { backend->start_fresh(file); }});
    };
    folders.push_back(std::move(v));
    return *p;
}

void App::go(Page p, bool animate) {
    if (p == page_) return;
    // Going deeper comes from the right and going back from the left. Screens on one level only fade.
    auto depth = [](Page x) { return x == Page::library || x == Page::setup ? 1 : 0; };
    from_ = float(depth(p) - depth(page_));
    last_ = page_;
    page_ = p;
    entered_ = animate ? anim::now() : -1;
    focus_page_ = true;
    if (p == Page::setup) { setup = {}; setup_list_ = 0; backend->find_music(); }
    if (last_ == Page::setup && setup.step == Preview::reading) backend->stop_preview();
}
void App::open(int64_t folder, bool animate) { open_ = folder; go(Page::library, animate); }
void App::ask(Dialog d) {
    if (asking_ && !(d.folder && d.folder == dialog_.folder)) {
        std::erase_if(questions_, [&](auto& q) { return d.folder && q.folder == d.folder; });
        questions_.push_back(std::move(d));
        return;
    }
    dialog_ = std::move(d);
    asking_ = focus_dialog_ = true;
}
void App::toast(const std::string& s, const char* action, std::function<void()> run) {
    if (!visible_) { unseen_ = {s, action, std::move(run)}; return; } // the flyout shows it
    toast_ = s; toast_action_ = action; toast_run_ = std::move(run); toast_until_ = anim::now() + time::toast;
}

Work App::waiting_work() const {
    Work n;
    for (auto& f : folders) if (f->phase == Phase::ready || f->phase == Phase::done) { n.cues += f->counts().work.cues; n.comments += f->counts().work.comments; }
    return n;
}
void App::sync_all() { for (auto& f : folders) if ((f->phase == Phase::ready || f->phase == Phase::done) && f->counts().work.all()) backend->sync(f->lib.id, false, ""); }

void App::title_bar(ImRect r) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float cy = ImFloor(r.GetCenter().y), on = anim::to(ImHashStr("active"), shell.active ? 1.0f : 0.0f, time::change);
    shell.controls.clear();
    // The logo opens what there is to know about DJSync. Not where the keyboard starts: that is the first screen.
    const float x = r.Min.x + px(size::page), word = x + px(size::brand_x), half = px(size::nav_h) / 2;
    const ImRect logo(x - px(size::nav_pad), cy - half, ImCeil(word + width(fonts.display, type::brand, "DJSync")) + px(size::nav_pad), cy + half);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNavDefaultFocus, true);
    const Hit brand = hit("about", logo, !asking_);
    ImGui::PopItemFlag();
    shell.controls.push_back(logo);
    d->AddRectFilled(logo.Min, logo.Max, fade(mix(color::fill, color::line, brand.press), brand.hover), px(radius::control));
    if (brand.clicked) { if (!about_) about_apart_ = {size::about_apart, 0, 0}; about_ = focus_about_ = !about_; }
    const ImU32 ink = mix(color::muted, color::text, on);
    mark(d, x, cy, 1, ink);
    float nx = text(d, fonts.display, type::brand, word, cy, ink, "DJSync") + px(size::page);
    focus_ring(d, brand, radius::control);
    // Before there is anything to go to, this place says how far the setup is.
    const bool steps = started && fatal.empty() && first_time() && !put_off() && (page_ == Page::libraries || page_ == Page::setup);
    if (steps) {
        const char* names[] = {"Your libraries", "Music folder", "Review"};
        const int at = page_ == Page::libraries ? 0 : setup.step == Preview::form ? 1 : 2;
        for (int i = 0; i < IM_ARRAYSIZE(names); i++) {
            const float now = anim::to(ImGui::GetID(names[i]), i == at ? 1.0f : 0.0f, time::change), done = anim::to(ImGui::GetID(names[i]) ^ 0x1u, i < at ? 1.0f : 0.0f, time::change);
            const ImU32 c = mix(mix(color::dim, color::muted, done), color::text, now);
            const float e = digits(d, fonts.medium, type::body, nx + px(size::nav_pad), cy, c, number(i + 1));
            nx = text(d, fonts.medium, type::body, e + px(size::badge_gap), cy, c, names[i]) + px(size::nav_pad);
        }
    }
    struct Item { const char* name; Page page; };
    const Item items[] = {{"Libraries", Page::libraries}, {"Conflicts", Page::conflicts}, {"History", Page::history}, {"Settings", Page::settings}};
    const int open = int(std::count_if(conflicts.begin(), conflicts.end(), [](auto& c) { return c.kind == ConflictRow::open; }));
    const Page here = page_ == Page::library || page_ == Page::setup ? Page::libraries : page_;
    if (!steps) for (auto& [name, page] : items) {
        const std::string count = page == Page::conflicts && open ? number(open) : "";
        const float w = ImCeil(width(fonts.medium, type::body, name)) + px(size::nav_pad) * 2 + (count.empty() ? 0 : digits_width(fonts.medium, type::body, count) + px(size::badge_gap));
        const ImRect b(nx, cy - px(size::nav_h) / 2, nx + w, cy + px(size::nav_h) / 2);
        Hit h = hit(name, b, !asking_ && fatal.empty());
        shell.controls.push_back(b);
        const float cur = anim::to(h.id ^ 0x3u, page == here ? 1.0f : 0.0f, time::change);
        const float e = text(d, fonts.medium, type::body, nx + px(size::nav_pad), cy, mix(mix(color::muted, color::soft, h.hover), color::text, cur), name);
        if (!count.empty()) digits(d, fonts.medium, type::body, e + px(size::badge_gap), cy, color::accent, count);
        focus_ring(d, h, radius::control);
        if (h.clicked) { about_ = false; go(page, !by_keyboard()); }
        nx += w;
    }
    const float bwidth = px(size::caption_w);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    auto caption = [&](const char* id, int from_right, int glyph) {
        const ImRect b(r.Max.x - bwidth * float(from_right), r.Min.y, r.Max.x - bwidth * float(from_right - 1), r.Max.y);
        Hit h = hit(id, b);
        shell.controls.push_back(b);
        const ImU32 plate = glyph == 3 ? color::close_hover : color::fill;
        d->AddRectFilled(b.Min, b.Max, fade(mix(plate, color::line_hover, h.press * (glyph == 3 ? color::close_press : 1.0f)), h.hover));
        caption_icon(d, glyph, b.GetCenter(), mix(mix(color::dim, color::soft, on), color::text, h.hover));
        return h;
    };
    // Once the card is put away, the new version waits here.
    const bool waits = !asking_ && !update_open_ && newer_version();
    if (const float in = anim::to(ImGui::GetID("new version"), waits ? 1.0f : 0.0f, time::change); in > 0) {
        const float w = button_width("Update available"), right = r.Max.x - bwidth * 3 - px(size::step), h = px(size::nav_h);
        const ImRect b(right - w, cy - ImFloor(h / 2), right, cy - ImFloor(h / 2) + h);
        shell.controls.push_back(b);
        ImGui::PopItemFlag();
        Group g = group();
        if (button("update", b, "Update available", nullptr, Look::quiet, waits)) { show_update(); }
        end(g, in);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    }
    if (caption("minimize", 3, 0).clicked) shell.minimize = true;
    shell.maximize_button = caption("maximize", 2, shell.maximized ? 2 : 1).r;
    if (caption("close", 1, 3).clicked) shell.close = true;
    ImGui::PopItemFlag();
    divider(r.Min.x, r.Max.x, r.Max.y - line_px(size::hairline));
}

void App::dialog(ImRect r) {
    const float in = anim::to(ImHashStr("dialog"), asking_ ? 1.0f : 0.0f, asking_ ? time::dialog : time::dialog_out);
    if (in <= 0) return;
    ImGui::SetNextWindowPos(r.Min);
    ImGui::SetNextWindowSize(r.GetSize());
    if (focus_dialog_) ImGui::SetNextWindowFocus();
    ImGui::Begin("##dialog", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground | (asking_ ? 0 : ImGuiWindowFlags_NoInputs));
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(r.Min, r.Max, fade(color::backdrop, in));
    const float pad = px(size::dialog_pad), w = ImMin(px(size::dialog_w), r.GetWidth() - pad * 2), tw = w - pad * 2, line = px(size::line), c = px(size::control);
    const size_t shown = ImMin(dialog_.items.size(), size_t(5));
    const float bh = paragraph_height(fonts.regular, type::body, dialog_.body, tw);
    const float lh = shown ? px(size::step) + line * float(shown + (dialog_.items.size() > shown)) : 0;
    const float h = pad * 2 + line + px(size::gap) + bh + lh + px(size::page) + c;
    const ImVec2 p(ImFloor(r.GetCenter().x - w / 2), ImFloor(r.GetCenter().y - h / 2));
    Group g = group();
    shadow(d, {p, p + ImVec2(w, h)}, radius::panel, 1);
    d->AddRectFilled(p, p + ImVec2(w, h), color::surface, px(radius::panel));
    d->AddRect(p, p + ImVec2(w, h), color::line_hover, px(radius::panel), line_px(size::hairline));
    const float x = p.x + pad;
    float y = p.y + pad;
    text(d, fonts.semibold, type::strong, x, y + line / 2, color::text, dialog_.title, tw);
    y = paragraph(d, fonts.regular, type::body, x, y + line + px(size::gap), color::soft, dialog_.body, tw);
    if (shown) y += px(size::step);
    for (size_t i = 0; i < shown; i++, y += line) text(d, fonts.regular, type::body, x, y + line / 2, color::text, dialog_.items[i], tw);
    if (dialog_.items.size() > shown) text(d, fonts.regular, type::body, x, y + line / 2, color::muted, "and " + number(int(dialog_.items.size() - shown)) + " more", tw);
    // The safe answer is the one Enter gives.
    const float by = p.y + h - pad - c, yw = button_width(dialog_.confirm.c_str()), nw = button_width(dialog_.cancel.c_str()), right = p.x + w - pad;
    if (focus_dialog_) { ImGui::SetKeyboardFocusHere(dialog_.prefer_yes ? 1 : 0); focus_dialog_ = false; }
    const bool no = button("no", {right - yw - px(size::gap) - nw, by, right - yw - px(size::gap), by + c}, dialog_.cancel.c_str(), nullptr, Look::quiet);
    const bool yes = button("yes", {right - yw, by, right, by + c}, dialog_.confirm.c_str(), nullptr, Look::primary);
    end(g, in, {}, reduced_motion ? 1.0f : ImLerp(size::dialog_from, 1.0f, in), r.GetCenter());
    if (asking_ && (yes || no || ImGui::IsKeyPressed(ImGuiKey_Escape))) {
        asking_ = false;
        focus_page_ = true;
        if (yes && dialog_.yes) dialog_.yes();
        if (no && dialog_.no) dialog_.no();
        if (!asking_ && !questions_.empty()) { Dialog next = std::move(questions_.front()); questions_.pop_front(); ask(std::move(next)); }
    }
    ImGui::End();
}

void App::about(ImRect r) {
    if (asking_) about_ = false; // a question is more important
    const float in = anim::to(ImHashStr("about"), about_ ? 1.0f : 0.0f, about_ ? time::dialog : time::dialog_out);
    if (in <= 0) return;
    ImGui::SetNextWindowPos(r.Min);
    ImGui::SetNextWindowSize(r.GetSize());
    if (focus_about_) { ImGui::SetNextWindowFocus(); focus_about_ = false; }
    ImGui::Begin("##about", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground | (about_ ? 0 : ImGuiWindowFlags_NoInputs));
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(r.Min, r.Max, fade(color::backdrop, in));
    const float pad = px(size::dialog_pad), wide = px(size::wide), line = px(size::line), c = px(size::control), row = px(size::small_row), w = px(size::about_w);
    const float mark_h = px(size::cue_h * size::about_mark) * 1.5f, mark_w = px(size::cue_w * size::about_mark) * 2 + px(size::cue_h * size::about_mark) / 4;
    const float h = px(size::about_top) + mark_h + pad + wide + px(size::half) + line + pad + row * 3 + px(size::pad) + c * 2 + px(size::gap) + px(size::pad) + line + px(size::pad);
    const ImVec2 p(ImFloor(r.GetCenter().x - w / 2), ImFloor(r.GetCenter().y - h / 2));
    const ImRect card(p, p + ImVec2(w, h));
    Group g = group();
    shadow(d, card, radius::panel, 1);
    d->AddRectFilled(card.Min, card.Max, color::surface, px(radius::panel));
    const float mid = ImFloor(card.GetCenter().x), left = p.x + pad, right = card.Max.x - pad;
    float y = p.y + px(size::about_top);
    // The two halves arrive from above and below, like a cue that is now in both programs.
    about_apart_.step(reduced_motion ? 10.0f : anim::dt(), time::travel, time::travel_bounce);
    if (about_apart_.moving()) anim::keep_moving();
    ImGui::PushClipRect(card.Min, card.Max, true);
    glow(d, {mid, y + mark_h / 2}, px(size::about_glow));
    mark(d, ImFloor(mid - mark_w / 2), y + mark_h / 2, size::about_mark, fade(color::text, 1 - ImSaturate(about_apart_.x / size::about_apart)), about_apart_.x);
    ImGui::PopClipRect();
    d->AddRect(card.Min, card.Max, color::line_hover, px(radius::panel), line_px(size::hairline));
    auto centered = [&](ImFont* f, float size, ImU32 ink, std::string_view s, float cy) { text(d, f, size, ImFloor(mid - width(f, size, s) / 2), cy, ink, s); };
    y += mark_h + pad;
    centered(fonts.display, type::title, color::text, "DJSync", y + wide / 2);
    y += wide + px(size::half);
    centered(fonts.regular, type::body, color::soft, "Hot cues in sync between Serato and rekordbox.", y + line / 2);
    y += line + pad;
    bool github = false;
    for (const char* what : {"Version", "Made by", "GitHub"}) {
        const float cy = ImFloor(y + row / 2);
        divider(left, right, y);
        text(d, fonts.regular, type::body, left, cy, color::muted, what);
        if (*what == 'G') github = link("github", right, cy, "github.com/frankymade/DJSync");
        else { const std::string s = *what == 'V' ? version : "frankymade"; text(d, fonts.medium, type::body, right - ImCeil(width(fonts.medium, type::body, s)), cy, color::text, s); }
        y += row;
    }
    divider(left, right, y);
    y += px(size::pad);
    const bool report = button("report", {left, y, right, y + c}, "Report a problem", nullptr, Look::quiet);
    y += c + px(size::gap);
    const float bw = ImFloor((right - left - px(size::gap)) / 2);
    const bool news = button("new", {left, y, left + bw, y + c}, "What\xE2\x80\x99s new", nullptr, Look::quiet);
    const bool licenses = button("licenses", {right - bw, y, right, y + c}, "Licenses", nullptr, Look::quiet);
    y += c + px(size::pad);
    centered(fonts.regular, type::eyebrow, color::muted, "Not affiliated with Serato or AlphaTheta.", y + line / 2);
    const float edge = px(size::gap);
    const bool shut = button("close about", {card.Max.x - edge - c, p.y + edge, card.Max.x - edge, p.y + edge + c}, nullptr, icon::close, Look::plain);
    end(g, in, {}, reduced_motion ? 1.0f : ImLerp(size::dialog_from, 1.0f, in), r.GetCenter());
    if (github) backend->open_project();
    if (report) backend->report_problem();
    if (news) backend->open_release(version);
    if (licenses) backend->open_licenses();
    const bool beside = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !card.Contains(ImGui::GetMousePos());
    if (about_ && (shut || beside || ImGui::IsKeyPressed(ImGuiKey_Escape))) { about_ = false; focus_page_ = true; }
    ImGui::End();
}

void App::toasts(ImRect r) {
    const bool on = !toast_.empty() && anim::now() < toast_until_;
    auto* v = page() == Page::library ? find(open_) : nullptr;
    float under = v ? v->panel() : 0; // never over the details of a track
    const float in = anim::to(ImHashStr("toast"), on ? 1.0f : 0.0f, on ? time::enter : time::dialog_out);
    if (in <= 0) return;
    if (on) anim::keep_moving(); // it has to leave by itself
    const float pad = px(size::pad), h = px(size::toast_h), action = toast_action_ ? ImCeil(width(fonts.medium, type::body, toast_action_)) + px(size::step) * 2 : 0;
    const float tw = ImMin(width(fonts.regular, type::body, toast_) + 1, ImMin(px(size::toast_max), r.GetWidth() - px(size::page) * 2) - pad * 2 - action), w = ImCeil(tw) + pad * 2 + (action ? action - px(size::gap) + px(size::half) : 0);
    if (r.GetCenter().x + w / 2 > r.Max.x - px(size::page) - px(size::update_w)) under = ImMax(under, update_h_); // nor over the new version
    const ImVec2 p(ImFloor(r.GetCenter().x - w / 2), ImFloor(r.Max.y - px(size::toast_up) - h - under));
    ImGui::SetNextWindowPos(p);
    ImGui::SetNextWindowSize({w, h});
    ImGui::Begin("##toast", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing | (on ? 0 : ImGuiWindowFlags_NoInputs));
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImDrawList* d = ImGui::GetWindowDrawList();
    Group g = group();
    ImGui::PushClipRect(r.Min, r.Max, false);
    shadow(d, {p, p + ImVec2(w, h)}, radius::control, 1);
    d->AddRectFilled(p, p + ImVec2(w, h), color::raised, px(radius::control));
    d->AddRect(p, p + ImVec2(w, h), color::line_hover, px(radius::control), line_px(size::hairline));
    text(d, fonts.regular, type::body, p.x + pad, p.y + h / 2, color::text, toast_, tw);
    if (toast_action_) {
        const float in_x = p.x + w - action - px(size::half), top = p.y + ImFloor((h - px(size::control)) / 2);
        if (button("action", {in_x, top, in_x + action, top + px(size::control)}, toast_action_, nullptr, Look::plain)) { toast_until_ = 0; if (toast_run_) toast_run_(); }
    }
    if (ImGui::IsWindowHovered()) toast_until_ = ImMax(toast_until_, anim::now() + 1); // still being read
    ImGui::PopClipRect();
    end(g, in, {0, reduced_motion ? 0 : px(size::rise) * (1 - in)});
    ImGui::End();
}

void App::offer_update(const std::string& v) {
    if (fresh.step == Update::fetching || fresh.step == Update::ready || fresh.step == Update::swapping) return;
    if (fresh.step == Update::offered && fresh.version == v) return; // the user knows
    fresh = {Update::offered, v};
    update_open_ = focus_update_ = true;
}
void App::start_update() {
    fresh.step = Update::fetching;
    fresh.problem.clear();
    fresh.done = fresh.total = 0;
    update_open_ = true;
    backend->fetch_update();
}
// The card about a new version. It leaves the screen behind it usable.
void App::update_card(ImRect r) {
    const auto step = fresh.step;
    const bool on = update_open_ && !asking_ && !about_ && started && !fresh.version.empty();
    const float in = anim::to(ImHashStr("update"), on ? 1.0f : 0.0f, on ? time::enter : time::dialog_out);
    update_h_ = 0;
    if (!on) update_focused_ = false;
    if (in <= 0) return;
    const std::string name = "DJSync " + fresh.version;
    std::string title, body;
    if (step == Update::fetching) {
        title = "Downloading " + name;
        body = fresh.total ? megabytes(fresh.done) + " of " + megabytes(fresh.total) + " MB" : "Starting";
    } else if (step == Update::ready && syncing()) { title = name + " is ready"; body = "DJSync restarts when the sync is finished."; }
    else if (step == Update::ready || step == Update::swapping) { title = "Restarting DJSync"; body = "This takes a moment."; }
    else if (step == Update::failed) { title = "DJSync was not updated"; body = sentence(fresh.problem); }
    else { title = "Update available"; body = name + " is out. You have " + version + "."; }
    auto* v = page() == Page::library ? find(open_) : nullptr;
    const float pad = px(size::dialog_pad), line = px(size::line), c = px(size::control), w = px(size::update_w), tw = w - pad * 2;
    const float full = pad * 2 + line + px(size::half) + paragraph_height(fonts.regular, type::body, body, tw) + (step == Update::ready || step == Update::swapping ? 0 : pad + c);
    const float h = ImFloor(anim::spring(ImHashStr("update height"), full, time::segment));
    const float up = ImMax(px(size::page), (v ? v->panel() : page() == Page::setup && setup.step == Preview::ready ? px(size::footer) : 0) + px(size::pad)) /* above the buttons at the lower edge */ + (settings.frame_times ? px(size::overlay_h) : 0);
    const ImVec2 p(r.Max.x - px(size::page) - w, ImFloor(r.Max.y - up - h));
    if (on) update_h_ = up + h - px(size::toast_up) + px(size::step);
    ImGui::SetNextWindowPos(p);
    ImGui::SetNextWindowSize({w, h});
    // Tab goes to its buttons first, unless the user is typing.
    // If the page behind it is only just getting the focus, that has to finish first, or the focus stays there.
    const bool wait = GImGui->NavInitRequest || GImGui->NavInitResult.ID;
    if (on && focus_update_ && wait) anim::keep_moving();
    else if (on && focus_update_ && !ImGui::GetIO().WantTextInput) ImGui::SetNextWindowFocus();
    ImGui::Begin("##update", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing | (on ? 0 : ImGuiWindowFlags_NoInputs));
    if (on && !wait) focus_update_ = false;
    ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
    ImDrawList* d = ImGui::GetWindowDrawList();
    Group g = group();
    ImGui::PushClipRect(r.Min, r.Max, false);
    shadow(d, {p, p + ImVec2(w, h)}, radius::panel, 1);
    d->AddRectFilled(p, p + ImVec2(w, h), color::surface, px(radius::panel));
    d->AddRect(p, p + ImVec2(w, h), color::line_hover, px(radius::panel), line_px(size::hairline));
    ImGui::PushClipRect(p, p + ImVec2(w, h), true);
    text(d, fonts.semibold, type::strong, p.x + pad, p.y + pad + line / 2, color::text, title, tw);
    paragraph(d, fonts.regular, type::body, p.x + pad, p.y + pad + line + px(size::half), color::soft, body, tw);
    const float by = p.y + h - pad - c;
    float right = p.x + w - pad;
    auto action = [&](const char* label, Look look) {
        const float bw = button_width(label), x = right;
        right -= bw + px(size::gap);
        return button(label, {x - bw, by, x, by + c}, label, nullptr, look, on);
    };
    bool later = false;
    if (step == Update::fetching) {
        progress_line(ImGui::GetID("part"), p.x + pad, right - button_width("Cancel") - pad, ImFloor(by + c / 2), true, fresh.total ? float(double(fresh.done) / double(fresh.total)) : 0);
        if (action("Cancel", Look::quiet)) { backend->stop_update(); fresh.step = Update::offered; later = true; }
    } else if (step == Update::offered || step == Update::failed) {
        const bool page = step == Update::failed && fresh.by_hand;
        const float bw = button_width("What\xE2\x80\x99s new");
        if (step == Update::offered && button("new", {p.x + pad - px(size::control_pad), by, p.x + pad - px(size::control_pad) + bw, by + c}, "What\xE2\x80\x99s new", nullptr, Look::plain, on)) backend->open_release(fresh.version);
        const char* what = page ? "Open download page" : step == Update::failed ? "Try again" : "Update";
        right -= button_width(what) + px(size::gap);
        later |= action("Later", Look::quiet);
        right = p.x + w - pad;
        if (action(what, Look::primary)) { if (page) { backend->open_release(fresh.version); later = true; } else start_update(); }
        later |= on && update_focused_ && ImGui::IsKeyPressed(ImGuiKey_Escape);
    }
    update_focused_ = on && ImGui::IsWindowFocused();
    if (later) { update_open_ = false; focus_page_ = true; }
    ImGui::PopClipRect();
    ImGui::PopClipRect();
    end(g, in, {0, reduced_motion ? 0 : px(size::rise) * (1 - in)});
    ImGui::End();
}

void App::overlay() {
    if (!settings.frame_times) return;
    ImDrawList* d = ImGui::GetForegroundDrawList();
    const auto& f = frame_times;
    constexpr int n = IM_ARRAYSIZE(f.interval);
    const float w = px(size::overlay_w), h = px(size::overlay_h), pad = px(size::step), line = px(size::line);
    const ImVec2 full = ImGui::GetIO().DisplaySize, p(full.x - w - px(size::pad), full.y - h - px(size::pad));
    d->AddRectFilled(p, p + ImVec2(w, h), color::recessed, px(radius::small));
    d->AddRect(p, p + ImVec2(w, h), color::line, px(radius::small), line_px(size::hairline));
    float most = 0, sum = 0, work = 0;
    for (int i = 0; i < n; i++) { most = ImMax(most, f.interval[i]); sum += f.interval[i]; work = ImMax(work, f.work[i]); }
    char b[96];
    snprintf(b, sizeof b, "%.1f ms   slowest %.1f   work %.1f   missed %d", sum / n * 1000, most * 1000, work * 1000, f.missed);
    digits(d, fonts.regular, type::eyebrow, p.x + pad, p.y + pad + line / 4, color::soft, b);
    const float bw = (w - pad * 2) / n, base = p.y + h - pad, room = h - pad * 2 - line, budget = f.refresh;
    for (int i = 0; i < n; i++) {
        const float v = f.interval[(f.at + i) % n], bar = ImMin(room, room * v / (budget * 3)), x = p.x + pad + bw * float(i);
        d->AddRectFilled({x, base - bar}, {x + ImMax(1.0f, bw - 0.5f), base}, v > budget * 1.5f ? color::accent : color::dim);
    }
    d->AddRectFilled({p.x + pad, base - room / 3}, {p.x + w - pad, base - room / 3 + 1}, color::line_hover);
}

void App::frame() {
    update(true);
    if (page_ == Page::library && !find(open_)) go(Page::libraries, false);

    const ImVec2 full = ImGui::GetIO().DisplaySize;
    const float top = px(size::title_bar);
    const ImRect body(0, top, full.x, full.y);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoBackground;
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(full);
    if (focus_page_ && !asking_ && !about_) { ImGui::SetNextWindowFocus(); focus_page_ = false; }
    ImGui::Begin("DJSync", nullptr, flags);
    title_bar({0, 0, full.x, top});
    ImGui::BeginDisabled(asking_ || about_);
    if (!asking_ && !about_ && !update_focused_ && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape) && (page_ == Page::library || page_ == Page::setup) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
        LibraryView* v = page_ == Page::library ? find(open_) : nullptr;
        if (!v || !v->escape()) go(Page::libraries, false);
    }

    // A screen comes in with a short fade. Its controls work from the first frame.
    ImGui::PushID(int(page_));
    ImGui::PushClipRect(body.Min, body.Max, true);
    Group g = group();
    if (!fatal.empty()) message(body, icon::warning, "DJSync cannot start", fatal, "Close DJSync", [] { shell.quit = true; });
    else switch (page_) {
    case Page::libraries: libraries(body); break;
    case Page::library: find(open_)->draw(body); break;
    case Page::setup: setup_page(body); break;
    case Page::conflicts: conflicts_page(body); break;
    case Page::history: history_page(body); break;
    case Page::settings: settings_page(body); break;
    }
    const float t = entered_ < 0 ? 1.0f : ImSaturate(float(anim::now() - entered_) / time::page), in = ease_out(t);
    if (t < 1) { anim::keep_moving(); end(g, in, {reduced_motion ? 0 : px(size::pad) * from_ * (1 - in), reduced_motion || from_ != 0 ? 0 : px(size::rise) * (1 - in)}); }
    ImGui::PopClipRect();
    ImGui::PopID();
    ImGui::EndDisabled();
    ImGui::End();
    about(body);
    dialog(body);
    update_card(body);
    toasts(body);
    overlay();
    // Tab counts on from the control in focus. If there is none (Escape, or it went away with its screen), start at the first.
    if (ImGuiContext& c = *GImGui; !c.NavIdIsAlive && !c.NavMoveSubmitted) c.NavCursorVisible = false;
}

} // namespace app
