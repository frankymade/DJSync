#include "app/library_view.hpp"
#include "ui/window.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace app {
using namespace ui;

static int bits(uint8_t v) { int n = 0; for (; v; v &= uint8_t(v - 1)) n++; return n; }
static bool same(const std::optional<Cue>& a, const std::optional<Cue>& b) { return a.has_value() == b.has_value() && (!a || (ImFabs(a->at - b->at) < 0.05f && a->name == b->name)); }
std::string changes(const Track& t) {
    const int s = bits(t.to_serato), r = bits(t.to_rekordbox);
    if (!s && !r) return "Comment";
    if (s && r) return std::to_string(r) + " to rekordbox, " + std::to_string(s) + " to Serato";
    return s ? std::to_string(s) + " to Serato" : std::to_string(r) + " to rekordbox";
}
static std::string pads(uint8_t v) {
    std::string s;
    const int n = bits(v);
    for (int p = 0, k = 0; p < 8; p++) if (v >> p & 1) { s += (k ? k == n - 1 ? " and " : ", " : "") + std::string(1, char('A' + p)); k++; }
    return (n == 1 ? "Pad " : "Pads ") + s;
}
void divider(float x0, float x1, float y) { ImGui::GetWindowDrawList()->AddRectFilled({x0, y}, {x1, y + line_px(size::hairline)}, color::line); }
void progress_line(ImGuiID id, float x0, float x1, float y, bool on, float part) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float busy = anim::to(id, on ? 1.0f : 0.0f, time::change), x = anim::spring(id + 1, part, time::segment), h = line_px(size::rail_h);
    if (busy <= 0) return;
    d->AddRectFilled({x0, y}, {x1, y + h}, fade(color::rail, busy), h / 2);
    if (x > 0.001f) d->AddRectFilled({x0, y}, {ImFloor(ImLerp(x0, x1, ImSaturate(x))), y + h}, fade(color::text, busy), h / 2);
}
// Case is ignored for basic Latin letters; other scripts match exactly.
static bool contains(const std::string& s, const std::string& lower) {
    return std::search(s.begin(), s.end(), lower.begin(), lower.end(), [](char a, char b) { return std::tolower((unsigned char)a) == (unsigned char)b; }) != s.end();
}

void LibraryView::recount() {
    count_ = {};
    for (auto& t : lib.tracks) {
        count_.tracks++;
        if (t.state == State::missing || t.state == State::blocked) { count_.skipped++; count_.missing += t.state == State::missing; continue; }
        const bool later = lib.queued && t.state == State::waiting;
        count_.work.cues += bits(t.to_serato) + (later ? 0 : bits(t.to_rekordbox));
        count_.work.comments += t.copy_comment && !later;
        count_.to_sync += t.state == State::pending || t.state == State::waiting;
        count_.conflicts += t.state == State::conflict;
    }
}
void LibraryView::reindex() {
    index_.clear();
    for (int i = 0; i < int(lib.tracks.size()); i++) index_[lib.tracks[size_t(i)].file] = i;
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
    if (std::find(shown_.begin(), shown_.end(), selected_) == shown_.end()) selected_ = -1; // no details of a track that is not in the list
    scroll_.go(0);
    fresh_.clear();
    glide_until_ = animate ? anim::now() + time::change : 0;
}
void LibraryView::changed() { flights_.clear(); queue_.clear(); after_.reset(); selected_ = -1; recount(); reindex(); refilter(false); }
void LibraryView::replace(Library&& now) {
    const std::string chosen = selected_ >= 0 ? lib.tracks[size_t(selected_)].file : "";
    const float y = scroll_.at();
    std::unordered_map<std::string, Flight> air;
    for (auto& [i, f] : flights_) air[lib.tracks[size_t(i)].file] = f;
    lib = std::move(now);
    recount();
    reindex();
    auto it = index_.find(chosen);
    selected_ = chosen.empty() || it == index_.end() ? -1 : it->second;
    refilter(false);
    scroll_.go(y);
    flights_.clear();
    for (auto& [file, f] : air) if (auto k = index_.find(file); k != index_.end()) flights_[k->second] = f;
}
void LibraryView::track_synced(Track now) { queue_.push_back(std::move(now)); }
void LibraryView::finish(Library&& now, bool synced) { after_ = std::move(now); after_synced_ = synced; }
void LibraryView::drop_notice(const std::string& text) {
    if (lib.notice == text) lib.notice.clear();
    if (after_ && after_->notice == text) after_->notice.clear();
}
void LibraryView::tick(bool visible) {
    if (!queue_.empty()) {
        // rekordbox gets all its cues in one step. They still leave one after the other, but nobody waits for that.
        size_t n = visible ? size_t(std::ceil(float(queue_.size()) * ImMin(1.0f, anim::dt() / time::catch_up))) : queue_.size();
        for (; n; n--) { apply(std::move(queue_.front()), visible); queue_.pop_front(); }
        recount();
        anim::keep_moving();
    } else if (after_) {
        replace(std::move(*after_));
        after_.reset();
        phase = after_synced_ ? Phase::done : Phase::ready;
        anim::keep_moving();
    }
}
void LibraryView::set_filter(int f) { filter_ = f; refilter(true); }
void LibraryView::select(int track, bool animate) {
    if (!animate) anim::jump(ImHashStr("inspector"), track >= 0 ? 1.0f : 0.0f);
    if (track >= 0 && selected_ < 0) reveal_until_ = anim::now() + time::segment * 2; // the panel must not cover the row
    selected_ = track;
}
bool LibraryView::escape() {
    if (selected_ < 0) return false;
    select(-1, false);
    return true;
}
void LibraryView::apply(Track&& now, bool animate) {
    auto it = index_.find(now.file);
    if (it == index_.end()) return;
    Track& t = lib.tracks[size_t(it->second)];
    Flight f;
    f.start = anim::now();
    f.seen = frame_;
    for (size_t p = 0; p < 8; p++) {
        const uint8_t bit = uint8_t(1 << p);
        if (t.to_serato & ~now.to_serato & bit) { f.up |= bit; f.before[p] = t.serato[p]; }
        else if (t.to_rekordbox & ~now.to_rekordbox & bit) { f.down |= bit; f.before[p] = t.rekordbox[p]; }
        f.pad[p].target = 1;
    }
    t = std::move(now);
    if (animate && (f.up | f.down)) flights_[it->second] = f;
}

void LibraryView::draw(ImRect a) {
    // Cues that were in the air when the screen was left have landed since.
    if (ImGui::GetFrameCount() > drawn_ + 1) flights_.clear();
    drawn_ = ImGui::GetFrameCount();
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
    const bool show_notice = !lib.notice.empty() && (phase == Phase::ready || phase == Phase::done);
    const float open = anim::spring(ImHashStr("notice"), show_notice ? 1.0f : 0.0f, time::segment);
    r = {a.Min.x, r.Max.y, a.Max.x, r.Max.y + ImFloor(px(size::notice + size::pad) * open)};
    if (open > 0.01f) notice(r, open);
    r = {a.Min.x, r.Max.y, a.Max.x, r.Max.y + px(size::toolbar)};
    // Filters and search have nothing to work on without tracks.
    if (phase != Phase::unavailable && (phase == Phase::loading || !lib.tracks.empty())) toolbar(r);

    const bool inspect = selected_ >= 0 && phase != Phase::loading && phase != Phase::unavailable;
    const float up = anim::spring(ImHashStr("inspector"), inspect ? 1.0f : 0.0f, time::segment);
    // One line more for a comment.
    const bool says = inspect && !(lib.tracks[size_t(selected_)].comment.empty() && lib.tracks[size_t(selected_)].rekordbox_comment.empty());
    const ImGuiID line = ImHashStr("inspector comment");
    if (inspect) says_ = says; // stays while the panel closes
    if (up <= 0.01f) anim::jump(line, says_ ? 1.0f : 0.0f);
    const float tall = ImFloor(px(size::inspector) + px(size::inspector_comment) * anim::spring(line, says_ ? 1.0f : 0.0f, time::change));
    ImRect in(a.Min.x, a.Max.y - ImFloor(tall * up), a.Max.x, a.Max.y);
    in.Max.y = in.Min.y + tall;
    panel_ = a.Max.y - in.Min.y;
    ImRect body(a.Min.x, r.Max.y, a.Max.x, ImMin(in.Min.y, a.Max.y));
    if (phase == Phase::unavailable)
        message(body, icon::unlinked, "This folder is not available", lib.notice.empty() ? "The drive may be unplugged. Connect it, then try again. Nothing was changed." : lib.notice, "Try again", on_retry);
    else if (phase != Phase::loading && lib.tracks.empty())
        message(body, icon::folder, "No music in this folder", "Add MP3, M4A, FLAC, AIFF or WAV files to it, then check again.", "Check again", on_retry);
    else if (phase != Phase::loading && shown_.empty()) {
        const bool searching = query_[0] != 0;
        const char* none = filter_ == 1 ? "Every track is in sync" : filter_ == 2 ? "No conflicts" : "Nothing was skipped";
        const char* why = filter_ == 1 ? "Cues you change in either program, and new Serato comments, will show up here." : filter_ == 2 ? "You have not changed the same cue in both programs." : "DJSync can sync every track in this folder.";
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
    text(d, fonts.display, type::title, x, cy - px(size::title_up), color::text, lib.name, room);
    const bool busy = phase == Phase::syncing || phase == Phase::loading;
    std::string s;
    if (busy) s = stage.empty() ? "Starting" : total ? stage + "   " + number(done) + " of " + number(total) : stage;
    else if (phase == Phase::unavailable) s = lib.folder;
    else s = joined(joined(lib.folder, plural(count_.tracks, "track", "tracks")), phase == Phase::done ? "Synced just now" : lib.synced.empty() ? "Not synced yet" : "Synced " + moment(lib.synced));
    const float y = cy + px(size::title_down);
    const float e = (busy ? numbers : text)(d, fonts.regular, type::body, x, y, color::muted, s, room);
    const float ok = anim::to(ImHashStr("synced"), phase == Phase::done ? 1.0f : 0.0f, time::change);
    if (ok > 0 && e + px(size::page + size::half) < sync.Min.x) icon_at(d, icon::check, e + px(size::pad), y, fade(color::text, ok), size::icon_small);

    // A quiet line under the header fills up with the work that is really done.
    progress_line(ImGui::GetID("busy"), r.Min.x + page, end, r.Max.y - px(size::progress_up), busy, part);
    if (phase == Phase::syncing) { if (button("sync", sync, "Stop", nullptr, Look::quiet) && on_stop) on_stop(); }
    else {
        const bool can = phase == Phase::ready || phase == Phase::done, some = can && count_.work.all();
        std::string label = some ? "Sync " + named(count_.work) : "Sync";
        if (button("sync", sync, label.c_str(), icon::sync, some ? Look::primary : Look::quiet, can && !lib.tracks.empty()) && on_sync) on_sync();
    }
}

void LibraryView::notice(ImRect r, float open) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float page = px(size::page);
    ImRect box(r.Min.x + page, r.Max.y - px(size::notice + size::gap), r.Max.x - page, r.Max.y - px(size::gap));
    d->PushClipRect(r.Min, r.Max, true);
    d->AddRectFilled(box.Min, box.Max, fade(color::surface, open), px(radius::control));
    icon_at(d, lib.notice_warns ? icon::warning : icon::clock, box.Min.x + px(size::page), box.GetCenter().y, fade(color::accent, open));
    text(d, fonts.regular, type::body, box.Min.x + px(size::col_pad), box.GetCenter().y, fade(color::soft, open), lib.notice, box.GetWidth() - px(size::col_pad + size::pad));
    d->PopClipRect();
}

void LibraryView::toolbar(ImRect r) {
    const float page = px(size::page), c = px(size::control), y = ImFloor(r.GetCenter().y - c / 2);
    const Segment s[] = {{"All", count_.tracks, false}, {"To sync", count_.to_sync, false}, {"Conflicts", count_.conflicts, true}, {"Skipped", count_.skipped, false}};
    if (int k = segments("filter", {r.Min.x + page, y}, s, 4, filter_); k >= 0 && k != filter_) set_filter(k);
    const float w = ImFloor(ImMin(px(size::search_w), r.GetWidth() * size::search_share));
    const float ex = r.Min.x + page + segments_width(s, 4) + px(size::gap), ew = button_width("Export for rekordbox", icon::export_file);
    if (filter_ == 3 && count_.missing && on_export && ex + ew < r.Max.x - page - w - px(size::gap) && button("export", {ex, y, ex + ew, y + c}, "Export for rekordbox", icon::export_file, Look::plain)) on_export();
    if (search_box("search", {r.Max.x - page - w, y, r.Max.x - page, y + c}, query_, sizeof query_, "Search title or artist")) refilter(false);
}

void message(ImRect r, const char* glyph, const char* title, const std::string& body, const char* action, const std::function<void()>& run) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float a = anim::enter(ImGui::GetID(title), time::enter), cx = ImFloor(r.GetCenter().x), wrap = ImMin(px(size::toast_max), r.GetWidth() - px(size::page) * 2);
    const float bh = paragraph_height(fonts.regular, type::body, body, wrap), gap = px(size::pad), line = px(size::line), ih = px(size::icon_big);
    float y = ImFloor(r.GetCenter().y - (ih + gap + line + px(size::half) + bh + (action ? gap + px(size::control) : 0)) / 2);
    icon_at(d, glyph, cx, y + ih / 2, fade(color::muted, a), size::icon_big);
    y += ih + gap;
    text(d, fonts.semibold, type::strong, cx - width(fonts.semibold, type::strong, title) / 2, y + line / 2, fade(color::text, a), title);
    y += line + px(size::half);
    y = paragraph(d, fonts.regular, type::body, cx - wrap / 2, y, fade(color::muted, a), body, wrap, true);
    if (action) {
        const float w = button_width(action), x = ImFloor(cx - w / 2);
        if (button("action", {x, y + gap, x + w, y + gap + px(size::control)}, action, nullptr, Look::quiet) && run) run();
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
    const float still = t.state == State::blocked ? color::off : 1.0f;
    for (int p = 0; p < 8; p++) {
        const auto &a = t.serato[size_t(p)], &b = t.rekordbox[size_t(p)];
        if (f && (f->up | f->down) >> p & 1) {
            const bool up = f->up >> p & 1;
            if (anim::now() - f->start > p * time::stagger) f->pad[p].step(anim::dt(), time::travel, reduced_motion ? 0 : time::travel_bounce);
            const float k = f->pad[p].x, from = ys[up ? 1 : 0], to = ys[up ? 0 : 1];
            flying |= f->pad[p].moving();
            const auto &src = up ? b : a, &now = up ? a : b;
            if (auto& old = f->before[size_t(p)]) mark(*old, at(*old), to, 1 - ImSaturate(k));
            if (src) mark(*src, at(*src), from, 1);
            if (!now) continue;
            if (!f->before[size_t(p)]) mark(*now, at(*now), to, size::ghost * (1 - ImSaturate(k))); // its place stays marked until it lands
            Cue c = *now;
            if (src) c.color = mix(src->color, now->color, k); // each program has its own shades
            if (reduced_motion) mark(c, at(c), to, k);
            else mark(c, at(c), ImLerp(from, to, k), 1);
            continue;
        }
        if (a) mark(*a, at(*a), ys[0], still);
        if (b) mark(*b, at(*b), ys[1], still);
        // Where a cue will land. Only while the direction is known.
        if (t.state == State::pending || t.state == State::waiting) {
            if (t.to_serato >> p & 1) { if (b) mark(*b, at(*b), ys[0], size::ghost); }
            else if (t.to_rekordbox >> p & 1) { if (a) mark(*a, at(*a), ys[1], size::ghost); }
        }
    }
    if (f) { f->seen = frame_; if (flying) anim::keep_moving(); else flights_.erase(it); }
}

void LibraryView::row(ImDrawList* d, int index, float y, float hover, bool selected, float alpha) {
    const Track& t = lib.tracks[size_t(index)];
    const float h = px(size::row), cy = ImFloor(y + h / 2);
    if (selected) d->AddRectFilled({col_.title - px(size::step), y + 1}, {col_.status + col_.status_w + px(size::step), y + h - 1}, fade(color::row_selected, alpha), px(radius::control));
    else if (hover > 0) d->AddRectFilled({col_.title - px(size::step), y + 1}, {col_.status + col_.status_w + px(size::step), y + h - 1}, fade(color::row_hover, hover * alpha), px(radius::control));
    const bool off = t.state == State::blocked || t.state == State::missing;
    text(d, fonts.medium, type::body, col_.title, t.artist.empty() ? cy : cy - px(size::pair), fade(off ? color::soft : color::text, alpha), t.title, col_.title_w);
    text(d, fonts.regular, type::body, col_.title, cy + px(size::pair), fade(color::muted, alpha), t.artist, col_.title_w);
    digits(d, fonts.regular, type::body, col_.length, cy, fade(color::muted, alpha), t.guessed ? "\xE2\x80\x93" : clock(t.length, false), 1);
    rails(d, index, col_.rail, col_.rail_w, cy, alpha, selected);

    const char* glyph = icon::check;
    std::string s = "Synced";
    ImU32 ink = color::muted, mark = color::dim;
    switch (t.state) {
    case State::synced: break;
    case State::pending:
        glyph = t.to_serato && t.to_rekordbox ? icon::sync : t.to_serato ? icon::up : icon::down;
        s = t.to_serato && t.to_rekordbox ? std::to_string(bits(t.to_serato) + bits(t.to_rekordbox)) + " to sync" : changes(t);
        ink = mark = color::soft; break;
    case State::waiting: glyph = icon::clock; s = "Waiting for rekordbox"; ink = mark = color::soft; break;
    case State::conflict: glyph = icon::warning; s = "Changed in both"; ink = color::text; mark = color::accent; break;
    case State::missing: glyph = icon::unlinked; s = "Not in rekordbox"; break;
    case State::blocked: glyph = icon::blocked; s = "Skipped"; break;
    }
    const float in = anim::enter(ImHashData(&index, sizeof index, 77 + int(t.state)), time::enter) * alpha;
    icon_at(d, glyph, col_.status + px(size::icon) / 2, cy, fade(mark, in));
    text(d, fonts.regular, type::body, col_.status + px(size::status_icon), cy, fade(ink, in), s, col_.status_w - px(size::status_icon));
}

void LibraryView::list(ImRect r) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const float head = px(size::list_head), h = px(size::row);
    const float cy = ImFloor(r.Min.y + head / 2), gap = px(size::rail_gap) / 2 - line_px(size::hairline);
    text(d, fonts.medium, type::eyebrow, col_.title, cy, color::muted, "Track");
    text(d, fonts.medium, type::eyebrow, col_.length - width(fonts.medium, type::eyebrow, "Length"), cy, color::muted, "Length");
    text(d, fonts.medium, type::eyebrow, col_.rail, cy - gap, color::muted, "Serato");
    text(d, fonts.medium, type::eyebrow, col_.rail, cy + gap, color::muted, "rekordbox");
    text(d, fonts.medium, type::eyebrow, col_.status, cy, color::muted, "Status");
    d->AddRectFilled({col_.title, r.Min.y + head - line_px(size::hairline)}, {col_.status + col_.status_w, r.Min.y + head}, color::line);
    ImRect v(r.Min.x, r.Min.y + head, r.Max.x, r.Max.y);
    if (v.GetHeight() <= 0) return;
    d->PushClipRect(v.Min, v.Max, true);
    const float inset = px(size::half);

    if (phase == Phase::loading) {
        // Quiet placeholders in the exact places the tracks will take.
        for (int i = 0; v.Min.y + inset + i * h < v.Max.y; i++) {
            const float y = ImFloor(v.Min.y + inset + i * h + h / 2), a = ImMax(0.0f, 1 - i * h / v.GetHeight());
            auto bar = [&](float x, float by, float bw, float bh) { d->AddRectFilled({x, ImFloor(by - bh / 2)}, {x + bw, ImFloor(by - bh / 2) + bh}, fade(color::rail_off, a), bh / 2); };
            bar(col_.title, y - px(size::pair), col_.title_w * (0.45f + 0.09f * (i * 7 % 5)), px(size::bone));
            bar(col_.title, y + px(size::pair), col_.title_w * (0.25f + 0.07f * (i * 3 % 4)), px(size::bone));
            bar(col_.length - px(size::bone_short), y, px(size::bone_short), px(size::bone));
            bar(col_.rail, y - px(size::rail_gap) / 2, col_.rail_w, line_px(size::rail_h));
            bar(col_.rail, y + px(size::rail_gap) / 2, col_.rail_w, line_px(size::rail_h));
            bar(col_.status, y, px(size::bone_long), px(size::bone));
        }
        d->PopClipRect();
        return;
    }

    const int n = int(shown_.size());
    Hit area = hit("tracks", {v.Min.x, v.Min.y, v.Max.x - px(size::scrollbar + size::scrollbar_edge * 2), v.Max.y});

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
            scroll_.show(go * h, (go + 1) * h + inset * 2);
        }
    }
    if (io.MouseWheel != 0) reveal_until_ = 0;
    if (at >= 0 && anim::now() < reveal_until_) { scroll_.show(at * h, (at + 1) * h + inset * 2); anim::keep_moving(); }
    const float top = v.Min.y + inset - scroll_.run("bar", v, n * h + inset * 2, h * 2);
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
        if (lib.tracks[size_t(id)].state == State::blocked && io.MousePos.x >= col_.status) {
            tip = sentence(lib.tracks[size_t(id)].note);
            tip_at = {ImFloor(col_.status + col_.status_w / 2), top + i * h + h / 2 - px(size::gap)};
            continue;
        }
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
    scroll_.draw();
    if (area.focused && at < 0) focus_ring(d, {area.id, false, false, false, true, 0, 0, {col_.title - px(size::gap), v.Min.y + px(size::half), col_.status + col_.status_w + px(size::gap), v.Max.y - px(size::half)}}, radius::control);
    if (!tip.empty()) tooltip(tip_at, tip);
}

void LibraryView::inspector(ImRect r) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const Track& t = lib.tracks[size_t(selected_)];
    d->AddRectFilled(r.Min, r.Max, color::bar);
    d->AddRectFilled(r.Min, {r.Max.x, r.Min.y + line_px(size::hairline)}, color::line);
    const float pad = px(size::page);
    text(d, fonts.semibold, type::strong, col_.title, r.Min.y + px(size::pads_top), color::text, t.title, col_.title_w);
    text(d, fonts.regular, type::body, col_.title, r.Min.y + px(size::pads_name - size::gap), color::muted, t.artist, col_.title_w);
    std::string line;
    switch (t.state) {
    case State::synced: line = "Both programs have the same cues."; break;
    case State::pending: line = "Ready to sync: " + (t.to_serato || t.to_rekordbox ? changes(t) + (t.copy_comment ? ", and the comment" : "") : "the comment") + "."; break;
    case State::waiting: line = "Close rekordbox to finish this track."; break;
    case State::conflict: line = pads(t.conflict) + " changed in both. Use the cue from:"; break;
    case State::missing: line = "Import this track into rekordbox, then check again."; break;
    case State::blocked: line = sentence(t.note); break;
    }
    const bool still = phase == Phase::ready || phase == Phase::done;
    const float foot = r.Max.y - px(size::pad), ch = px(size::control);
    const bool act = t.state == State::conflict || t.state == State::blocked;
    const float tw = col_.rail - col_.title - px(size::page); // up to the pad table
    const float lines = paragraph_height(fonts.regular, type::body, line, tw);
    if (!act) paragraph(d, fonts.regular, type::body, col_.title, ImFloor(foot - lines), color::soft, line, tw);
    else {
        // There is room for two lines above the buttons. A longer reason is shown in full when pointed at.
        if (lines > px(size::line) && lines <= px(size::line) * 2 + 1) paragraph(d, fonts.regular, type::body, col_.title, ImFloor(foot - ch - px(size::gap) - lines), color::soft, line, tw);
        else {
            const float ty = foot - ch - px(size::line) / 2 - px(size::gap);
            text(d, fonts.regular, type::body, col_.title, ty, color::soft, line, tw);
            if (ImRect(col_.title, ty - px(size::line) / 2, col_.title + tw, ty + px(size::line) / 2).Contains(ImGui::GetIO().MousePos) && width(fonts.regular, type::body, line) > tw) tooltip({col_.title + tw / 2, ty - px(size::gap)}, line);
        }
        if (t.state == State::conflict) {
            const Segment s[] = {{"Serato", -1, false}, {"rekordbox", -1, false}};
            const int k = segments("winner", {col_.title, foot - ch}, s, 2, int(primary), still);
            if (k >= 0 && on_choose) on_choose(t, Program(k));
        } else {
            const float w = button_width("Try again");
            if (button("again", {col_.title, foot - ch, col_.title + w, foot}, "Try again", nullptr, Look::quiet, still) && on_retry_track) on_retry_track(t);
            const float x = col_.title + w + px(size::gap), fw = button_width("Start fresh");
            if (t.can_start_fresh && button("fresh", {x, foot - ch, x + fw, foot}, "Start fresh", nullptr, Look::quiet, still) && on_start_fresh) on_start_fresh(t);
        }
    }

    // Pads as columns, programs as rows, so a difference is always one cell above the other.
    const float x0 = col_.rail, lw = px(size::pad_label_w), end = r.Max.x - pad;
    const float cw = ImFloor((end - x0 - lw) / 8), y0 = r.Min.y + px(size::pads_top), y1 = r.Min.y + px(size::pads_name), y2 = r.Min.y + px(size::pads_serato), y3 = r.Min.y + px(size::pads_rekordbox);
    text(d, fonts.regular, type::body, x0, y2, color::muted, "Serato");
    text(d, fonts.regular, type::body, x0, y3, color::muted, "rekordbox");
    for (int p = 0; p < 8; p++) {
        const auto &a = t.serato[size_t(p)], &b = t.rekordbox[size_t(p)];
        const float x = x0 + lw + cw * p, bs = px(size::pad_badge), room = cw - px(size::half);
        const Cue* c = a ? &*a : b ? &*b : nullptr;
        ImVec2 m(x, ImFloor(y0 - bs / 2));
        const char letter[2] = {char('A' + p), 0};
        d->AddRectFilled(m, m + ImVec2(bs, bs), c ? c->color : color::rail_off, px(radius::small) * 0.75f);
        text(d, fonts.semibold, type::eyebrow, m.x + (bs - width(fonts.semibold, type::eyebrow, letter)) / 2, y0, c ? ink_on(c->color) : color::dim, letter);
        if (!c) { text(d, fonts.regular, type::body, x, y2, color::line_hover, "\xE2\x80\x93"); text(d, fonts.regular, type::body, x, y3, color::line_hover, "\xE2\x80\x93"); continue; }
        text(d, fonts.medium, type::body, x, y1, c->name.empty() ? color::muted : color::text, c->name.empty() ? "No name" : c->name, room);
        const bool up = t.to_serato >> p & 1, down = t.to_rekordbox >> p & 1, clash = t.conflict >> p & 1, equal = same(a, b);
        auto cell = [&](const std::optional<Cue>& v, float y, bool target) {
            const ImU32 ink = clash ? color::accent : equal && !target ? color::soft : target ? color::muted : color::text;
            const std::optional<Cue>& shown = v || clash || !target ? v : up ? b : a; // what the pad is going to be
            if (shown) digits(d, clash ? fonts.medium : fonts.regular, type::body, x, y, ink, clock(shown->at, true));
            else text(d, fonts.regular, type::body, x, y, clash ? color::accent : color::dim, "\xE2\x80\x93");
        };
        cell(a, y2, up);
        cell(b, y3, down);
    }

    const std::string &s = t.comment, &k = t.rekordbox_comment;
    if (s.empty() && k.empty()) return;
    const float cy = r.Min.y + px(size::pads_comment), cx = x0 + lw, room = end - cx;
    text(d, fonts.regular, type::body, x0, cy, color::muted, "Comment");
    // What rekordbox shows after the next sync, and why that is not always Serato's.
    const std::string& now = t.copy_comment || k.empty() ? s : k;
    const std::string why = t.copy_comment ? "goes to rekordbox" : s == k ? "" : t.state == State::missing ? "" : k.empty() ? "only in Serato" : s.empty() ? "only in rekordbox" : "your own in rekordbox. Serato has: " + s;
    const float gap = px(size::gap), side = why.empty() ? 0 : ImMin(width(fonts.regular, type::body, why) + gap, room / 2);
    const float e = cx + ImMin(width(fonts.regular, type::body, now), room - side);
    text(d, fonts.regular, type::body, cx, cy, t.copy_comment ? color::text : color::soft, now, room - side);
    if (side > 0) text(d, fonts.regular, type::body, ImFloor(e + gap), cy, color::muted, why, end - e - gap);
    // What is cut off is shown in full when pointed at.
    auto full = [&](float from, float to, const std::string& v) {
        if (width(fonts.regular, type::body, v) > to - from + 1 && ImRect(from, cy - px(size::line) / 2, to, cy + px(size::line) / 2).Contains(ImGui::GetIO().MousePos)) tooltip({ImFloor((from + to) / 2), cy - px(size::gap)}, v);
    };
    full(cx, e, now);
    if (side > 0) full(ImFloor(e + gap), end, why);
}

} // namespace app
