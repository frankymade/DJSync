#include "app/library_view.hpp"
#include "ui/window.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace app {
using namespace ui;

std::string number(int n) {
    std::string s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ",");
    return s;
}
std::string clock(float t, bool tenths) {
    char b[32];
    int n = int(t * 10 + 0.5f);
    if (tenths) snprintf(b, sizeof b, "%d:%02d.%d", n / 600, n / 10 % 60, n % 10);
    else snprintf(b, sizeof b, "%d:%02d", int(t + 0.5f) / 60, int(t + 0.5f) % 60);
    return b;
}
static std::string plural(int n, const char* one, const char* many) { return number(n) + " " + (n == 1 ? one : many); }
static int differing(const Track& t, int* serato = nullptr) {
    int n = 0, s = 0;
    for (int i = 0; i < 8; i++) if (t.serato[i] != t.rekordbox[i]) { n++; s += t.to_serato >> i & 1; }
    if (serato) *serato = s;
    return n;
}
// Case is ignored for basic Latin letters; other scripts match exactly.
static bool contains(const std::string& s, const std::string& lower) {
    return std::search(s.begin(), s.end(), lower.begin(), lower.end(), [](char a, char b) { return std::tolower((unsigned char)a) == (unsigned char)b; }) != s.end();
}

void LibraryView::recount() {
    count_ = {};
    cues_ = 0;
    for (auto& t : lib.tracks) {
        count_[0]++;
        if (t.state == State::pending || t.state == State::waiting) { count_[1]++; cues_ += differing(t); }
        if (t.state == State::conflict) count_[2]++;
        if (t.state == State::missing || t.state == State::blocked) count_[3]++;
    }
}
void LibraryView::refilter(bool animate) {
    std::string q = query_;
    for (char& c : q) c = char(std::tolower((unsigned char)c));
    shown_.clear();
    for (int i = 0; i < int(lib.tracks.size()); i++) {
        auto& t = lib.tracks[size_t(i)];
        const bool in = filter_ == 0 || (filter_ == 1 && (t.state == State::pending || t.state == State::waiting)) || (filter_ == 2 && t.state == State::conflict)
            || (filter_ == 3 && (t.state == State::missing || t.state == State::blocked));
        if (in && (q.empty() || contains(t.title, q) || contains(t.artist, q))) shown_.push_back(i);
    }
    scroll_ = {};
    scroll_jump_ = true;
    fresh_.clear();
    glide_until_ = animate ? anim::now() + time::change : 0;
}
void LibraryView::changed() { flights_.clear(); selected_ = -1; recount(); refilter(false); }
void LibraryView::set_filter(int f) { filter_ = f; refilter(true); }
void LibraryView::select(int track, bool animate) {
    if (!animate) anim::jump(ImHashStr("inspector"), track >= 0 ? 1.0f : 0.0f);
    selected_ = track;
}
void LibraryView::track_synced(size_t i) {
    Track& t = lib.tracks[i];
    Flight f;
    f.start = anim::now();
    f.to_serato = t.to_serato;
    for (int p = 0; p < 8; p++) {
        if (t.serato[p] == t.rekordbox[p]) continue;
        const bool up = t.to_serato >> p & 1;
        auto& to = up ? t.serato[p] : t.rekordbox[p];
        f.before[p] = to;
        to = up ? t.rekordbox[p] : t.serato[p];
        f.mask |= uint8_t(1 << p);
        f.pad[p].target = 1;
    }
    f.seen = frame_;
    flights_[int(i)] = f;
    t.state = State::synced;
    recount();
}

void LibraryView::draw(ImRect a) {
    frame_++;
    std::erase_if(flights_, [&](auto& f) { return f.second.seen < frame_ - 2; });
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float w = a.GetWidth(), page = px(size::page);
    col_.title = a.Min.x + page;
    col_.title_w = ImFloor(ImClamp(w * size::col_title_share, px(size::col_title_min), px(size::col_title_max)));
    col_.length = col_.title + col_.title_w + px(size::col_length); // right edge
    col_.status_w = px(size::col_status);
    col_.status = a.Max.x - page - col_.status_w;
    col_.rail = col_.length + px(size::page);
    col_.rail_w = col_.status - px(size::page) - col_.rail;

    ImRect r = a;
    r.Max.y = r.Min.y + px(size::header);
    header(r);
    const bool show_notice = rekordbox_open && (phase == Phase::ready || phase == Phase::done || phase == Phase::syncing);
    const float open = anim::spring(ImHashStr("notice"), show_notice ? 1.0f : 0.0f, time::segment);
    r = {a.Min.x, r.Max.y, a.Max.x, r.Max.y + ImFloor(px(size::notice + size::pad) * open)};
    if (open > 0.01f) notice(r, open);
    r = {a.Min.x, r.Max.y, a.Max.x, r.Max.y + px(size::toolbar)};
    // Filters and search have nothing to work on without tracks.
    if (phase != Phase::unavailable && (phase == Phase::loading || !lib.tracks.empty())) toolbar(r);

    const bool inspect = selected_ >= 0 && phase != Phase::loading && phase != Phase::unavailable;
    const float up = anim::spring(ImHashStr("inspector"), inspect ? 1.0f : 0.0f, time::segment);
    ImRect in(a.Min.x, a.Max.y - ImFloor(px(size::inspector) * up), a.Max.x, a.Max.y);
    in.Max.y = in.Min.y + px(size::inspector);
    ImRect body(a.Min.x, r.Max.y, a.Max.x, ImMin(in.Min.y, a.Max.y));
    if (phase == Phase::unavailable)
        message(body, icon::unlinked, "This folder is not available", "The drive may be unplugged. Connect it, then try again. Nothing was changed.", "Try again", on_retry);
    else if (phase != Phase::loading && lib.tracks.empty())
        message(body, icon::folder, "No music in this folder", "Add MP3, M4A, FLAC, AIFF or WAV files to it, then sync again.", nullptr, {});
    else if (phase != Phase::loading && shown_.empty()) {
        const bool searching = query_[0] != 0;
        const char* none = filter_ == 1 ? "Every track is in sync" : filter_ == 2 ? "No conflicts" : "Nothing was skipped";
        const char* why = filter_ == 1 ? "Cues you change in either program will show up here." : filter_ == 2 ? "You have not changed the same cue in both programs." : "DJSync can sync every track in this folder.";
        message(body, searching ? icon::search : icon::check, searching ? "No tracks found" : none, searching ? "Nothing here matches your search." : why, searching ? "Clear search" : nullptr, [&] { query_[0] = 0; refilter(false); });
    } else list(body);
    if (up > 0.01f && selected_ >= 0) { d->PushClipRect(in.Min, a.Max, true); inspector(in); d->PopClipRect(); }
}

void LibraryView::header(ImRect r) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float page = px(size::page), c = px(size::control), cy = ImFloor(r.GetCenter().y);
    ImRect back(r.Min.x + page - px(size::gap), cy - c / 2, r.Min.x + page - px(size::gap) + c, cy + c / 2);
    Hit b = hit("back", back);
    d->AddRectFilled(back.Min, back.Max, fade(color::fill, b.hover), px(radius::control));
    icon_at(d, icon::back, back.GetCenter().x, cy, mix(color::muted, color::text, b.hover), size::icon + 2);
    focus_ring(d, b, radius::control);
    if (b.clicked && on_back) on_back();

    const float x = back.Max.x + px(size::gap), end = r.Max.x - page;
    ImRect sync(end - px(size::sync_w), cy - c / 2, end, cy + c / 2);
    const float room = sync.Min.x - page - x;
    text(d, fonts.display, type::title, x, cy - px(13), color::text, lib.name, room);
    std::string s;
    const char* unit = phase == Phase::syncing || phase == Phase::loading ? " tracks" : "";
    if (phase == Phase::loading) s = "Reading " + number(done) + " of " + number(total) + unit;
    else if (phase == Phase::syncing) s = "Syncing " + number(done) + " of " + number(total) + unit;
    else if (phase == Phase::unavailable) s = lib.folder;
    else s = lib.folder + "   \xC2\xB7   " + plural(count_[0], "track", "tracks") + "   \xC2\xB7   " + (phase == Phase::done ? "Synced just now" : lib.synced);
    float e = digits_width(fonts.regular, type::body, s) <= room ? digits(d, fonts.regular, type::body, x, cy + px(15), color::muted, s) : text(d, fonts.regular, type::body, x, cy + px(15), color::muted, s, room);
    const float ok = anim::to(ImHashStr("synced"), phase == Phase::done ? 1.0f : 0.0f, time::change);
    if (ok > 0 && e + px(28) < sync.Min.x) icon_at(d, icon::check, e + px(16), cy + px(15), fade(color::text, ok), size::icon_small);

    // A quiet line under the header fills up with the work that is really done.
    const float busy = anim::to(ImHashStr("busy"), phase == Phase::syncing || phase == Phase::loading ? 1.0f : 0.0f, time::change);
    const float part = anim::spring(ImHashStr("part"), total ? float(done) / float(total) : 0.0f, time::segment);
    if (busy > 0) {
        const float y = r.Max.y - px(size::progress_up), h = line_px(size::rail_h);
        d->AddRectFilled({r.Min.x + page, y}, {end, y + h}, fade(color::rail_off, busy), h / 2);
        if (part > 0.001f) d->AddRectFilled({r.Min.x + page, y}, {ImFloor(ImLerp(r.Min.x + page, end, ImSaturate(part))), y + h}, fade(color::text, busy), h / 2);
    }
    if (phase == Phase::syncing) { if (button("sync", sync, "Stop", nullptr, Look::quiet) && on_stop) on_stop(); }
    else {
        const bool can = phase == Phase::ready || phase == Phase::done;
        std::string label = cues_ && can ? "Sync " + plural(cues_, "cue", "cues") : "Sync";
        if (button("sync", sync, label.c_str(), icon::sync, cues_ && can ? Look::primary : Look::quiet, can && !lib.tracks.empty()) && on_sync) on_sync();
    }
}

void LibraryView::notice(ImRect r, float open) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float page = px(size::page);
    ImRect box(r.Min.x + page, r.Max.y - px(size::notice + size::gap), r.Max.x - page, r.Max.y - px(size::gap));
    d->PushClipRect(r.Min, r.Max, true);
    d->AddRectFilled(box.Min, box.Max, fade(color::surface, open), px(radius::control));
    icon_at(d, icon::clock, box.Min.x + px(22), box.GetCenter().y, fade(color::accent, open));
    text(d, fonts.regular, type::body, box.Min.x + px(42), box.GetCenter().y, fade(color::soft, open), "rekordbox is open. DJSync saves its cues and adds them after you close it. Serato cues sync now.", box.GetWidth() - px(58));
    d->PopClipRect();
}

void LibraryView::toolbar(ImRect r) {
    const float page = px(size::page), c = px(size::control), y = ImFloor(r.GetCenter().y - c / 2);
    const Segment s[] = {{"All", count_[0], false}, {"To sync", count_[1], false}, {"Conflicts", count_[2], true}, {"Skipped", count_[3], false}};
    if (int k = segments("filter", {r.Min.x + page, y}, s, 4, filter_); k >= 0 && k != filter_) set_filter(k);
    const float w = ImMin(px(size::search_w), r.GetWidth() * 0.3f);
    if (search_box("search", {r.Max.x - page - w, y, r.Max.x - page, y + c}, query_, sizeof query_, "Search title or artist")) refilter(false);
}

void LibraryView::message(ImRect r, const char* glyph, const char* title, const char* body, const char* action, const std::function<void()>& run) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float a = anim::enter(ImHashStr(title), time::enter), cx = r.GetCenter().x, cy = ImFloor(r.GetCenter().y - px(action ? 44.0f : 20.0f));
    icon_at(d, glyph, cx, cy - px(22), fade(color::muted, a), size::icon + 8);
    text(d, fonts.semibold, type::strong, cx - width(fonts.semibold, type::strong, title) / 2, cy + px(14), fade(color::text, a), title);
    text(d, fonts.regular, type::body, cx - width(fonts.regular, type::body, body) / 2, cy + px(38), fade(color::muted, a), body);
    if (action) {
        const float w = ImCeil(width(fonts.medium, type::body, action)) + px(size::control_pad) * 2;
        if (button("action", {ImFloor(cx - w / 2), cy + px(64), ImFloor(cx - w / 2) + w, cy + px(64 + size::control)}, action, nullptr, Look::quiet) && run) run();
    }
}

void LibraryView::rails(ImDrawList* d, int index, float x, float w, float cy, float alpha, bool active) {
    const Track& t = lib.tracks[size_t(index)];
    const float gap = px(size::rail_gap) / 2, rh = line_px(size::rail_h), cw = px(size::cue_w), ch = px(size::cue_h);
    const float ys[2] = {cy - gap, cy + gap};
    const bool gone = t.state == State::missing;
    for (int s = 0; s < 2; s++)
        d->AddRectFilled({x, ImFloor(ys[s] - rh / 2)}, {x + w, ImFloor(ys[s] - rh / 2) + rh}, fade(s && gone ? color::rail_off : active ? color::line_hover : color::rail, alpha), rh / 2);
    auto at = [&](const Cue& c) { return x + (w - cw) * ImSaturate(c.at / ImMax(1.0f, t.length)); };
    auto mark = [&](const Cue& c, float mx, float my, float a) {
        ImVec2 p(ImFloor(mx + 0.5f), my - ch / 2);
        d->AddRectFilled(p, p + ImVec2(cw, ch), fade(c.color, a * alpha), px(radius::pill));
    };
    auto it = flights_.find(index);
    Flight* f = it == flights_.end() ? nullptr : &it->second;
    bool flying = false;
    for (int p = 0; p < 8; p++) {
        const auto &a = t.serato[size_t(p)], &b = t.rekordbox[size_t(p)];
        if (f && f->mask >> p & 1) {
            const bool up = f->to_serato >> p & 1;
            if (anim::now() - f->start > p * time::stagger) f->pad[p].step(anim::dt(), time::travel, reduced_motion ? 0 : time::travel_bounce);
            const float k = f->pad[p].x, from = ys[up ? 1 : 0], to = ys[up ? 0 : 1];
            flying |= f->pad[p].moving();
            if (auto& old = f->before[size_t(p)]) mark(*old, at(*old), to, 1 - ImSaturate(k));
            if (a) {
                mark(*a, at(*a), from, 1);
                if (!f->before[size_t(p)]) mark(*a, at(*a), to, size::ghost * (1 - ImSaturate(k))); // its place stays marked until it lands
                if (reduced_motion) mark(*a, at(*a), to, k);
                else mark(*a, at(*a), ImLerp(from, to, k), 1);
            }
            continue;
        }
        if (a) mark(*a, at(*a), ys[0], t.state == State::blocked ? 0.4f : 1.0f);
        if (b) mark(*b, at(*b), ys[1], t.state == State::blocked ? 0.4f : 1.0f);
        // Where a cue will land. Only while the direction is known.
        if ((t.state == State::pending || t.state == State::waiting) && a != b) {
            const bool up = t.to_serato >> p & 1;
            if (auto& src = up ? b : a) mark(*src, at(*src), ys[up ? 0 : 1], size::ghost);
        }
    }
    if (f) { f->seen = frame_; if (flying) anim::keep_moving(); else flights_.erase(it); }
}

void LibraryView::row(ImDrawList* d, int index, float y, float hover, bool selected, float alpha) {
    const Track& t = lib.tracks[size_t(index)];
    const float h = px(size::row), cy = ImFloor(y + h / 2);
    if (selected) d->AddRectFilled({col_.title - px(12), y + 1}, {col_.status + col_.status_w + px(12), y + h - 1}, fade(color::row_selected, alpha), px(radius::control));
    else if (hover > 0) d->AddRectFilled({col_.title - px(12), y + 1}, {col_.status + col_.status_w + px(12), y + h - 1}, fade(color::row_hover, hover * alpha), px(radius::control));
    const bool off = t.state == State::blocked || t.state == State::missing;
    text(d, fonts.medium, type::body, col_.title, cy - px(9), fade(off ? color::soft : color::text, alpha), t.title, col_.title_w);
    text(d, fonts.regular, type::body, col_.title, cy + px(9), fade(color::muted, alpha), t.artist, col_.title_w);
    digits(d, fonts.regular, type::body, col_.length, cy, fade(color::muted, alpha), clock(t.length, false), 1);
    rails(d, index, col_.rail, col_.rail_w, cy, alpha, selected);

    int serato = 0;
    const int n = differing(t, &serato);
    const char* glyph = icon::check;
    std::string s = "Synced";
    ImU32 ink = color::muted, mark = color::dim;
    switch (t.state) {
    case State::synced: break;
    case State::pending:
        glyph = serato == n ? icon::up : serato ? icon::sync : icon::down;
        s = serato == n ? std::to_string(n) + " to Serato" : serato ? std::to_string(n) + " to sync" : std::to_string(n) + " to rekordbox";
        ink = mark = color::soft; break;
    case State::waiting: glyph = icon::clock; s = "Waiting for rekordbox"; ink = mark = color::soft; break;
    case State::conflict: glyph = icon::warning; s = "Changed in both"; ink = color::text; mark = color::accent; break;
    case State::missing: glyph = icon::unlinked; s = "Not in rekordbox"; break;
    case State::blocked: glyph = icon::blocked; s = "Not supported yet"; break;
    }
    const float in = anim::enter(ImHashData(&index, sizeof index, 77 + int(t.state)), time::enter) * alpha;
    icon_at(d, glyph, col_.status + px(size::icon) / 2, cy, fade(mark, in));
    text(d, fonts.regular, type::body, col_.status + px(size::status_icon), cy, fade(ink, in), s, col_.status_w - px(size::status_icon));
}

void LibraryView::list(ImRect r) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const float head = px(size::list_head), h = px(size::row);
    const float cy = ImFloor(r.Min.y + head / 2), gap = px(size::rail_gap) / 2 - px(1);
    text(d, fonts.medium, type::eyebrow, col_.title, cy, color::muted, "Track");
    text(d, fonts.medium, type::eyebrow, col_.length - width(fonts.medium, type::eyebrow, "Length"), cy, color::muted, "Length");
    text(d, fonts.medium, type::eyebrow, col_.rail, cy - gap, color::muted, "Serato");
    text(d, fonts.medium, type::eyebrow, col_.rail, cy + gap, color::muted, "rekordbox");
    text(d, fonts.medium, type::eyebrow, col_.status, cy, color::muted, "Status");
    d->AddRectFilled({col_.title, r.Min.y + head - line_px(1)}, {col_.status + col_.status_w, r.Min.y + head}, color::line);
    ImRect v(r.Min.x, r.Min.y + head, r.Max.x, r.Max.y);
    if (v.GetHeight() <= 0) return;
    d->PushClipRect(v.Min, v.Max, true);
    const float inset = px(4);

    if (phase == Phase::loading) {
        // Quiet placeholders in the exact places the tracks will take.
        for (int i = 0; v.Min.y + inset + i * h < v.Max.y; i++) {
            const float y = ImFloor(v.Min.y + inset + i * h + h / 2), a = ImMax(0.0f, 1 - i * h / v.GetHeight());
            auto bar = [&](float x, float by, float bw, float bh) { d->AddRectFilled({x, ImFloor(by - bh / 2)}, {x + bw, ImFloor(by - bh / 2) + bh}, fade(color::rail_off, a), bh / 2); };
            bar(col_.title, y - px(9), col_.title_w * (0.45f + 0.09f * (i * 7 % 5)), px(8));
            bar(col_.title, y + px(9), col_.title_w * (0.25f + 0.07f * (i * 3 % 4)), px(8));
            bar(col_.length - px(30), y, px(30), px(8));
            bar(col_.rail, y - px(size::rail_gap) / 2, col_.rail_w, line_px(size::rail_h));
            bar(col_.rail, y + px(size::rail_gap) / 2, col_.rail_w, line_px(size::rail_h));
            bar(col_.status, y, px(84), px(8));
        }
        d->PopClipRect();
        return;
    }

    const int n = int(shown_.size());
    const float content = n * h + inset * 2, most = ImMax(0.0f, content - v.GetHeight());
    ImRect track(r.Max.x - px(size::scrollbar + size::scrollbar_edge), v.Min.y + inset, r.Max.x - px(size::scrollbar_edge), v.Max.y - inset);
    ImRect hit_area(v.Min.x, v.Min.y, track.Min.x - px(2), v.Max.y);
    Hit area = hit("tracks", hit_area);

    // Keyboard: no animation, the eye has to find the row at once.
    int at = int(std::find(shown_.begin(), shown_.end(), selected_) - shown_.begin());
    if (at == n) at = -1;
    if (ImGui::IsItemFocused()) {
        for (ImGuiKey k : {ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_PageUp, ImGuiKey_PageDown, ImGuiKey_Home, ImGuiKey_End}) ImGui::SetKeyOwner(k, area.id);
        auto key = [&](ImGuiKey k) { return ImGui::IsKeyPressed(k, ImGuiInputFlags_Repeat, area.id); };
        const int page = ImMax(1, int(v.GetHeight() / h) - 1);
        int go = key(ImGuiKey_UpArrow) ? ImMax(0, at - 1) : key(ImGuiKey_DownArrow) ? at + 1 : key(ImGuiKey_PageUp) ? at - page : key(ImGuiKey_PageDown) ? at + page
            : key(ImGuiKey_Home) ? 0 : key(ImGuiKey_End) ? n - 1 : -100000;
        if (go > -100000 && n) {
            go = ImClamp(go, 0, n - 1);
            select(shown_[size_t(go)], false);
            at = go;
            const float bottom = v.GetHeight() - (selected_ >= 0 ? 0.0f : px(size::inspector)), y = inset + go * h;
            scroll_.target = ImClamp(scroll_.target, y + h + inset - bottom, y - inset);
            scroll_jump_ = true;
        }
    }
    const bool over = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::IsMouseHoveringRect(v.Min, v.Max);
    if (over && io.MouseWheel != 0) scroll_.target -= io.MouseWheel * h * 2;

    Hit bar{};
    float thumb = 0, thumb_y = 0;
    if (most > 0) {
        thumb = ImMax(px(size::scrollbar_min), track.GetHeight() * v.GetHeight() / content);
        thumb_y = track.Min.y + (track.GetHeight() - thumb) * ImSaturate(scroll_.x / most);
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
        bar = hit("bar", {track.Min.x - px(2), track.Min.y, r.Max.x, track.Max.y});
        ImGui::PopItemFlag();
        if (bar.held) {
            if (grab_ < 0) grab_ = io.MousePos.y >= thumb_y && io.MousePos.y <= thumb_y + thumb ? io.MousePos.y - thumb_y : thumb / 2;
            scroll_.target = (io.MousePos.y - grab_ - track.Min.y) / ImMax(1.0f, track.GetHeight() - thumb) * most;
            scroll_jump_ = true;
        } else grab_ = -1;
    }
    scroll_.target = ImFloor(ImClamp(scroll_.target, 0.0f, most));
    if (scroll_jump_ || reduced_motion) scroll_ = {scroll_.target, 0, scroll_.target};
    else if (std::fabs(scroll_.x - scroll_.target) > 0.5f) { scroll_.step(anim::dt(), time::scroll, 0); anim::keep_moving(); }
    else scroll_ = {scroll_.target, 0, scroll_.target};
    scroll_jump_ = false;

    const float top = v.Min.y + inset - ImFloor(scroll_.x + 0.5f);
    const int first = ImMax(0, int((v.Min.y - top) / h)), last = ImMin(n, int((v.Max.y - top) / h) + 1);
    const int under = area.hovered ? int(std::floor((io.MousePos.y - top) / h)) : -1;
    const bool glide = anim::now() < glide_until_ && !reduced_motion;
    std::string tip;
    ImVec2 tip_at;
    for (int i = first; i < last; i++) {
        const int id = shown_[size_t(i)];
        const ImGuiID key = ImHashData(&id, sizeof id, area.id);
        float a = 1, y = i * h;
        // After a filter change, rows that stay glide to their new place and new ones fade in.
        const bool was = anim::known(key);
        if (!glide && !anim::moving_now(key)) anim::jump(key, y);
        y = anim::spring(key, y, time::change);
        if (glide && !was) fresh_[id] = anim::now();
        if (auto f = fresh_.find(id); f != fresh_.end()) {
            const float k = ImMax(0.0f, float(anim::now() - f->second) - time::make_room) / time::enter; // after the others have moved
            if (k >= 1) fresh_.erase(f); else { a = ease_out(k); anim::keep_moving(); }
        }
        const float hv = anim::to(key ^ 0x1u, i == under ? 1.0f : 0.0f, time::hover);
        row(d, id, top + ImFloor(y + 0.5f), hv, id == selected_, a);
        if (i != under) continue;
        // Name the cue under the mouse.
        const Track& t = lib.tracks[size_t(id)];
        float best = px(size::cue_reach);
        const float mid = top + i * h + h / 2;
        const Pads& side = io.MousePos.y < mid ? t.serato : t.rekordbox;
        for (int p = 0; p < 8; p++) if (auto& c = side[size_t(p)]) {
            const float x = col_.rail + (col_.rail_w - px(size::cue_w)) * ImSaturate(c->at / ImMax(1.0f, t.length)) + px(size::cue_w) / 2;
            if (float gap_x = std::fabs(io.MousePos.x - x); gap_x < best) {
                best = gap_x;
                tip = std::string(1, char('A' + p)) + "   " + (c->name.empty() ? "" : c->name + "   ") + clock(c->at, true);
                tip_at = {x, mid + (&side == &t.serato ? -1 : 1) * px(size::rail_gap) / 2 - px(size::cue_h) / 2};
            }
        }
    }
    if (area.clicked && under >= 0 && under < n) select(shown_[size_t(under)] == selected_ ? -1 : shown_[size_t(under)], true);
    d->PopClipRect();
    // Rows fade out under the header instead of being cut off by it.
    if (scroll_.x > 0) d->AddRectFilledMultiColor(v.Min, {v.Max.x, v.Min.y + px(16)}, color::canvas, color::canvas, fade(color::canvas, 0), fade(color::canvas, 0));
    if (most > 0) {
        const float o = anim::to(area.id ^ 0x9u, over || bar.held ? 1.0f : 0.0f, time::change);
        d->AddRectFilled({track.Min.x, ImFloor(thumb_y)}, {track.Max.x, ImFloor(thumb_y + thumb)}, mix(color::line, mix(color::line_hover, color::dim, ImMax(bar.hover, bar.press)), o), px(size::scrollbar) / 2);
    }
    if (area.focused && at < 0) focus_ring(d, {area.id, false, false, false, true, 0, 0, {col_.title - px(10), v.Min.y + px(4), col_.status + col_.status_w + px(10), v.Max.y - px(4)}}, radius::control);
    if (!tip.empty()) tooltip(tip_at, tip);
}

void LibraryView::inspector(ImRect r) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const Track& t = lib.tracks[size_t(selected_)];
    d->AddRectFilled(r.Min, r.Max, color::bar);
    d->AddRectFilled(r.Min, {r.Max.x, r.Min.y + line_px(1)}, color::line);
    const float pad = px(size::page);
    text(d, fonts.semibold, type::strong, col_.title, r.Min.y + px(34), color::text, t.title, col_.title_w);
    text(d, fonts.regular, type::body, col_.title, r.Min.y + px(56), color::muted, t.artist, col_.title_w);
    int serato = 0;
    const int n = differing(t, &serato);
    std::string line, more;
    switch (t.state) {
    case State::synced: line = "Both programs have the same cues."; break;
    case State::pending: line = plural(n, "cue is", "cues are") + " ready to sync."; break;
    case State::waiting: line = "Close rekordbox to finish this track."; break;
    case State::conflict: line = "This cue changed in both programs."; more = "Serato wins unless you pick rekordbox."; break;
    case State::missing: line = "Import this track into rekordbox,"; more = "then sync again."; break;
    case State::blocked: line = t.note; break;
    }
    text(d, fonts.regular, type::body, col_.title, r.Min.y + px(more.empty() ? 128.0f : 108.0f), color::soft, line, col_.title_w);
    text(d, fonts.regular, type::body, col_.title, r.Min.y + px(128), color::soft, more, col_.title_w);

    // Pads as columns, programs as rows, so a difference is always one cell above the other.
    const float x0 = col_.rail, lw = px(size::pad_label_w), end = r.Max.x - pad;
    const float cw = ImFloor((end - x0 - lw) / 8), y0 = r.Min.y + px(34), y1 = r.Min.y + px(64), y2 = r.Min.y + px(100), y3 = r.Min.y + px(128);
    text(d, fonts.regular, type::body, x0, y2, color::muted, "Serato");
    text(d, fonts.regular, type::body, x0, y3, color::muted, "rekordbox");
    for (int p = 0; p < 8; p++) {
        const auto &a = t.serato[size_t(p)], &b = t.rekordbox[size_t(p)];
        const float x = x0 + lw + cw * p, bs = px(size::pad_badge), room = cw - px(size::gap);
        const Cue* c = a ? &*a : b ? &*b : nullptr;
        ImVec2 m(x, ImFloor(y0 - bs / 2));
        const char letter[2] = {char('A' + p), 0};
        d->AddRectFilled(m, m + ImVec2(bs, bs), c ? c->color : color::rail_off, px(radius::small) * 0.75f);
        text(d, fonts.semibold, type::eyebrow, m.x + (bs - width(fonts.semibold, type::eyebrow, letter)) / 2, y0, c ? ink_on(c->color) : color::dim, letter);
        if (!c) { text(d, fonts.regular, type::body, x, y2, color::line_hover, "\xE2\x80\x93"); text(d, fonts.regular, type::body, x, y3, color::line_hover, "\xE2\x80\x93"); continue; }
        text(d, fonts.medium, type::body, x, y1, c->name.empty() ? color::muted : color::text, c->name.empty() ? "No name" : c->name, room);
        const bool same = a == b, up = t.to_serato >> p & 1, clash = t.state == State::conflict && !same;
        auto cell = [&](const std::optional<Cue>& v, float y, bool target) {
            ImU32 ink = clash ? color::accent : same ? color::soft : target ? color::muted : color::text;
            const std::optional<Cue>& shown = v || clash ? v : target && t.state != State::missing && t.state != State::blocked ? (up ? b : a) : v;
            if (shown) digits(d, clash ? fonts.medium : fonts.regular, type::body, x, y, ink, clock(shown->at, true));
            else text(d, fonts.regular, type::body, x, y, clash ? color::accent : color::dim, "\xE2\x80\x93");
        };
        cell(a, y2, up);
        cell(b, y3, !up);
    }
}

} // namespace app
