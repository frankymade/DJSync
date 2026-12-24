// The small window above the tray icon, and what the app does while its own window is hidden.
#include "app/app.hpp"
#include <algorithm>
#include <cmath>

namespace app {
using namespace ui;

bool App::syncing() const { return std::any_of(folders.begin(), folders.end(), [](auto& f) { return f->phase == Phase::syncing; }); }
bool App::needs_user() const {
    return !fatal.empty() || !unseen_.text.empty() || std::any_of(folders.begin(), folders.end(), [](auto& f) { return !f->held.empty(); });
}
std::string App::tray_text() const {
    if (!fatal.empty()) return "DJSync cannot start";
    if (syncing()) return "DJSync is syncing";
    if (needs_user()) return "DJSync needs your attention";
    Work waiting;
    for (auto& f : folders) if (f->lib.queued) { waiting.cues += f->lib.waiting.cues; waiting.comments += f->lib.waiting.comments; }
    return waiting.all() ? "DJSync: " + named(waiting) + (waiting.all() == 1 ? " is" : " are") + " waiting for rekordbox to close" : "DJSync";
}
void App::sync_libraries() { for (auto& f : folders) if (f->phase != Phase::syncing) backend->sync(f->lib.id, false, "", true); }

void App::show(Page p, int64_t folder) {
    if (folder) open(folder, false); else go(p, false);
    shell.show = true;
}
void App::closing() {
    if (!fatal.empty() || !settings.keep_in_tray) { shell.quit = true; return; }
    if (settings.knows_tray) { shell.hide = true; return; }
    auto known = [this] { settings.knows_tray = true; backend->settings_changed(); };
    Dialog d{"DJSync stays next to the clock", "Closing the window does not end DJSync. Click its icon next to the clock to sync, or to open this window again. You can change this in Settings.", "Keep it there", "Exit instead", {},
             [known] { known(); shell.hide = true; }, [this, known] { settings.keep_in_tray = false; known(); shell.quit = true; }};
    d.prefer_yes = true;
    d.folder = -1;
    if (asking_ && dialog_.folder != d.folder) { questions_.push_front(std::move(dialog_)); asking_ = false; } // that one can wait
    ask(std::move(d));
}
void App::ask_held(LibraryView& f) {
    const int64_t id = f.lib.id;
    Dialog d{"This sync removes cues from " + f.held, "Cues that you deleted in one program are deleted in the other too. In \xE2\x80\x9C" + f.lib.name + "\xE2\x80\x9D that is more than usual, so nothing has been written yet. A backup is made first.",
             "Remove cues", "Do not sync", {}, [this, id] { backend->sync(id, true, ""); }, {}};
    for (auto& t : f.lib.tracks) {
        bool loses = false;
        for (size_t p = 0; p < 8; p++) loses |= ((t.to_serato >> p & 1) && !t.rekordbox[p]) || ((t.to_rekordbox >> p & 1) && !t.serato[p]);
        if (loses) d.items.push_back(t.title);
    }
    d.folder = id;
    ask(std::move(d));
}

// Follows every sync, whoever started it, from the first folder to the last.
void App::update(bool visible) {
    visible_ = visible;
    if (backend) backend->pump();
    reduced_motion = settings.motion == Motion::reduced || (settings.motion == Motion::windows && windows_reduces_motion);
    for (auto& f : folders) { f->primary = settings.primary; f->tick(visible && page_ == Page::library && f->lib.id == open_); }

    for (auto& f : folders) if (f->phase == Phase::syncing && std::find(batch_.begin(), batch_.end(), f->lib.id) == batch_.end()) {
        if (batch_.empty()) { last_sync_ = {}; unseen_ = {}; }
        batch_.push_back(f->lib.id);
        f->outcome.reset();
    }
    if (visible && page_ == Page::conflicts) new_conflicts_ = 0;
    if (visible && !unseen_.text.empty()) { auto m = std::exchange(unseen_, {}); toast(m.text, m.action, std::move(m.run)); }
    if (fresh.step == Update::ready && !syncing() && !restoring) { fresh.step = Update::swapping; backend->finish_update(); }
    if (batch_.empty()) return;
    float sum = 0;
    bool busy = false;
    for (int64_t id : batch_) {
        auto* f = find(id);
        const bool running = f && f->phase == Phase::syncing;
        busy |= running;
        sum += running ? f->part : 1;
    }
    batch_part_ = sum / float(batch_.size());
    if (busy) return;
    for (int64_t id : batch_) if (auto* f = find(id); f && f->outcome) {
        last_sync_.work.cues += f->outcome->work.cues;
        last_sync_.work.comments += f->outcome->work.comments;
        last_sync_.stopped |= f->outcome->stopped;
        new_conflicts_ += f->outcome->conflicts;
    }
    batch_.clear();
}

std::vector<App::Point> App::points() const {
    auto* self = const_cast<App*>(this);
    std::vector<Point> v;
    if (!fatal.empty()) { v.push_back({icon::warning, true, "DJSync cannot start", fatal}); return v; }
    std::string synced;
    const Work work = waiting_work();
    Work waiting;
    int away = 0, open = 0;
    const LibraryView *busy = nullptr, *gone = nullptr;
    for (auto& f : folders) {
        synced = ImMax(synced, f->lib.synced);
        if (f->phase == Phase::syncing && (!busy || f->total)) busy = f.get();
        if (f->phase == Phase::unavailable) { away++; gone = f.get(); }
        if (f->phase == Phase::ready || f->phase == Phase::done) open += f->counts().conflicts;
        if (f->lib.queued) { waiting.cues += f->lib.waiting.cues; waiting.comments += f->lib.waiting.comments; }
    }
    const std::string last = synced.empty() ? "Not synced yet" : "Synced " + moment(synced);
    if (!started) v.push_back({icon::clock, false, "Starting", "Reading your libraries"});
    else if (folders.empty()) v.push_back({icon::folder, false, "No libraries yet", "Open DJSync to add your music folder."});
    else if (busy) v.push_back({icon::sync, false, "Syncing " + busy->lib.name, busy->stage.empty() ? "Starting" : busy->total ? busy->stage + "   " + number(busy->done) + " of " + number(busy->total) : busy->stage});
    else if (last_sync_.stopped) v.push_back({icon::sync, false, "Stopped", last_sync_.work.all() ? named(last_sync_.work) + (last_sync_.work.all() == 1 ? " was" : " were") + " synced." : "Nothing was changed."});
    else if (work.all()) v.push_back({icon::sync, false, named(work) + " to sync", last});
    else if (last_sync_.work.all()) v.push_back({icon::check, false, named(last_sync_.work) + " synced", last});
    else if (away == int(folders.size())) v.push_back({icon::unlinked, false, "Nothing to sync right now", last});
    else v.push_back({icon::check, false, waiting.all() ? "Synced as far as possible" : "Everything is in sync", last});

    for (auto& f : folders) if (!f->held.empty()) v.push_back({icon::warning, true, "Cues would be removed", "From " + f->held + " in " + f->lib.name + ". Nothing was changed yet.", "Review", [self, id = f->lib.id] { self->show(Page::library, id); if (auto* x = self->find(id)) self->ask_held(*x); }});
    if (!busy) for (auto& f : folders) if (f->lib.notice_warns && !f->lib.notice.empty() && f->phase != Phase::unavailable) { v.push_back({icon::warning, true, "rekordbox is not synced", f->lib.notice, "Show", [self, id = f->lib.id] { self->show(Page::library, id); }}); break; }
    if (!unseen_.text.empty()) v.push_back({icon::warning, true, unseen_.text, "", unseen_.action, [self] { auto run = self->unseen_.run; shell.show = true; if (run) run(); }});
    if (waiting.all()) v.push_back({icon::clock, true, named(waiting) + (waiting.all() == 1 ? " waits" : " wait") + " for rekordbox", "Close rekordbox and DJSync adds " + std::string(waiting.all() == 1 ? "it." : "them.")});
    if (open && !busy) v.push_back({icon::warning, true, plural(open, "conflict", "conflicts"), std::string(settings.primary == Program::serato ? "Serato" : "rekordbox") + " wins unless you choose.", "Review", [self] { self->show(Page::conflicts); }});
    else if (new_conflicts_) v.push_back({icon::warning, true, plural(new_conflicts_, "conflict", "conflicts"), std::string(settings.primary == Program::serato ? "Serato" : "rekordbox") + (new_conflicts_ == 1 ? "\xE2\x80\x99s cue was used." : "\xE2\x80\x99s cues were used."), "Review", [self] { self->show(Page::conflicts); }});
    if (away && !busy) v.push_back({icon::unlinked, false, away == 1 ? gone->lib.name + " is not available" : number(away) + " folders are not available", "Is the drive connected?"});
    if (fresh.step == Update::offered) v.push_back({icon::down, false, "DJSync " + fresh.version + " is available", "", "Update", [self] { shell.show = true; self->start_update(); }});
    if (v.size() > size_t(size::flyout_most)) v.resize(size_t(size::flyout_most));
    return v;
}

ImVec2 App::popup_size(Popup p) const {
    const float edge = px(size::flyout_shadow) * 2;
    return p == Popup::menu ? menu_size(4) + ImVec2(edge, edge) : ImVec2(px(size::flyout_w) + edge, px(size::flyout_h) + edge);
}
void App::popup_opened(Popup p, bool keyboard) {
    popup_focus_ = keyboard;
    if (p == Popup::flyout) backend->look_again();
}

void App::popup(Popup p, ImRect r, bool from_top) {
    ImGui::SetNextWindowPos(r.Min);
    ImGui::SetNextWindowSize(r.GetSize());
    ImGui::Begin("##popup", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    r.Expand(-px(size::flyout_shadow));
    if (popup_focus_) { ImGui::SetKeyboardFocusHere(); ImGui::SetNavCursorVisible(true); popup_focus_ = false; }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) close_popup();
    if (p == Popup::flyout) flyout(r, from_top);
    else {
        const bool busy = syncing(), can = started && fatal.empty();
        const MenuItem items[] = {{busy ? "Stop syncing" : "Sync libraries", busy ? icon::close : icon::sync, can && !folders.empty()}, {"Open DJSync", icon::maximize}, {"Start with Windows", starts_with_windows ? icon::check : nullptr}, {"Exit", nullptr}};
        const int i = menu_plate(r.Min, items, IM_ARRAYSIZE(items));
        if (i == 0) { if (busy) { for (auto& f : folders) if (f->phase == Phase::syncing) backend->stop(f->lib.id); } else sync_libraries(); }
        if (i == 1) shell.show = true;
        if (i == 2) backend->start_with_windows(!starts_with_windows);
        if (i == 3) shell.quit = true;
        if (i >= 0) close_popup();
    }
    ImGui::End();
}

void App::flyout(ImRect area, bool from_top) {
    ImDrawList* d = ImGui::GetWindowDrawList();
    const std::vector<Point> all = points();
    const float pad = px(size::pad), line = px(size::line), c = px(size::control), w = area.GetWidth(), mark = px(size::status_icon + size::half);
    const bool busy = syncing();
    auto room = [&](const Point& p) { return w - pad * 2 - mark - (p.action ? ImCeil(width(fonts.medium, type::body, p.action)) + px(size::control_pad) * 2 + px(size::step) : 0); };
    auto lines = [&](const Point& p) { return (p.title.empty() ? 0 : paragraph_height(fonts.medium, type::body, p.title, room(p))) + (p.text.empty() ? 0 : paragraph_height(fonts.regular, type::body, p.text, room(p))); };
    auto height = [&](const Point& p) { return ImMax(lines(p), p.action ? c : 0) + pad * 2; };
    const float above = px(size::gap); // from the last row to the buttons
    float full = above + c + pad;
    for (auto& p : all) full += height(p);
    // It grows and shrinks at its free end; the buttons stay where the mouse is.
    const float h = ImFloor(anim::spring(ImGui::GetID("height"), ImMin(full, area.GetHeight()), time::segment));
    const ImRect r = from_top ? ImRect(area.Min, {area.Max.x, area.Min.y + h}) : ImRect({area.Min.x, area.Max.y - h}, area.Max);
    shadow(d, r, radius::panel, 1);
    d->AddRectFilled(r.Min, r.Max, color::surface, px(radius::panel));
    d->AddRect(r.Min, r.Max, color::line_hover, px(radius::panel), line_px(size::hairline));
    ImGui::PushClipRect(r.Min, r.Max, true);
    float y = from_top ? r.Min.y : r.Max.y - full;
    for (size_t i = 0; i < all.size(); i++) {
        const Point& p = all[i];
        const float ph = height(p), cy = ImFloor(y + ph / 2), top = ImFloor(cy - lines(p) / 2);
        ImGui::PushID(int(i));
        if (i) divider(r.Min.x + pad, r.Max.x - pad, y);
        icon_at(d, p.glyph, r.Min.x + pad + px(size::icon) / 2, top + line / 2, p.warns ? color::accent : i ? color::muted : color::text);
        const float next = paragraph(d, fonts.medium, type::body, r.Min.x + pad + mark, top, color::text, p.title, room(p));
        if (!p.text.empty()) paragraph(d, fonts.regular, type::body, r.Min.x + pad + mark, next, color::muted, p.text, room(p));
        if (p.action) {
            const float bw = ImCeil(width(fonts.medium, type::body, p.action)) + px(size::control_pad) * 2;
            if (button("act", {r.Max.x - pad - bw, cy - c / 2, r.Max.x - pad, cy - c / 2 + c}, p.action, nullptr, Look::quiet)) { auto run = p.run; close_popup(); if (run) run(); }
        }
        if (!i) progress_line(ImGui::GetID("busy"), r.Min.x + pad, r.Max.x - pad, y + ph - (all.size() == 1 ? ImFloor(above / 2) : line_px(size::rail_h)), busy, busy ? batch_part_ : 1);
        ImGui::PopID();
        y += ph;
    }
    const float by = y + above, half = ImFloor((w - pad * 2 - px(size::gap)) / 2);
    if (button("open", {r.Min.x + pad, by, r.Min.x + pad + half, by + c}, "Open DJSync", nullptr, Look::quiet)) { close_popup(); shell.show = true; }
    const ImRect b(r.Max.x - pad - half, by, r.Max.x - pad, by + c);
    if (busy) { if (button("sync", b, "Stop", nullptr, Look::quiet)) for (auto& f : folders) if (f->phase == Phase::syncing) backend->stop(f->lib.id); }
    else if (button("sync", b, "Sync libraries", icon::sync, Look::primary, started && fatal.empty() && !folders.empty())) sync_libraries();
    ImGui::PopClipRect();
    if (ImGui::IsMouseClicked(0) && !r.Contains(ImGui::GetMousePos())) close_popup(); // its shadow is not part of it
}

} // namespace app
