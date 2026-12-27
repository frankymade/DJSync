// Libraries, Setup, Conflicts, History and Settings.
#include "app/app.hpp"
#include "ui/window.hpp"
#include <algorithm>
#include <bit>

namespace app {
using namespace ui;

namespace {
// Pages without cue strips keep one column, in the same place on each of them.
ImRect column(ImRect r) {
    const float w = ImMin(px(size::column), r.GetWidth() - px(size::page) * 2), x = ImFloor(r.GetCenter().x - w / 2);
    return {x, r.Min.y, x + w, r.Max.y};
}
struct Header { float right, cy; }; // buttons go in from the right
Header header(ImRect c, const char* title, const std::string& sub, float keep_free) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float cy = ImFloor(c.Min.y + px(size::header) / 2), room = c.GetWidth() - keep_free;
    text(d, fonts.display, type::title, c.Min.x, sub.empty() ? cy : cy - px(size::title_up), color::text, title, room);
    text(d, fonts.regular, type::body, c.Min.x, cy + px(size::title_down), color::muted, sub, room);
    return {c.Max.x, cy};
}
bool from_right(Header& h, const char* id, const char* label, const char* glyph, Look look, bool enabled = true) {
    const float w = button_width(label, glyph), c = px(size::control);
    const bool hit = button(id, {h.right - w, h.cy - c / 2, h.right, h.cy + c / 2}, label, glyph, look, enabled);
    h.right -= w + px(size::gap);
    return hit;
}
void section(ImRect c, float y, const char* name) { text(ImGui::GetWindowDrawList(), fonts.medium, type::eyebrow, c.Min.x, y + px(size::section) - px(size::pad), color::muted, name); }
// Keeps the row that the keyboard is on in view.
void follow_focus(Scroller& s, float top, float bottom) { if (ImGui::IsItemFocused() && GImGui->NavCursorVisible && GImGui->NavInputSource == ImGuiInputSource_Keyboard) s.show(top, bottom); }
const char* name_of(Program p) { return p == Program::serato ? "Serato" : "rekordbox"; }
bool busy(const LibraryView& v) { return v.phase == Phase::syncing || v.phase == Phase::loading; }
}

// A path that keeps its end when there is no room for all of it: the start is the part people know.
static std::string short_path(const std::string& p, float room) {
    if (width(fonts.regular, type::body, p) <= room || p.size() < 4) return p;
    for (size_t cut = p.find('\\', 3); cut != p.npos; cut = p.find('\\', cut + 1))
        if (std::string s = p.substr(0, 3) + "\xE2\x80\xA6" + p.substr(cut); width(fonts.regular, type::body, s) <= room) return s;
    return p;
}

// The first screen: the idea of the app in one picture, and the two libraries it works with, already found.
void App::start(ImRect r) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float w = ImMin(px(size::start_w), r.GetWidth() - px(size::page) * 2), gap = px(size::page), k = px(size::control), rh = px(size::setting_row);
    const float x0 = ImFloor(r.GetCenter().x - w / 2), x1 = x0 + w, pw = ImMin(px(size::hello_w), w), px0 = ImFloor(r.GetCenter().x - pw / 2);
    const std::string title = "Keep your cues in both programs", body = "DJSync copies hot cues between Serato and rekordbox. Your music and cues stay on this PC.";
    const auto &s = programs.serato, &rb = programs.rekordbox;
    const std::string says[2] = {!s.problem.empty() ? sentence(s.problem) : !s.file.empty() ? "" : programs.serato_installed ? "Its library was not found, but you can go on without it." : "Not found. You can go on: Serato keeps cues in the music files.",
        !rb.problem.empty() ? sentence(rb.problem) : rb.file.empty() ? "Not found. Open rekordbox once and close it, or choose its master.db." : rb.limit.empty() ? "" : "DJSync can only read it: " + rb.limit + "."};
    // A row grows with what it has to say.
    const float pad = px(size::page), tx = x0 + pad + px(size::wide);
    float bw[2], room[2], extra[2], rows = 0;
    for (int p : {0, 1}) {
        bw[p] = button_width((p ? rb : s).file.empty() ? "Choose file" : "Change");
        room[p] = x1 - pad - bw[p] - pad - tx;
        extra[p] = says[p].empty() ? 0 : ImMax(0.0f, paragraph_height(fonts.regular, type::body, says[p], room[p]) - px(size::line));
        rows += rh + extra[p];
    }
    const float bh = paragraph_height(fonts.regular, type::body, body, w), title_h = px(size::wide);
    float y = ImFloor(r.GetCenter().y - (px(size::hello_h) + gap + title_h + bh + gap + rows + gap + k) / 2);

    // Cues go from one program to the other.
    const float y0 = y + px(size::hello_h) / 4, y1 = y + px(size::hello_h) * 3 / 4, rail = line_px(size::rail_h), mw = px(size::cue_w), mh = px(size::cue_h);
    const float label = px(size::pad_label_w), rx = px0 + label, rw = pw - label;
    text(d, fonts.regular, type::body, px0, y0, color::muted, "Serato");
    text(d, fonts.regular, type::body, px0, y1, color::muted, "rekordbox");
    for (float ry : {y0, y1}) d->AddRectFilled({rx, ImFloor(ry - rail / 2)}, {rx + rw, ImFloor(ry - rail / 2) + rail}, color::rail, rail / 2);
    const ImGuiID id = ImGui::GetID("hello");
    for (int i = 0; i < IM_ARRAYSIZE(color::hello); i++) {
        const float x = ImFloor(rx + (rw - mw) * size::hello_at[i]);
        const float t = anim::enter(id + ImGuiID(i), time::travel + time::stagger * 3 * float(i)), my = ImFloor(ImLerp(y0, y1, reduced_motion ? 1.0f : t) + 0.5f);
        d->AddRectFilled({x, y0 - mh / 2}, {x + mw, y0 + mh / 2}, color::hello[i], px(radius::pill));
        d->AddRectFilled({x, my - mh / 2}, {x + mw, my + mh / 2}, color::hello[i], px(radius::pill));
    }
    y += px(size::hello_h) + gap;
    text(d, fonts.display, type::title, ImFloor(r.GetCenter().x - width(fonts.display, type::title, title) / 2), y + ImFloor(title_h / 2) - px(size::half), color::text, title);
    y = paragraph(d, fonts.regular, type::body, x0, y + title_h, color::muted, body, w, true) + gap;

    // The two libraries.
    d->AddRectFilled({x0, y}, {x1, y + rows}, color::surface, px(radius::panel));
    auto row = [&](Program p, const ProgramLibrary& l, const char* name, bool warn) {
        const int n = int(p);
        const bool found = !l.file.empty() && l.problem.empty();
        const float cy = ImFloor(y + (rh + extra[n]) / 2), up = ImFloor(y + rh / 2) - px(size::pair);
        ImGui::PushID(n);
        icon_at(d, found && !warn ? icon::check : warn ? icon::warning : icon::folder, x0 + pad + px(size::icon) / 2, cy, warn ? color::accent : found ? color::text : color::dim);
        const float e = text(d, fonts.medium, type::body, tx, up, color::text, name);
        if (found && l.tracks >= 0) digits(d, fonts.regular, type::body, e + px(size::step), up, fade(color::muted, anim::enter(ImGui::GetID("tracks"), time::enter)), plural(l.tracks, "track", "tracks"));
        if (says[n].empty()) text(d, fonts.regular, type::body, tx, up + px(size::line), color::muted, short_path(l.file, room[n]), room[n]);
        else paragraph(d, fonts.regular, type::body, tx, up + px(size::line) / 2, color::muted, says[n], room[n]);
        if (button("choose", {x1 - pad - bw[n], cy - k / 2, x1 - pad, cy + k / 2}, l.file.empty() ? "Choose file" : "Change", nullptr, p == Program::rekordbox && !found ? Look::primary : Look::quiet)) backend->pick_library(p);
        ImGui::PopID();
        y += rh + extra[n];
    };
    row(Program::serato, s, "Serato DJ Pro", false);
    divider(x0 + pad, x1 - pad, y);
    row(Program::rekordbox, rb, "rekordbox", !says[1].empty());
    y += gap;
    // The same corners as on the next screen.
    const float cw = button_width("Continue", icon::right);
    if (offer_desktop && checkbox("desktop", x0, y + ImFloor(k / 2), "Add DJSync to your desktop", want_desktop)) want_desktop = !want_desktop;
    if (button("first", {x1 - cw, y, x1, y + k}, "Continue", icon::right, Look::primary, !rb.file.empty() && rb.problem.empty())) {
        if (offer_desktop) backend->desktop_shortcut(want_desktop);
        go(Page::setup, !by_keyboard());
    }
}

void App::libraries(ImRect area) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (!started) return; // the first answer takes a moment; nothing flashes up before it
    const ImRect c = column(area);
    if (put_off()) {
        header(c, "Libraries", "Your music folders are listed here.", 0);
        message({area.Min.x, area.Min.y + px(size::header), area.Max.x, area.Max.y}, icon::folder, "No music folder yet", "Choose one, and DJSync shows what would change before it writes anything.", "Choose music folder", [this] { go(Page::setup, !by_keyboard()); });
        return;
    }
    if (folders.empty()) { start(area); return; }
    int ready = 0;
    for (auto& f : folders) ready += !busy(*f) && f->counts().work.all() > 0;
    std::string sub = plural(int(folders.size()), "music folder", "music folders");
    if (programs.rekordbox.file.empty()) sub = "rekordbox was not found. Choose its library in Settings.";
    Header h = header(c, "Libraries", sub, px(size::sync_w) * 2 + px(size::page));
    if (ready > 1 && from_right(h, "all", ("Sync all " + named(waiting_work())).c_str(), icon::sync, Look::primary)) sync_all();
    if (from_right(h, "add", "Add library", icon::plus, Look::quiet)) go(Page::setup, !by_keyboard());

    float y0 = area.Min.y + px(size::header);
    if (!note.empty()) {
        const float side = px(size::pad), text_w = c.GetWidth() - px(size::col_pad) - px(size::control) - side, bh = ImMax(px(size::notice), paragraph_height(fonts.regular, type::body, note, text_w) + side * 1.5f);
        const ImRect b(c.Min.x, y0, c.Max.x, y0 + ImFloor(bh));
        d->AddRectFilled(b.Min, b.Max, color::surface, px(radius::control));
        icon_at(d, icon::warning, b.Min.x + px(size::page), b.GetCenter().y, color::accent);
        paragraph(d, fonts.regular, type::body, b.Min.x + px(size::col_pad), ImFloor(b.GetCenter().y - paragraph_height(fonts.regular, type::body, note, text_w) / 2), color::soft, note, text_w);
        const float k = px(size::control), kx = b.Max.x - k - px(size::half);
        if (button("dismiss", {kx, ImFloor(b.GetCenter().y - k / 2), kx + k, ImFloor(b.GetCenter().y - k / 2) + k}, nullptr, icon::close, Look::plain)) note.clear();
        y0 = b.Max.y + px(size::folder_gap);
    }
    const ImRect v(area.Min.x, y0, area.Max.x, area.Max.y);
    const float rh = px(size::folder_row), step = rh + px(size::folder_gap);
    ImGui::PushClipRect({v.Min.x, v.Min.y - px(size::half)}, v.Max, true); // room for the focus ring of the first one
    const float off = scroll_libraries_.run("bar", v, step * float(folders.size()) + px(size::page), step);
    static const MenuItem items[] = {{"Open", icon::right}, {"Check again", icon::sync}, {"Show in Explorer", icon::folder}, {"Remove from DJSync", icon::trash}};
    for (size_t i = 0; i < folders.size(); i++) {
        LibraryView& f = *folders[i];
        const int64_t id = f.lib.id;
        const float y = v.Min.y + step * float(i) - off;
        if (y > v.Max.y + step || y + rh < v.Min.y - step) continue;
        ImGui::PushID(int(id));
        const float in = anim::enter(ImGui::GetID("in"), time::enter); // a library that was just added
        Group g = group();
        const ImRect r(c.Min.x, y, c.Max.x, y + rh);
        Hit row = hit("row", r);
        follow_focus(scroll_libraries_, step * float(i), step * float(i + 1));
        d->AddRectFilled(r.Min, r.Max, mix(mix(color::surface, color::raised, row.hover), color::recessed, row.press), px(radius::panel));
        d->AddRect(r.Min, r.Max, mix(color::line, color::line_hover, row.hover), px(radius::panel), line_px(size::hairline));
        const float pad = px(size::page), cy = ImFloor(r.GetCenter().y), bh = px(size::control);
        // From the right: menu, Sync, and how it stands.
        const ImRect more(r.Max.x - pad / 2 - bh, cy - bh / 2, r.Max.x - pad / 2, cy + bh / 2);
        const ImRect sync(more.Min.x - px(size::gap) - px(size::sync_w), more.Min.y, more.Min.x - px(size::gap), more.Max.y);
        const auto& n = f.counts();
        const bool off_line = f.phase == Phase::unavailable, some = !busy(f) && !off_line && n.work.all() > 0;
        const float up = px(size::pair_big), sx = sync.Min.x - pad - px(size::col_state), room = sx - r.Min.x - pad * 2;
        text(d, fonts.semibold, type::strong, r.Min.x + pad, cy - up, off_line ? color::soft : color::text, f.lib.name, room);
        text(d, fonts.regular, type::body, r.Min.x + pad, cy + up, color::muted, f.lib.folder, room);
        std::string a, b;
        const char* glyph = icon::check;
        ImU32 ink = color::soft, mark = color::dim;
        if (f.phase == Phase::syncing) { a = f.stage.empty() ? "Starting" : f.stage; b = f.total ? number(f.done) + " of " + number(f.total) : ""; glyph = icon::sync; mark = color::soft; }
        else if (f.phase == Phase::loading) { a = f.stage.empty() ? "Checking" : f.stage; b = f.total ? number(f.done) + " of " + number(f.total) : ""; glyph = icon::clock; }
        else if (off_line) { a = "Not available"; b = "Is the drive connected?"; glyph = icon::unlinked; }
        else if (!f.held.empty()) { a = "Needs your answer"; b = "Removes cues from " + f.held; glyph = icon::warning; mark = color::accent; ink = color::text; }
        else {
            b = f.lib.synced.empty() ? "Not synced yet" : "Synced " + moment(f.lib.synced);
            if (n.conflicts) { a = plural(n.conflicts, "conflict", "conflicts"); glyph = icon::warning; mark = color::accent; ink = color::text; }
            else if (n.work.all()) { a = plural(n.to_sync, "track to sync", "tracks to sync"); glyph = icon::sync; mark = color::soft; ink = color::text; }
            else if (f.lib.queued && n.to_sync) { a = "Waiting for rekordbox"; b = "Close it to add " + named(f.lib.waiting); glyph = icon::clock; mark = color::accent; ink = color::text; }
            else a = n.tracks ? "In sync" : "No music in it";
        }
        const float mid = b.empty() ? cy : cy - up;
        icon_at(d, glyph, sx + px(size::icon) / 2, mid, mark);
        text(d, fonts.regular, type::body, sx + px(size::status_icon), mid, ink, a);
        text(d, fonts.regular, type::body, sx + px(size::status_icon), cy + up, color::muted, b, px(size::col_state) - px(size::status_icon));
        progress_line(ImGui::GetID("busy"), r.Min.x + pad, r.Max.x - pad, r.Max.y - px(size::gap), busy(f), f.part);
        bool press = false;
        if (f.phase == Phase::syncing) press = button("sync", sync, "Stop", nullptr, Look::quiet);
        else press = button("sync", sync, some ? ("Sync " + named(n.work)).c_str() : off_line ? "Try again" : "Sync", off_line ? nullptr : icon::sync, some && ready < 2 ? Look::primary : Look::quiet, !busy(f) && (off_line || n.tracks));
        if (press) { if (f.phase == Phase::syncing) backend->stop(id); else if (off_line) backend->check(id); else backend->sync(id, false, ""); }
        if (button("more", more, nullptr, icon::more, Look::plain)) open_menu("menu");
        switch (menu("menu", {more.Max.x, more.Max.y + px(size::half)}, items, IM_ARRAYSIZE(items))) {
        case 0: open(id, !by_keyboard()); break;
        case 1: backend->check(id); break;
        case 2: backend->open_folder(id); break;
        case 3: ask({"Remove \xE2\x80\x9C" + f.lib.name + "\xE2\x80\x9D from DJSync?", "DJSync stops syncing this folder. Your music files and all cues stay exactly as they are.", "Remove", "Cancel", {}, [this, id] { backend->remove_folder(id); }}); break;
        }
        focus_ring(d, row, radius::panel);
        if (row.clicked) open(id, !by_keyboard());
        end(g, in);
        ImGui::PopID();
    }
    scroll_libraries_.draw();
    ImGui::PopClipRect();
}

void App::setup_page(ImRect area) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImRect c = column(area);
    const float cy = ImFloor(area.Min.y + px(size::header) / 2), k = px(size::control);
    // The back button hangs in the margin, so the title keeps its place.
    // Without room there, both stand as on the page of a library.
    const bool hang = c.Min.x - k - px(size::gap) >= area.Min.x + px(size::half);
    const float bx = c.Min.x - px(size::gap) - (hang ? k : 0), shift = hang ? 0 : k;
    if (button("back", {bx, cy - k / 2, bx + k, cy + k / 2}, nullptr, icon::back, Look::plain)) {
        if (setup.step == Preview::form) go(Page::libraries, !by_keyboard());
        else { if (setup.step == Preview::reading) backend->stop_preview(); setup.step = Preview::form; }
        return;
    }
    ImRect t = c;
    t.Min.x += shift;
    static const char* titles[] = {"Choose your music folder", "Checking your music", "This is what will change", "Choose your music folder"};
    header(t, titles[setup.step], setup.step == Preview::form ? "Folders inside it are included. Nothing is written until you have seen what will change." : setup.folder, px(size::page));
    const ImRect body(c.Min.x, area.Min.y + px(size::header), c.Max.x, area.Max.y);
    const ImGuiID step = ImGui::GetID(int(setup.step));
    const float in = anim::enter(step, time::page);
    Group g = group();
    if (setup.step == Preview::form) setup_form(body);
    else if (setup.step == Preview::ready) setup_result(body);
    else if (setup.step == Preview::failed) message(body, icon::warning, "This folder could not be checked", sentence(setup.problem) + " Nothing was changed.", "Back", [this] { setup.step = Preview::form; });
    else {
        const std::string s = setup.stage.empty() ? "Starting" : setup.stage;
        const float y = ImFloor(body.GetCenter().y - px(size::page)), w = ImMin(px(size::hello_w), c.GetWidth()), x = ImFloor(c.GetCenter().x - w / 2);
        text(d, fonts.medium, type::body, x, y, color::text, s);
        if (setup.total) digits(d, fonts.regular, type::body, x + w, y, color::muted, number(setup.done) + " of " + number(setup.total), 1);
        progress_line(ImGui::GetID("busy"), x, x + w, y + px(size::line), true, setup.part);
        const float bw = button_width("Cancel"), by = y + px(size::line) * 2;
        if (button("cancel", {ImFloor(c.GetCenter().x - bw / 2), by, ImFloor(c.GetCenter().x - bw / 2) + bw, by + k}, "Cancel", nullptr, Look::quiet)) { backend->stop_preview(); setup.step = Preview::form; }
    }
    end(g, in);
}

void App::setup_form(ImRect r) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (programs.rekordbox.file.empty()) { message(r, icon::warning, "rekordbox was not found", "Open rekordbox once and close it, or choose its library file (master.db).", "Choose library file", [this] { backend->pick_library(Program::rekordbox); }); return; }
    const float k = px(size::control), rh = px(size::change_row), pad = px(size::pad);
    float y = r.Min.y;
    // DJSync picks the best folder; the user only has to agree.
    if (!setup.chosen) setup.folder = music.empty() ? "" : music[0].folder;
    std::vector<MusicFolder> list = music;
    const std::string& own = setup.own;
    if (!own.empty() && std::none_of(music.begin(), music.end(), [&](auto& m) { return m.folder == own; })) {
        const size_t cut = own.find_last_of('\\');
        list.insert(list.begin(), {cut == own.npos || cut + 1 == own.size() ? own : own.substr(cut + 1), own, -1, -1});
        if (list.size() > size_t(size::hints)) list.pop_back();
    }
    divider(r.Min.x, r.Max.x, y);
    for (size_t i = 0; i < list.size(); i++) {
        const auto& m = list[i];
        ImGui::PushID(m.folder.c_str());
        const float in = anim::enter(ImGui::GetID("in"), time::enter + time::stagger * float(i)), cy = ImFloor(y + rh / 2);
        Group g = group();
        const Hit h = hit("folder", {r.Min.x - pad, y, r.Max.x + pad, y + rh - line_px(size::hairline)});
        const float on = anim::to(h.id ^ 0x3u, m.folder == setup.folder ? 1.0f : 0.0f, time::change);
        d->AddRectFilled(h.r.Min, h.r.Max, fade(color::row_hover, h.hover), px(radius::small));
        const float o = px(size::radio) / 2, cx = r.Min.x + o;
        d->AddCircleFilled({cx, cy}, o, mix(mix(color::fill, color::line_hover, h.hover), color::text, on));
        d->AddCircleFilled({cx, cy}, px(size::radio_dot) / 2, fade(color::on_light, on));
        const float x = r.Min.x + px(size::wide);
        const std::string has = m.serato < 0 ? "" : m.rekordbox && m.serato ? number(m.serato) + " in Serato, " + number(m.rekordbox) + " in rekordbox" : m.serato ? number(m.serato) + " in Serato" : number(m.rekordbox) + " in rekordbox";
        if (!has.empty()) digits(d, fonts.regular, type::body, r.Max.x, cy, color::muted, has, 1);
        const float room = r.Max.x - (has.empty() ? 0 : digits_width(fonts.regular, type::body, has) + px(size::page)) - x;
        text(d, fonts.medium, type::body, x, cy - px(size::pair), color::text, m.name, room);
        text(d, fonts.regular, type::body, x, cy + px(size::pair), color::muted, short_path(m.folder, room), room);
        focus_ring(d, h, radius::small);
        divider(r.Min.x, r.Max.x, y + rh - line_px(size::hairline));
        end(g, in);
        ImGui::PopID();
        if (h.clicked) { setup.folder = m.folder; setup.chosen = true; }
        y += rh;
    }
    auto line = [&](const char* title, const char* says, const char* glyph, float keep) {
        const float cy = ImFloor(y + rh / 2), x = r.Min.x + px(size::wide), room = r.Max.x - x - keep - px(size::page);
        if (glyph) icon_at(d, glyph, r.Min.x + px(size::radio) / 2, cy, color::muted);
        text(d, fonts.medium, type::body, x, cy - px(size::pair), color::text, title, room);
        text(d, fonts.regular, type::body, x, cy + px(size::pair), color::muted, says, room);
        divider(r.Min.x, r.Max.x, y + rh - line_px(size::hairline));
        y += rh;
        return cy;
    };
    const bool have = !setup.folder.empty();
    const float fw = button_width("Choose folder");
    float cy = line(list.empty() ? "Music folder" : "Another folder", list.empty() && !music_known ? "Looking in your libraries\xE2\x80\xA6" : "Choose any folder with your music in it.", icon::folder, fw);
    if (button("pick", {r.Max.x - fw, cy - k / 2, r.Max.x, cy + k / 2}, "Choose folder", nullptr, have || !music_known ? Look::quiet : Look::primary)) backend->pick_folder();
    const Segment s[] = {{"Serato", -1, false}, {"rekordbox", -1, false}};
    const float sw = segments_width(s, 2);
    cy = line("If the two differ, keep the cue from", "Only for pads where both programs have a cue. You can choose per cue later.", icon::sync, sw);
    if (const int i = segments("primary", {r.Max.x - sw, cy - k / 2}, s, 2, int(settings.primary)); i >= 0) { settings.primary = Program(i); backend->settings_changed(); }
    const float w = button_width("Check folder", icon::right), fy = y + px(size::page);
    if (folders.empty()) {
        // Its text stands at the edge of the column, like everything above it.
        const float lx = r.Min.x - px(size::control_pad);
        if (button("later", {lx, fy, lx + button_width("Choose later"), fy + k}, "Choose later", nullptr, Look::plain)) {
            if (!settings.set_up_later) { settings.set_up_later = true; backend->settings_changed(); }
            go(Page::libraries, !by_keyboard());
        }
    }
    if (button("check", {r.Max.x - w, fy, r.Max.x, fy + k}, "Check folder", icon::right, Look::primary, have)) backend->preview(setup.folder);
}

void Preview::add(const std::string& name, const Track& t, Program primary) {
    const bool cues = std::any_of(t.serato.begin(), t.serato.end(), [](auto& c) { return c.has_value(); });
    const auto go = [](uint8_t pads, bool comment, const char* to) {
        const std::string n = pads ? plural(std::popcount(pads), "cue", "cues") : "";
        return n.empty() && !comment ? n : n + (comment ? n.empty() ? "The comment" : " and the comment" : "") + " will go to " + to;
    };
    if (t.state == State::blocked) lists[3].push_back({name, sentence(t.note)});
    else if (t.state == State::missing) lists[2].push_back({name, cues ? "Has Serato cues" : "No cues yet, nothing to sync", !cues});
    else if (t.state != State::synced) lists[0].push_back({name, go(t.to_rekordbox, t.copy_comment, "rekordbox") + ((t.to_rekordbox || t.copy_comment) && t.to_serato ? ", " : "") + go(t.to_serato, false, "Serato")});
    if (t.conflict) lists[1].push_back({name, std::string(name_of(primary)) + " wins"});
}
void Preview::sort() { std::stable_partition(lists[2].begin(), lists[2].end(), [](auto& i) { return !i.last; }); }

void App::setup_result(ImRect r) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const Work work{setup.to_serato + setup.to_rekordbox, setup.comments};
    const int skipped = int(setup.lists[2].size() + setup.lists[3].size()), clashes = int(setup.lists[1].size());
    // The numbers that matter, on one line.
    const float sh = px(size::stat);
    struct Stat { int n; const char *one, *many; bool warn; };
    std::vector<Stat> stats = {{setup.tracks, "track", "tracks", false}, {setup.to_rekordbox, "cue to rekordbox", "cues to rekordbox", false}, {setup.to_serato, "cue to Serato", "cues to Serato", false}, {clashes, "conflict", "conflicts", true}, {skipped, "track skipped", "tracks skipped", false}};
    if (setup.comments) stats.insert(stats.begin() + 3, {setup.comments, "comment", "comments", false});
    const float w = r.GetWidth() / float(stats.size());
    d->AddRectFilled(r.Min, {r.Max.x, r.Min.y + sh}, color::surface, px(radius::panel));
    for (size_t i = 0; i < stats.size(); i++) {
        const float x = ImFloor(r.Min.x + w * float(i) + px(size::page)), cy = r.Min.y + sh / 2;
        text(d, fonts.display, type::title, x, ImFloor(cy - px(size::step)), stats[i].n == 0 ? color::dim : stats[i].warn ? color::accent : color::text, number(stats[i].n));
        text(d, fonts.regular, type::body, x, ImFloor(cy + px(size::pad)), color::muted, stats[i].n == 1 ? stats[i].one : stats[i].many, w - px(size::page));
        if (i) d->AddRectFilled({ImFloor(r.Min.x + w * float(i)), r.Min.y + px(size::page)}, {ImFloor(r.Min.x + w * float(i)) + line_px(size::hairline), r.Min.y + sh - px(size::page)}, color::line);
    }
    const float ty = r.Min.y + sh + px(size::pad), k = px(size::control);
    const Segment s[] = {{"Will sync", int(setup.lists[0].size()), false}, {"Conflicts", clashes, true}, {"Add to rekordbox first", int(setup.lists[2].size()), false}, {"Not supported", int(setup.lists[3].size()), false}};
    if (const int i = segments("lists", {r.Min.x, ty}, s, 4, setup_list_); i >= 0) { setup_list_ = i; scroll_setup_.go(0); }

    const float foot = r.Max.y - px(size::footer);
    const auto& list = setup.lists[setup_list_];
    const float ly = ty + k + px(list.empty() ? size::gap : size::pad), lh = list.empty() ? 0 : px(size::line) + px(size::half);
    if (!list.empty()) {
        const std::string what[4] = {"These tracks are in both programs. What is listed here is copied when you press the button below.",
            std::string("The same pad has a different cue in each program. ") + name_of(settings.primary) + " wins, and you can switch it later in Conflicts.",
            "DJSync copies cues and comments, not songs. Drag these files into rekordbox, close it, then sync.", "DJSync leaves these files as they are. The reason is next to each one."};
        text(d, fonts.regular, type::body, r.Min.x, ImFloor(ly + px(size::line) / 2), color::soft, what[setup_list_], r.GetWidth());
    }
    const ImRect v(r.Min.x, ly + lh, r.Max.x + px(size::page), foot);
    if (list.empty()) {
        const char* none[4] = {skipped && setup.tracks == skipped ? "None of these tracks can sync yet. The other tabs say why." : "Nothing to copy. The tracks in both programs already have the same cues and comments.", "No pad has a different cue in the two programs.", "rekordbox already has every song in this folder. That says nothing about their cues.", "DJSync can sync every track in this folder."};
        text(d, fonts.regular, type::body, ImFloor(r.GetCenter().x - width(fonts.regular, type::body, none[setup_list_]) / 2), ImFloor(v.GetCenter().y), color::muted, none[setup_list_]);
    } else {
        ImGui::PushClipRect(v.Min, v.Max, true);
        const float rh = px(size::small_row), off = scroll_setup_.run("bar", v, rh * float(list.size()), rh * 2), half = ImFloor(r.GetWidth() / 2);
        for (int i = ImMax(0, int(off / rh)); i < int(list.size()) && v.Min.y + rh * float(i) - off < v.Max.y; i++) {
            const float y = v.Min.y + rh * float(i) - off, cy = ImFloor(y + rh / 2);
            text(d, fonts.regular, type::body, r.Min.x, cy, color::text, list[size_t(i)].title, half - px(size::page));
            text(d, fonts.regular, type::body, r.Min.x + half, cy, color::muted, list[size_t(i)].text, half);
            if (ImRect(r.Min.x + half, y, r.Max.x, y + rh).Contains(ImGui::GetIO().MousePos) && scroll_setup_.over() && width(fonts.regular, type::body, list[size_t(i)].text) > half) tooltip({r.Min.x + half + half / 2, cy - px(size::gap)}, list[size_t(i)].text);
            divider(r.Min.x, r.Max.x, y + rh - line_px(size::hairline));
        }
        scroll_setup_.draw();
        ImGui::PopClipRect();
    }
    divider(r.Min.x, r.Max.x, foot);
    const float cy = ImFloor(foot + px(size::footer) / 2);
    const std::string go_label = work.all() ? "Sync " + named(work) : "Add library";
    const float bw = button_width(go_label.c_str()), nw = button_width("Back");
    text(d, fonts.regular, type::body, r.Min.x, cy, color::muted, work.all() ? "Nothing has been copied yet. A backup is made first." : "Nothing has to be written. DJSync remembers this folder.", r.GetWidth() - bw - nw - px(size::page));
    if (button("yes", {r.Max.x - bw, cy - k / 2, r.Max.x, cy + k / 2}, go_label.c_str(), nullptr, Look::primary)) backend->add_folder(setup.folder);
    if (button("no", {r.Max.x - bw - px(size::gap) - nw, cy - k / 2, r.Max.x - bw - px(size::gap), cy + k / 2}, "Back", nullptr, Look::quiet)) setup.step = Preview::form;
}

void App::conflicts_page(ImRect area) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImRect c = column(area);
    const Work work = waiting_work();
    const LibraryView* running = nullptr;
    for (auto& f : folders) if (f->phase == Phase::syncing) { running = f.get(); break; }
    std::string sub = std::string(name_of(settings.primary)) + " wins unless you choose the other cue.";
    if (running) sub = (running->stage.empty() ? "Starting" : running->stage) + (running->total ? "   " + number(running->done) + " of " + number(running->total) : "");
    Header h = header(c, "Conflicts", sub, px(size::sync_w) * 2);
    progress_line(ImGui::GetID("busy"), c.Min.x, c.Max.x, area.Min.y + px(size::header) - px(size::progress_up), running, running ? running->part : 1);
    const bool settled = std::any_of(conflicts.begin(), conflicts.end(), [](auto& x) { return x.kind == ConflictRow::settled; });
    if (running) { if (from_right(h, "sync", "Stop", nullptr, Look::quiet)) for (auto& f : folders) if (f->phase == Phase::syncing) backend->stop(f->lib.id); }
    else if (!conflicts.empty() && work.all() && from_right(h, "sync", ("Sync " + named(work)).c_str(), icon::sync, Look::primary)) sync_all();
    if (settled && !running && from_right(h, "clear", "Clear settled", nullptr, Look::quiet)) backend->clear_conflicts();
    ImRect v(area.Min.x, area.Min.y + px(size::header), area.Max.x, area.Max.y);
    if (conflicts.empty()) { if (started) message(v, icon::check, "No conflicts", "If you change the same cue in both programs, you can pick the right one here.", nullptr, {}); return; }

    const float rh = px(size::change_row), sh = px(size::section), use = px(size::col_use), cue_w = ImFloor(ImMin(px(size::col_cue), (c.GetWidth() - use) * 0.25f)), badge = px(size::pad_badge);
    const float x_use = c.Max.x - use, x_rb = x_use - px(size::pad) - cue_w, x_se = x_rb - px(size::pad) - cue_w, room = x_se - c.Min.x - px(size::pad);
    static const char* names[] = {"To decide", "Used from the next sync", "Settled"};
    float content = px(size::page);
    for (int k = 0; k < 3; k++) if (int n = int(std::count_if(conflicts.begin(), conflicts.end(), [&](auto& x) { return x.kind == k; }))) content += sh + rh * float(n);
    ImGui::PushClipRect(v.Min, v.Max, true);
    const float off = scroll_conflicts_.run("bar", v, content, rh);
    float at = 0;
    for (int k = 0; k < 3; k++) {
        bool first = true;
        for (size_t i = 0; i < conflicts.size(); i++) {
            const ConflictRow& x = conflicts[i];
            if (x.kind != k) continue;
            if (first) {
                section(c, v.Min.y + at - off, names[k]);
                const float ly = v.Min.y + at - off + sh - px(size::pad);
                text(d, fonts.medium, type::eyebrow, x_se, ly, color::muted, "Serato");
                text(d, fonts.medium, type::eyebrow, x_rb, ly, color::muted, "rekordbox");
                divider(c.Min.x, c.Max.x, v.Min.y + at - off + sh - line_px(size::hairline));
                at += sh;
                first = false;
            }
            const float y = v.Min.y + at - off, cy = ImFloor(y + rh / 2);
            at += rh;
            if (y > v.Max.y + rh || y + rh < v.Min.y - rh) continue;
            ImGui::PushID(int(ImHashStr(x.file.c_str())) + x.slot * 16 + k);
            const ImVec2 m(c.Min.x, ImFloor(cy - badge / 2));
            const char letter[2] = {char('A' + x.slot), 0};
            d->AddRectFilled(m, m + ImVec2(badge, badge), color::fill, px(radius::small));
            text(d, fonts.semibold, type::eyebrow, ImFloor(m.x + (badge - width(fonts.semibold, type::eyebrow, letter)) / 2 + 0.5f), cy, color::text, letter);
            const float tx = m.x + badge + px(size::step), tw = room - badge - px(size::step);
            text(d, fonts.medium, type::body, tx, cy - px(size::pair), color::text, x.title, tw);
            text(d, fonts.regular, type::body, tx, cy + px(size::pair), color::muted, k == ConflictRow::settled ? (x.artist.empty() ? moment(x.when) : x.artist + ", " + moment(x.when)) : x.artist, tw);
            auto cell = [&](const std::optional<Cue>& q, float qx, bool wins) {
                const float a = anim::to(ImGui::GetID(&q == &x.serato ? "s" : "r"), wins ? 1.0f : 0.35f, time::change), chip = px(size::chip);
                if (!q) { text(d, fonts.regular, type::body, qx, cy, fade(color::text, a), "No cue"); return; }
                d->AddRectFilled({qx, ImFloor(cy - px(size::pair) - chip / 2)}, {qx + chip, ImFloor(cy - px(size::pair) - chip / 2) + chip}, fade(q->color, a), px(radius::pill));
                digits(d, fonts.medium, type::body, qx + chip + px(size::gap), cy - px(size::pair), fade(color::text, a), clock(q->at, true));
                text(d, fonts.regular, type::body, qx + chip + px(size::gap), cy + px(size::pair), fade(q->name.empty() ? color::muted : color::soft, a), q->name.empty() ? "No name" : q->name, cue_w - chip - px(size::gap));
            };
            cell(x.serato, x_se, x.winner == Program::serato);
            cell(x.rekordbox, x_rb, x.winner == Program::rekordbox);
            const Segment s[] = {{"Serato", -1, false}, {"rekordbox", -1, false}};
            const int pick = segments("use", {c.Max.x - segments_width(s, 2), cy - px(size::control) / 2}, s, 2, int(x.winner));
            follow_focus(scroll_conflicts_, at - rh, at);
            if (pick >= 0 && (pick != int(x.winner) || k == ConflictRow::open)) { if (k == ConflictRow::open) backend->choose(x.file, uint8_t(1 << x.slot), Program(pick)); else backend->switch_conflict(x.id); }
            divider(c.Min.x, c.Max.x, y + rh - line_px(size::hairline));
            ImGui::PopID();
        }
    }
    scroll_conflicts_.draw();
    ImGui::PopClipRect();
}

void App::history_page(ImRect area) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImRect c = column(area);
    Header h = header(c, "History", "DJSync keeps a backup of the last 20 syncs.", px(size::sync_w) + px(size::page));
    if (from_right(h, "folder", "Show backups", icon::folder, Look::quiet)) backend->open_backups();
    const ImRect v(area.Min.x, area.Min.y + px(size::header), area.Max.x, area.Max.y);
    if (history.empty()) { if (started) message(v, icon::clock, "Nothing synced yet", "Every sync that changes something is listed here, and you can undo it.", nullptr, {}); return; }
    const float rh = px(size::change_row), sh = px(size::section);
    std::string day;
    float content = px(size::page);
    for (auto& x : history) { const std::string t = when(x.when).day; content += rh + (t != day ? sh : 0); day = t; }
    ImGui::PushClipRect(v.Min, v.Max, true);
    const float off = scroll_history_.run("bar", v, content, rh);
    day.clear();
    float at = 0;
    for (size_t i = 0; i < history.size(); i++) {
        const HistoryRow& x = history[i];
        const When t = when(x.when);
        if (t.day != day) {
            day = t.day;
            section(c, v.Min.y + at - off, day.c_str());
            divider(c.Min.x, c.Max.x, v.Min.y + at - off + sh - line_px(size::hairline));
            at += sh;
        }
        const float y = v.Min.y + at - off, cy = ImFloor(y + rh / 2), k = px(size::control);
        at += rh;
        if (y > v.Max.y + rh || y + rh < v.Min.y - rh) continue;
        ImGui::PushID(int(i));
        const char* label = x.was_restore ? "Undo" : "Restore";
        const float bw = px(size::col_button), room = c.GetWidth() - px(size::wide) - bw - px(size::page);
        std::string what;
        if (x.was_restore) what = "Restored " + (x.to_serato ? plural(x.to_serato, "music file", "music files") + (x.to_rekordbox ? " and rekordbox" : "") : std::string("rekordbox"));
        else what = x.to_rekordbox && x.to_serato ? plural(x.to_rekordbox, "cue", "cues") + " to rekordbox, " + number(x.to_serato) + " to Serato" : x.to_serato ? plural(x.to_serato, "cue", "cues") + " to Serato" : x.to_rekordbox || !x.comments ? plural(x.to_rekordbox, "cue", "cues") + " to rekordbox" : "";
        if (x.comments) what += (what.empty() ? "" : ", ") + plural(x.comments, "comment", "comments") + (x.to_rekordbox && !x.to_serato ? "" : " to rekordbox");
        std::string more = joined(x.folder, t.time);
        if (x.conflicts) more = joined(more, plural(x.conflicts, "conflict", "conflicts"));
        if (x.problems) more = joined(more, plural(x.problems, "problem", "problems"));
        icon_at(d, x.was_restore ? icon::undo : icon::sync, c.Min.x + px(size::icon) / 2, cy, color::muted);
        text(d, fonts.medium, type::body, c.Min.x + px(size::wide), cy - px(size::pair), color::text, what, room);
        text(d, fonts.regular, type::body, c.Min.x + px(size::wide), cy + px(size::pair), color::muted, more, room);
        if (!x.can_restore) text(d, fonts.regular, type::body, c.Max.x - width(fonts.regular, type::body, "Backup deleted"), cy, color::dim, "Backup deleted");
        else if (button("restore", {c.Max.x - bw, cy - k / 2, c.Max.x, cy + k / 2}, label, nullptr, Look::quiet, !restoring)) {
            const std::string id = x.id;
            ask({x.was_restore ? "Undo this restore?" : "Take back this sync?",
                 "The tracks this " + std::string(x.was_restore ? "restore" : "sync") + " changed get the cues and comments they had before it. If you changed those cues since, that is replaced too. DJSync makes a new backup first, so you can undo this.",
                 label, "Cancel", {}, [this, id] { backend->restore(id); }});
        }
        follow_focus(scroll_history_, at - rh, at);
        divider(c.Min.x, c.Max.x, y + rh - line_px(size::hairline));
        ImGui::PopID();
    }
    scroll_history_.draw();
    ImGui::PopClipRect();
}

void App::settings_page(ImRect area) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImRect c = column(area);
    header(c, "Settings", "Changes are saved at once.", 0);
    const ImRect v(area.Min.x, area.Min.y + px(size::header), area.Max.x, area.Max.y);
    const float rh = px(size::setting_row), sh = px(size::section), k = px(size::control);
    ImGui::PushClipRect(v.Min, v.Max, true);
    const float off = scroll_settings_.run("bar", v, sh * 4 + rh * 13 + px(size::page), rh);
    float at = 0;
    auto head = [&](const char* name) { section(c, v.Min.y + at - off, name); at += sh; divider(c.Min.x, c.Max.x, v.Min.y + at - off - line_px(size::hairline)); };
    auto row = [&](const char* title, const std::string& s, float keep) {
        const float y = v.Min.y + at - off, cy = ImFloor(y + rh / 2), room = c.GetWidth() - keep - px(size::page);
        text(d, fonts.medium, type::body, c.Min.x, cy - px(size::pair), color::text, title, room);
        text(d, fonts.regular, type::body, c.Min.x, cy + px(size::pair), color::muted, s, room);
        divider(c.Min.x, c.Max.x, y + rh - line_px(size::hairline));
        at += rh;
        return cy;
    };
    auto keep_in_view = [&] { follow_focus(scroll_settings_, at - rh, at); };
    auto choice = [&](const char* id, float cy, const Segment* s, int n, int now) { const int i = segments(id, {c.Max.x - segments_width(s, n), cy - k / 2}, s, n, now); keep_in_view(); return i != now ? i : -1; };

    head("Syncing");
    const Segment who[] = {{"Serato", -1, false}, {"rekordbox", -1, false}};
    float cy = row("Main program", "If you change the same cue in both programs, this one wins.", segments_width(who, 2));
    if (int i = choice("primary", cy, who, 2, int(settings.primary)); i >= 0) { settings.primary = Program(i); backend->settings_changed(); }
    cy = row("Automatic sync", "Syncs a few seconds after you change cues, while DJSync is open or next to the clock.", px(size::toggle_w));
    if (toggle("auto", {c.Max.x, cy}, settings.auto_sync)) { settings.auto_sync = !settings.auto_sync; backend->settings_changed(); }
    keep_in_view();
    for (const Program p : {Program::serato, Program::rekordbox}) {
        const ProgramLibrary& l = p == Program::serato ? programs.serato : programs.rekordbox;
        const float cw = button_width("Change"), aw = l.chosen ? button_width("Use default") + px(size::gap) : 0;
        ImGui::PushID(int(p));
        cy = row(p == Program::serato ? "Serato library" : "rekordbox library", !l.file.empty() ? short_path(l.file, c.GetWidth() - cw - aw - px(size::page)) : p == Program::serato ? "Not found. DJSync only uses it to suggest folders." : "Not found. Choose its library file (master.db).", cw + aw);
        if (aw > 0 && button("default", {c.Max.x - cw - aw, cy - k / 2, c.Max.x - cw - px(size::gap), cy + k / 2}, "Use default", nullptr, Look::plain)) backend->forget_library(p);
        if (button("change", {c.Max.x - cw, cy - k / 2, c.Max.x, cy + k / 2}, "Change", nullptr, Look::quiet)) backend->pick_library(p);
        keep_in_view();
        ImGui::PopID();
    }
    cy = row("Backups", "Before every sync, DJSync saves the old cues of each file and a copy of the rekordbox library.", button_width("Show backups"));
    if (const float w = button_width("Show backups"); button("backups", {c.Max.x - w, cy - k / 2, c.Max.x, cy + k / 2}, "Show backups", nullptr, Look::quiet)) backend->open_backups();
    keep_in_view();

    head("Starting and closing");
    const Segment close[] = {{"Keep running", -1, false}, {"Exit", -1, false}};
    cy = row("When you close the window", "Keep running leaves DJSync next to the clock, ready to sync.", segments_width(close, 2));
    if (int i = choice("close", cy, close, 2, settings.keep_in_tray ? 0 : 1); i >= 0) { settings.keep_in_tray = i == 0; backend->settings_changed(); }
    cy = row("Start with Windows", "DJSync starts next to the clock when you sign in, without opening its window.", px(size::toggle_w));
    if (toggle("startup", {c.Max.x, cy}, starts_with_windows)) backend->start_with_windows(!starts_with_windows);
    keep_in_view();
    const char* desk = on_desktop ? "Added" : "Add to desktop";
    const float dw = button_width("Add to desktop");
    cy = row("Desktop shortcut", on_desktop ? "DJSync is on your desktop." : "Puts DJSync on your desktop, so you can open it from there.", dw);
    if (button("desktop", {c.Max.x - dw, cy - k / 2, c.Max.x, cy + k / 2}, desk, nullptr, Look::quiet, !on_desktop)) backend->desktop_shortcut(true);
    keep_in_view();

    head("Display");
    const Segment how[] = {{"Same as Windows", -1, false}, {"On", -1, false}, {"Reduced", -1, false}};
    cy = row("Animation", "Reduced keeps short fades and leaves out movement.", segments_width(how, 3));
    if (int i = choice("motion", cy, how, 3, int(settings.motion)); i >= 0) { settings.motion = Motion(i); backend->settings_changed(); }
    cy = row("Show frame times", "A small graph of how smoothly DJSync draws, for finding problems.", px(size::toggle_w));
    if (toggle("frames", {c.Max.x, cy}, settings.frame_times)) { settings.frame_times = !settings.frame_times; frame_times.missed = 0; backend->settings_changed(); }
    keep_in_view();

    head("About");
    const auto u = fresh.step;
    const bool newer = newer_version();
    const char* ask_label = newer ? "Show update" : "Check now";
    const float uw = button_width(ask_label) + px(size::pad) + px(size::toggle_w);
    cy = row("Look for updates", newer ? "DJSync " + fresh.version + " is available." : u == Update::looking ? "Checking" : u == Update::newest ? "You have the newest version." : u == Update::failed ? sentence(fresh.problem) : u >= Update::fetching ? "Updating to DJSync " + fresh.version + "." : "Asks GitHub for the newest version when DJSync starts, and once a day. Nothing about your music is sent.", uw);
    if (button("updates", {c.Max.x - uw, cy - k / 2, c.Max.x - px(size::toggle_w) - px(size::pad), cy + k / 2}, ask_label, nullptr, Look::quiet, newer || u == Update::none || u == Update::newest || u == Update::failed)) { if (newer) show_update(); else backend->look_for_update(); }
    keep_in_view();
    if (toggle("look", {c.Max.x, cy}, settings.look_for_updates)) { settings.look_for_updates = !settings.look_for_updates; backend->settings_changed(); }
    keep_in_view();
    cy = row("Count this copy", "Adds one to a download counter on GitHub, to see how many people use DJSync. Nothing about you or your music is sent.", px(size::toggle_w));
    if (toggle("count", {c.Max.x, cy}, settings.count_copy)) { settings.count_copy = !settings.count_copy; backend->settings_changed(); }
    keep_in_view();
    cy = row(("DJSync " + version).c_str(), "Your music and cues stay on this PC. Not made by or connected to Serato or AlphaTheta.", button_width("Show licenses"));
    if (const float w = button_width("Show licenses"); button("licenses", {c.Max.x - w, cy - k / 2, c.Max.x, cy + k / 2}, "Show licenses", nullptr, Look::quiet)) backend->open_licenses();
    keep_in_view();
    scroll_settings_.draw();
    ImGui::PopClipRect();
}

} // namespace app
