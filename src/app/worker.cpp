#include "app/worker.hpp"
#include "core/locate.hpp"
#include "core/rbxml.hpp"
#include "ui/fonts.hpp"
#include <Windows.h>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <fstream>

namespace app {
using namespace djsync;
namespace fs = std::filesystem;

constexpr auto kLookAgain = std::chrono::hours(24);
constexpr int kQuiet = 4000; // ms without a change before an automatic sync

namespace {
fs::path wide(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string folder_name(const fs::path& p) { std::string s = utf8(p.filename()); return s.empty() ? utf8(p) : s; }

// Serato's own blue is almost black. Dark colors are lightened for the screen, never in the files.
ImU32 on_screen(uint32_t rgb) {
    const ImU32 c = IM_COL32(rgb >> 16 & 255, rgb >> 8 & 255, rgb & 255, 255);
    auto part = [](ImU32 v) { return std::pow(float(v & 255) / 255, 2.2f); };
    auto light = [&](ImU32 x) { return 0.2126f * part(x) + 0.7152f * part(x >> 8) + 0.0722f * part(x >> 16); };
    ImU32 out = c;
    for (float t = 0.05f; light(out) < ui::color::cue_min && t < 1; t += 0.05f) out = ui::mix(c, ui::color::text, t);
    return out;
}
std::optional<Cue> show(const MaybeCue& c, int offset) {
    if (!c) return {};
    return Cue{ImMax(0.0f, float(c->ms - offset) / 1000), on_screen(c->rgb), c->name};
}
Track show(const TrackView& v) {
    Track t;
    t.title = v.title;
    t.artist = v.artist;
    t.length = float(v.seconds);
    for (size_t p = 0; p < 8; p++) { t.serato[p] = show(v.serato[p], 0); t.rekordbox[p] = show(v.rekordbox[p], v.offset); }
    // Without a length the last cue sets the scale.
    if (t.length <= 0) t.guessed = true;
    if (t.guessed) for (auto* side : {&t.serato, &t.rekordbox}) for (auto& c : *side) if (c) t.length = ImMax(t.length, c->at * 1.05f);
    t.to_serato = v.to_serato;
    t.to_rekordbox = v.to_rekordbox;
    t.conflict = v.conflict;
    t.comment = v.comment;
    t.rekordbox_comment = v.rekordbox_comment;
    t.copy_comment = v.copy_comment;
    t.file = utf8(v.file);
    t.can_start_fresh = v.can_start_fresh;
    t.note = explain(v.problem);
    t.state = !v.problem.empty() ? State::blocked : !v.in_rekordbox ? State::missing : v.conflict ? State::conflict : v.waiting && !v.to_serato ? State::waiting : v.to_serato || v.to_rekordbox || v.copy_comment ? State::pending : State::synced;
    return t;
}
ConflictRow row(const TrackView& v, int slot, Program winner) {
    ConflictRow r;
    r.title = v.title;
    r.artist = v.artist;
    r.file = utf8(v.file);
    r.slot = slot;
    r.serato = show(v.serato[size_t(slot)], 0);
    r.rekordbox = show(v.rekordbox[size_t(slot)], v.offset);
    r.winner = winner;
    return r;
}
}

Worker::Worker(App& app, fs::path data, fs::path rekordbox, fs::path serato, std::string releases, bool counts) : app_(app), data_(std::move(data)), given_(std::move(rekordbox)), given_serato_(std::move(serato)), releases_(std::move(releases)), may_count_(counts) {
    app_.backend = this;
    load();
    start_with_ = !given_.empty() ? given_ : wide(chosen_);
    serato_library_ = !given_serato_.empty() ? given_serato_ : wide(chosen_serato_);
    primary_ = app_.settings.primary;
    auto_ = app_.settings.auto_sync;
    looks_ = app_.settings.look_for_updates;
    counts_ = app_.settings.count_copy;
    app_.version = version_of(own_exe());
    app_.starts_with_windows = starts_with_windows();
    app_.on_desktop = on_desktop();
    app_.offer_desktop = !app_.on_desktop;
    leave_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    add({Kind::quick, 0, nullptr, [this](const Job&) { start(); }});
    stop_update_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = std::thread([this] { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); loop(); });
    updates_ = std::thread([this] { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); update_loop(); });
}
Worker::~Worker() { shut_down(); CloseHandle(leave_); CloseHandle(stop_update_); }
void Worker::shut_down() {
    if (!thread_.joinable()) return;
    {
        std::lock_guard g(lock_);
        quit_ = true;
        jobs_.clear();
        if (now_.cancel) *now_.cancel = true; // what is being written is finished first
    }
    { std::lock_guard g(update_lock_); update_quit_ = true; SetEvent(stop_update_); }
    SetEvent(leave_);
    more_.notify_all();
    update_more_.notify_all();
    thread_.join();
    updates_.join();
    for (Watch* w : {&rekordbox_, &serato_}) if (w->thread.joinable()) w->thread.join();
    std::error_code e;
    if (fs::exists(data_, e)) std::ofstream(data_ / "settings.txt", std::ios::binary) << saved();
}

void Worker::add(Job j) {
    if (!j.cancel) j.cancel = std::make_shared<std::atomic<bool>>(false);
    {
        std::lock_guard g(lock_);
        // What the user asked for goes before a look in the background, and makes that look out of date.
        if (j.kind == Kind::check) {
            for (auto& q : jobs_) if (q.kind == Kind::check && q.folder == j.folder) return;
        } else if (now_.kind == Kind::check && now_.cancel) {
            *now_.cancel = true;
            const int64_t f = now_.folder;
            if (j.kind != Kind::sync || j.folder != f) jobs_.push_front({Kind::check, f, std::make_shared<std::atomic<bool>>(false), now_.run});
        }
        auto at = j.kind == Kind::check ? jobs_.end() : std::find_if(jobs_.begin(), jobs_.end(), [](auto& q) { return q.kind == Kind::check; });
        jobs_.insert(at, std::move(j));
    }
    more_.notify_one();
}
void Worker::loop() {
    for (;;) {
        Job j;
        {
            std::unique_lock g(lock_);
            now_ = {};
            more_.wait(g, [&] { return quit_ || !jobs_.empty(); });
            if (quit_) break;
            j = now_ = std::move(jobs_.front());
            jobs_.pop_front();
        }
        try { j.run(j); } catch (const std::exception& e) {
            tell([this, s = sentence(e.what())] { app_.restoring = false; app_.toast(s); });
        }
    }
    watcher_.reset();
    engine_.reset();
}
void Worker::tell(std::function<void()> f) {
    { std::lock_guard g(lock_); out_.push_back(std::move(f)); }
    ui::wake_up();
}
void Worker::pump() {
    std::vector<std::function<void()>> v;
    Progress p;
    bool fresh;
    { std::lock_guard g(lock_); v.swap(out_); p = progress_; fresh = std::exchange(progress_new_, false); }
    if (fresh) {
        if (p.kind == Kind::preview) { app_.setup.stage = p.stage; app_.setup.done = int(p.done); app_.setup.total = int(p.total); app_.setup.part = p.part; }
        else if (auto* f = app_.find(p.folder); f && (f->phase == Phase::loading || f->phase == Phase::syncing)) { f->stage = p.stage; f->done = int(p.done); f->total = int(p.total); f->part = p.part; }
    }
    for (auto& f : v) f();
    // Coming back from a DJ program: look for what changed there.
    if (std::exchange(ui::shell.focused_now, false)) look_again();
}
void Worker::look_again() {
    app_.starts_with_windows = starts_with_windows(); // Task Manager can change it too
    app_.on_desktop = on_desktop();                    // and anyone can delete a shortcut
    if (app_.started && GetTickCount64() - checked_ > 2000) for (auto& f : app_.folders) if (f->phase == Phase::ready || f->phase == Phase::done) check(f->lib.id);
    if (app_.started && app_.folders.empty() && GetTickCount64() - checked_ > 2000) { checked_ = GetTickCount64(); find_music(); } // the user may have opened rekordbox for the first time
}
void Worker::start_with_windows(bool on) {
    try { set_start_with_windows(on); } catch (const std::exception& e) { app_.toast(sentence(e.what())); }
    app_.starts_with_windows = starts_with_windows();
}
void Worker::desktop_shortcut(bool on) {
    add({Kind::quick, 0, nullptr, [this, on](const Job&) {
        if (on ? on_desktop() : !made_shortcut_) return;
        if (on) add_to_desktop(); else remove_from_desktop();
        made_shortcut_ = on;
        tell([this] { app_.on_desktop = on_desktop(); });
    }});
}

// Automatic syncing. A change leads to a check, and only a check that finds something to write leads to a sync.
void Worker::watch_folders() {
    if (!auto_) { watcher_.reset(); return; }
    std::vector<Watcher::Place> v;
    for (auto& f : engine_->folders()) if (f.there) v.push_back({f.id, f.folder});
    if (!engine_->rekordbox_db().empty()) v.push_back({0, engine_->rekordbox_db().parent_path(), false});
    if (!watcher_) watcher_ = std::make_unique<Watcher>([this](int64_t id) { tell([this, id] { changed(id); }); }, kQuiet);
    watcher_->set(std::move(v));
}
void Worker::changed(int64_t folder) {
    for (auto& f : app_.folders) if (!folder || f->lib.id == folder) { due_.insert(f->lib.id); check(f->lib.id); }
}
void Worker::auto_sync(int64_t folder) {
    auto* v = app_.find(folder);
    if (!due_.erase(folder) || !v || !app_.settings.auto_sync || v->phase == Phase::unavailable) return;
    std::string todo;
    auto cues = [&](const Pads& p) { for (auto& c : p) todo += c ? std::to_string(c->at) + " " + std::to_string(c->color) + c->name + "|" : "|"; };
    for (auto& t : v->lib.tracks) {
        if (t.state == State::missing || t.state == State::blocked || !(t.to_serato || ((t.to_rekordbox || t.copy_comment) && !(v->lib.queued && t.state == State::waiting)))) continue;
        todo += t.file + " " + std::to_string(t.to_serato) + " " + std::to_string(t.to_rekordbox) + " " + (t.copy_comment ? t.comment : "") + "|";
        cues(t.serato);
        cues(t.rekordbox);
    }
    // What could not be written last time will not work now either. Trying it over and over would never end.
    if (todo.empty() || tried_[folder] == todo) return;
    tried_[folder] = std::move(todo);
    sync(folder, false, "", true);
}
void Worker::drives_changed() {
    add({Kind::quick, 0, nullptr, [this](const Job&) {
        if (!engine_) return;
        for (auto& f : engine_->folders()) tell([this, id = f.id, there = f.there || !f.moved_to.empty()] {
            auto* v = app_.find(id);
            if (!v || v->phase == Phase::syncing || there == (v->phase != Phase::unavailable)) return;
            due_.insert(id); // what changed while it was away
            check(id);
        });
        watch_folders();
    }});
}

SyncOptions Worker::options(const Job& j) {
    SyncOptions o;
    o.primary = primary_ == Program::serato ? Side::serato : Side::rekordbox;
    o.cancel = j.cancel.get();
    o.progress = [this, kind = j.kind, folder = j.folder, last = std::chrono::steady_clock::time_point{}](const SyncProgress& p) mutable {
        { std::lock_guard g(lock_); progress_ = {kind, folder, p.stage, p.done, p.total, p.part}; progress_new_ = true; }
        const auto now = std::chrono::steady_clock::now();
        if (now - last > std::chrono::milliseconds(8) || p.done == p.total) { last = now; ui::wake_up(); }
    };
    return o;
}

void Worker::show_programs() {
    std::error_code e;
    wchar_t files[MAX_PATH] = L"", local[MAX_PATH] = L"";
    GetEnvironmentVariableW(L"ProgramFiles", files, MAX_PATH);
    GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    const bool serato = fs::exists(fs::path(files) / "Serato" / "Serato DJ Pro" / "Serato DJ Pro.exe", e) || fs::exists(fs::path(local) / "Serato" / "Library", e) || process_running(serato_exe);
    auto there = [&](const fs::path& p) { return !p.empty() && fs::exists(p, e) ? utf8(p) : std::string(); };
    if (!own_rekordbox_ && there(engine_->rekordbox_db()).empty()) engine_->set_rekordbox(RekordboxProvider::find_database());
    if (given_serato_.empty() && there(serato_library_).empty()) serato_library_ = find_serato_library();
    tell([this, serato, s = there(serato_library_), rb = there(engine_->rekordbox_db())] {
        auto& p = app_.programs;
        p.serato_installed = serato;
        if (p.serato.file != s) p.serato = {s};
        if (p.rekordbox.file != rb) p.rekordbox = {rb};
        p.serato.chosen = !chosen_serato_.empty() && chosen_serato_ == s;
        p.rekordbox.chosen = !chosen_.empty();
    });
}
void Worker::look_for_music() {
    show_programs();
    std::vector<std::string> tracks[2];
    for (const Program p : {Program::serato, Program::rekordbox}) {
        const bool s = p == Program::serato;
        const fs::path file = s ? serato_library_ : engine_->rekordbox_db();
        std::error_code e;
        if (file.empty() || !fs::exists(file, e)) continue;
        ProgramLibrary l{utf8(file)};
        try {
            RekordboxProvider r(file, data_ / "scratch");
            tracks[int(p)] = s ? serato_track_paths(file, data_ / "scratch") : r.track_paths();
            l.tracks = int(tracks[int(p)].size());
            if (!s) l.limit = r.read_only();
        } catch (const std::exception& x) { l.problem = s ? std::string("it could not be read, but you can go on without it: ") + x.what() : std::string("it could not be read: ") + x.what(); }
        tell([this, p, l] { auto& now = p == Program::serato ? app_.programs.serato : app_.programs.rekordbox; const bool chosen = now.chosen; if (now.file == l.file) { now = l; now.chosen = chosen; } });
    }
    std::vector<MusicFolder> v;
    for (auto& h : suggest_folders(tracks[0], tracks[1], size_t(ui::size::hints) * 2)) {
        try { engine_->check_new_folder(h.folder); } catch (const std::exception&) { continue; } // added already
        if (v.size() < size_t(ui::size::hints)) v.push_back({folder_name(h.folder), utf8(h.folder), h.serato, h.rekordbox});
    }
    tell([this, v] { app_.music = v; app_.music_known = true; });
}
void Worker::find_music() {
    if (!app_.started) return;
    { std::lock_guard g(lock_); std::erase_if(jobs_, [](auto& j) { return j.kind == Kind::look; }); }
    add({Kind::look, 0, nullptr, [this](const Job&) { if (engine_) look_for_music(); }});
}
void Worker::start() {
    try {
        own_rekordbox_ = !start_with_.empty();
        engine_ = std::make_unique<Engine>(data_, own_rekordbox_ ? start_with_ : RekordboxProvider::find_database());
    } catch (const std::exception& e) {
        tell([this, s = sentence(e.what())] { app_.started = true; app_.fatal = s; });
        return;
    }
    show_programs();
    std::vector<int64_t> ids;
    for (auto& f : engine_->folders()) {
        ids.push_back(f.id);
        tell([this, id = f.id, name = folder_name(f.folder), path = utf8(f.folder), at = f.synced] {
            auto& v = app_.add_view(id);
            v.lib.name = name; v.lib.folder = path; v.lib.synced = at;
        });
    }
    show_lists();
    watch_folders();
    std::string repairs;
    for (auto& r : engine_->repairs()) repairs += (repairs.empty() ? "" : "\n") + sentence(r);
    tell([this, ids, repairs] {
        app_.started = true;
        app_.note = repairs;
        for (int64_t id : ids) { due_.insert(id); check(id); } // also what changed while DJSync was closed
        if (ids.empty()) find_music();
        if (is_newer(app_.version, was_) && app_.shown()) app_.toast("DJSync was updated to " + app_.version + ".");
        if (was_ != app_.version) { was_ = app_.version; settings_changed(); } // said once
    });
}

void Worker::give(Task t) {
    { std::lock_guard g(update_lock_); task_ = t; task_version_ = app_.fresh.version; }
    update_more_.notify_one();
}
void Worker::look_for_update() { app_.fresh = {Update::looking}; give(Task::look); }
void Worker::fetch_update() { give(Task::fetch); }
void Worker::finish_update() { give(Task::swap); }
void Worker::stop_update() {
    std::lock_guard g(update_lock_);
    if (task_ == Task::fetch) task_ = Task::none; else SetEvent(stop_update_);
}
void Worker::open_release(const std::string& version) { ui::shell.later.push_back([page = releases_ + "/tag/v" + version] { ui::open_page(page); }); }

void Worker::update_loop() {
    // After an update the old exe is still there, and can be deleted once it has ended.
    for (int i = 0; i < 100 && !clean_up_update(own_exe()); i++) if (WaitForSingleObject(leave_, 200) == WAIT_OBJECT_0) return;
    if (looks_) update_now(Task::look, "", false);
    count();
    for (;;) {
        Task t = Task::none;
        std::string version;
        {
            std::unique_lock g(update_lock_);
            const bool asked = update_more_.wait_for(g, kLookAgain, [&] { return update_quit_ || task_ != Task::none; });
            if (update_quit_) return;
            if (asked) { t = std::exchange(task_, Task::none); version = task_version_; }
            ResetEvent(stop_update_);
        }
        if (t != Task::none) update_now(t, version, true); else if (looks_) update_now(Task::look, "", false);
        if (t == Task::none) count();
    }
}
void Worker::count() {
    if (!may_count_ || !counts_) return;
    const auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now()).time_since_epoch().count();
    try { count_copy(releases_, app_.version, data_ / "counted.txt", today, stop_update_); } catch (const std::exception&) {} // no connection: the next time will do
}
void Worker::update_now(Task t, const std::string& version, bool asked) {
    try {
        if (t == Task::look) {
            const std::string v = newest_version(releases_, stop_update_);
            tell([this, v, asked] {
                if (is_newer(v, app_.version)) app_.offer_update(v);
                else if (asked) app_.fresh = {Update::newest};
            });
        } else if (t == Task::fetch) {
            auto last = std::chrono::steady_clock::time_point{};
            djsync::fetch_update(releases_, version, own_exe(), stop_update_, [&](uint64_t done, uint64_t total) {
                const auto now = std::chrono::steady_clock::now();
                if (now - last < std::chrono::milliseconds(30) && done != total) return;
                last = now;
                tell([this, done, total] { app_.fresh.done = done; app_.fresh.total = total; });
            });
            tell([this] { if (app_.fresh.step == Update::fetching) app_.fresh.step = Update::ready; });
        } else {
            swap_in_update(own_exe());
            tell([this] { restart = app_.shown() ? Restart::window : Restart::tray; ui::shell.quit = true; });
        }
    } catch (const Cancelled&) {
    } catch (const std::exception& e) {
        if (!asked) return; // nobody is waiting for the answer, and the next look comes by itself
        const auto* u = dynamic_cast<const UpdateError*>(&e);
        tell([this, s = std::string(e.what()), by_hand = u && u->by_hand] {
            if (app_.fresh.step == Update::offered) return; // it was cancelled meanwhile
            app_.fresh.step = Update::failed;
            app_.fresh.problem = s;
            app_.fresh.by_hand = by_hand;
        });
    }
}

std::optional<SyncedFolder> Worker::folder_now(int64_t id) {
    for (auto& f : engine_->folders()) {
        if (f.id != id) continue;
        if (f.there || f.moved_to.empty()) return f;
        // The same drive, under another letter.
        engine_->move_folder(id, f.moved_to);
        tell([this, name = folder_name(f.folder), to = utf8(f.moved_to.root_name())] { app_.toast(name + " is on drive " + to + " now."); });
        f.folder = f.moved_to;
        f.there = true;
        watch_folders();
        return f;
    }
    return {};
}
static const std::string kRekordboxOpen = "rekordbox is open. You can sync now. DJSync adds the changes to rekordbox when you close it.";
static const std::string kSeratoOpen = "Serato is open. Load tracks that are on a deck again to see their new cues.";
Library Worker::library(const SyncedFolder& f, const SyncReport& r, bool after_sync) {
    Library l;
    l.id = f.id;
    l.name = folder_name(f.folder);
    l.folder = utf8(f.folder);
    l.synced = f.synced;
    l.queued = queued_.count(f.id) > 0;
    for (auto& v : r.views) l.tracks.push_back(show(v));
    Work waiting;
    for (auto& t : l.tracks) if (t.state == State::waiting) { waiting.cues += std::popcount(t.to_rekordbox); waiting.comments += t.copy_comment; }
    if (!r.rekordbox_problem.empty()) { l.notice = "rekordbox cannot be synced: " + sentence(r.rekordbox_problem); l.notice_warns = true; }
    else if (waiting.all() && l.queued) l.notice = named(waiting) + (waiting.all() == 1 ? " is" : " are") + " waiting for rekordbox to close. DJSync adds them as soon as it does.";
    else if (waiting.all()) l.notice = kRekordboxOpen;
    else if (after_sync && r.serato_open && r.to_serato) l.notice = kSeratoOpen;
    l.waiting = waiting;
    if (waiting.all()) wait_for_rekordbox();
    return l;
}
void Worker::show_lists() {
    std::vector<ConflictRow> c;
    for (auto& [id, v] : open_) c.insert(c.end(), v.begin(), v.end());
    for (auto& x : engine_->conflicts()) {
        ConflictRow r;
        r.kind = x.pending ? ConflictRow::chosen : ConflictRow::settled;
        r.id = x.id;
        r.title = x.title;
        r.artist = x.artist;
        r.file = utf8(x.file);
        r.when = x.time;
        r.slot = x.slot;
        r.serato = show(x.serato, 0);
        r.rekordbox = show(x.rekordbox, 0);
        r.winner = x.winner == Side::serato ? Program::serato : Program::rekordbox;
        c.push_back(std::move(r));
    }
    std::vector<HistoryRow> h;
    for (auto& x : engine_->history()) h.push_back({utf8(x.snapshot), x.folder.empty() ? "" : folder_name(x.folder), x.time, x.to_serato, x.to_rekordbox, x.conflicts, x.problems, x.was_restore, x.can_restore, x.comments});
    tell([this, c = std::move(c), h = std::move(h)]() mutable { app_.conflicts = std::move(c); app_.history = std::move(h); });
}

void Worker::check(int64_t folder) {
    if (auto* f = app_.find(folder)) { if (f->phase == Phase::unavailable) f->phase = Phase::loading; if (f->phase == Phase::loading) { f->stage.clear(); f->done = f->total = 0; f->part = 0; } }
    checked_ = GetTickCount64();
    add({Kind::check, folder, nullptr, [this, folder](const Job& j) { check_now(j, folder); }});
}
void Worker::check_now(const Job& j, int64_t folder, bool synced) {
    auto f = folder_now(folder);
    if (!f) return;
    SyncReport r;
    try {
        if (!f->there) throw std::runtime_error("");
        SyncOptions o = options(j);
        o.preview = true;
        r = engine_->sync(f->folder, o);
    } catch (const std::exception& e) {
        tell([this, folder, s = sentence(e.what())] { if (auto* v = app_.find(folder)) { v->phase = Phase::unavailable; v->lib.notice = s; } });
        return;
    }
    if (r.cancelled) return;
    Library l = library(*f, r, false);
    auto& open = open_[folder];
    open.clear();
    for (auto& v : r.views) for (int p = 0; p < 8; p++) if (v.conflict >> p & 1) { open.push_back(row(v, p, primary_)); open.back().folder = folder; }
    views_[folder] = std::move(r.views);
    show_lists();
    tell([this, folder, synced, few = r.deletes <= kAskBeforeDeleting, l = std::move(l)]() mutable {
        auto* v = app_.find(folder);
        if (!v || (v->phase == Phase::syncing && !synced)) return;
        if (few) v->held.clear();
        const bool done = synced || v->phase == Phase::done;
        const std::string notice = v->lib.notice;
        const bool same = v->phase == Phase::done && l.notice.empty();
        v->replace(std::move(l));
        if (same) v->lib.notice = notice;
        v->phase = done && !v->counts().work.all() ? Phase::done : Phase::ready;
        auto_sync(folder);
    });
}

void Worker::sync(int64_t folder, bool allow, const std::string& only, bool quiet) {
    auto* f = app_.find(folder);
    if (!f || f->phase == Phase::syncing) return;
    f->phase = Phase::syncing;
    f->held.clear();
    f->stage.clear();
    f->done = f->total = 0;
    f->part = 0;
    add({Kind::sync, folder, nullptr, [this, folder, allow, only, quiet](const Job& j) {
        SyncOptions o = options(j);
        o.allow_deletes = allow;
        if (!only.empty()) o.only = wide(only);
        sync_now(j, folder, o, only.empty(), quiet);
    }});
}
void Worker::sync_now(const Job& j, int64_t folder, SyncOptions o, bool all, bool quiet) {
    auto f = folder_now(folder);
    if (!f) return;
    auto away = [&](const std::string& s) { tell([this, folder, s] { if (auto* v = app_.find(folder)) { v->phase = Phase::unavailable; v->lib.notice = s; } }); };
    if (!f->there) { away(""); return; }
    o.written = [this, folder](const TrackView& t) { tell([this, folder, x = show(t)]() mutable { if (auto* v = app_.find(folder)) v->track_synced(std::move(x)); }); };
    SyncReport r;
    try { r = engine_->sync(f->folder, o); } catch (const std::exception& e) {
        // The folder may be gone, or DJSync's own disk may be full. Say what happened and look again.
        const std::string s = sentence(e.what());
        std::error_code x;
        if (!fs::is_directory(long_path(f->folder), x)) { away(""); return; }
        tell([this, s] { app_.toast(s); });
        check_now(j, folder, true);
        return;
    }
    if (r.ask_deletes) {
        tell([this, folder, quiet, n = r.deletes, l = library(*f, r, false)]() mutable {
            auto* v = app_.find(folder);
            if (!v) return;
            v->replace(std::move(l));
            v->phase = Phase::ready;
            v->held = plural(n, "track", "tracks");
            if (!quiet) app_.ask_held(*v); // otherwise the flyout says so, and the user comes when they have time
        });
        return;
    }
    if (all && !r.cancelled) {
        if (r.waiting_tracks) queued_.insert(folder); else queued_.erase(folder);
        engine_->mark_synced(folder, r.waiting_tracks > 0);
        f = folder_now(folder);
    }
    if (r.waiting_tracks) wait_for_rekordbox();
    const Work wrote{r.to_serato + r.to_rekordbox, r.comments};
    std::string s;
    const char* act = nullptr;
    if (r.cancelled) s = wrote.all() ? "Stopped. " + named(wrote) + (wrote.all() == 1 ? " was" : " were") + " synced." : "Stopped. Nothing was changed.";
    else if (!all && !r.problems.empty()) s = "Tried again. The problem is still there."; // the panel says which
    else if (!r.rekordbox_problem.empty()) s = "rekordbox was not changed: " + sentence(r.rekordbox_problem);
    else if (all) if (int failed = int(std::count_if(r.views.begin(), r.views.end(), [&](auto& v) { return !v.problem.empty() && (v.to_serato || v.to_rekordbox || v.copy_comment); }))) { s = plural(failed, "track", "tracks") + " could not be written."; act = "Show"; }
    if (!s.empty()) tell([this, folder, s, act] { app_.toast(s, act, act ? std::function<void()>([this, folder] { if (auto* v = app_.find(folder)) { v->set_filter(3); app_.open(folder); } }) : nullptr); });
    tell([this, folder, x = LibraryView::Outcome{wrote, r.conflicts, r.cancelled}] { if (auto* v = app_.find(folder)) v->outcome = x; });
    if (r.cancelled || !all) { // only a part was looked at
        Job again = j;
        again.cancel = std::make_shared<std::atomic<bool>>(false);
        { std::lock_guard g(lock_); if (quit_) return; now_ = again; }
        check_now(again, folder, true);
        return;
    }
    open_.erase(folder);
    Library l = library(*f, r, true);
    views_[folder] = std::move(r.views);
    show_lists();
    tell([this, folder, l = std::move(l)]() mutable {
        const bool serato = l.notice == kSeratoOpen;
        if (auto* v = app_.find(folder)) v->finish(std::move(l), true);
        if (due_.count(folder)) check(folder); // something changed while it ran
        // Only now, so that the notice cannot be taken away before it is there.
        if (serato) watch(serato_, serato_exe, [this] { { for (auto& v : app_.folders) v->drop_notice(kSeratoOpen); if (app_.settings.auto_sync) { tried_.clear(); changed(0); } } }); // files it held can be written now
    });
}
void Worker::stop(int64_t folder) {
    std::lock_guard g(lock_);
    if (now_.kind == Kind::sync && now_.folder == folder && now_.cancel) { *now_.cancel = true; return; }
    if (std::erase_if(jobs_, [&](auto& j) { return j.kind == Kind::sync && j.folder == folder; })) if (auto* f = app_.find(folder)) f->phase = Phase::ready;
}

// Sleeps until a program has closed. `closed` runs on the window thread.
void Worker::watch(Watch& w, const wchar_t* exe, std::function<void()> closed) {
    if (w.on.exchange(true)) return;
    if (w.thread.joinable()) w.thread.join();
    w.thread = std::thread([this, &w, exe, closed = std::move(closed)] {
        bool gone = false;
        try { gone = wait_for_exit(exe, leave_); } catch (const std::exception& e) { tell([this, s = sentence(e.what())] { app_.toast(s); }); }
        w.on = false;
        if (gone) tell(closed);
    });
}
// Finishes what was waiting for rekordbox, and looks again at the rest.
void Worker::wait_for_rekordbox() {
    watch(rekordbox_, rekordbox_exe, [this] {
        for (auto& f : app_.folders) if (f->lib.queued) sync(f->lib.id, false, "", true); else if (f->phase == Phase::ready || f->phase == Phase::done) check(f->lib.id);
    });
}

void Worker::preview(const std::string& folder) {
    app_.setup.step = Preview::reading;
    app_.setup.stage.clear();
    app_.setup.done = app_.setup.total = 0;
    app_.setup.part = 0;
    add({Kind::preview, 0, nullptr, [this, folder](const Job& j) {
        Preview p;
        p.folder = folder;
        p.chosen = true;
        try {
            engine_->check_new_folder(wide(folder));
            SyncOptions o = options(j);
            o.preview = true;
            SyncReport r = engine_->sync(wide(folder), o);
            if (r.cancelled) return;
            if (!r.rekordbox_problem.empty()) throw std::runtime_error(r.rekordbox_problem);
            p.step = Preview::ready;
            p.tracks = int(r.tracks);
            p.to_serato = r.to_serato;
            p.to_rekordbox = r.to_rekordbox;
            p.comments = r.comments;
            for (auto& v : r.views) {
                const Track t = show(v);
                const std::string name = v.artist.empty() ? v.title : v.title + "  \xE2\x80\x93  " + v.artist;
                p.add(name, t, primary_);
            }
            p.sort();
            previewed_ = std::move(r);
        } catch (const std::exception& e) { p.step = Preview::failed; p.problem = e.what(); }
        tell([this, c = j.cancel, p = std::move(p)]() mutable { if (!*c && app_.page() == Page::setup) app_.setup = std::move(p); });
    }});
}
void Worker::stop_preview() {
    std::lock_guard g(lock_);
    if (now_.kind == Kind::preview && now_.cancel) *now_.cancel = true;
    std::erase_if(jobs_, [](auto& j) { return j.kind == Kind::preview; });
}
void Worker::add_folder(const std::string& folder) {
    add({Kind::quick, 0, nullptr, [this, folder](const Job&) {
        const int64_t id = engine_->add_folder(wide(folder));
        auto f = folder_now(id);
        if (!f) return;
        Library l = library(*f, previewed_, false);
        views_[id] = std::move(previewed_.views);
        previewed_ = {};
        tell([this, id, l = std::move(l)]() mutable {
            auto& v = app_.add_view(id);
            v.replace(std::move(l));
            v.phase = Phase::ready;
            app_.open(id);
            sync(id, false, "", false);
        });
        watch_folders();
    }});
}
void Worker::remove_folder(int64_t folder) {
    stop(folder);
    add({Kind::quick, folder, nullptr, [this, folder](const Job&) {
        engine_->remove_folder(folder);
        watch_folders();
        views_.erase(folder);
        open_.erase(folder);
        queued_.erase(folder);
        show_lists();
        tell([this, folder] { std::erase_if(app_.folders, [&](auto& f) { return f->lib.id == folder; }); });
    }});
}

int64_t Worker::folder_of(const std::string& file) const {
    const std::string k = path_key(wide(file));
    for (auto& f : engine_->folders()) if (std::string in = path_key(f.folder); k.rfind(in.back() == '\\' ? in : in + "\\", 0) == 0) return f.id;
    return 0;
}
void Worker::choose(const std::string& file, uint8_t pads, Program winner) {
    add({Kind::quick, 0, nullptr, [this, file, pads, winner](const Job&) {
        const int64_t id = folder_of(file);
        for (auto& v : views_[id]) {
            if (utf8(v.file) != file) continue;
            for (int p = 0; p < 8; p++) if (pads >> p & 1) engine_->choose(v.file, p, v.serato[size_t(p)], v.rekordbox[size_t(p)], winner == Program::serato ? Side::serato : Side::rekordbox);
            std::erase_if(open_[id], [&](auto& r) { return r.file == file && pads >> r.slot & 1; });
        }
        show_lists();
        tell([this, id] { check(id); });
    }});
}
void Worker::switch_conflict(int64_t c) {
    add({Kind::quick, 0, nullptr, [this, c](const Job&) {
        int64_t id = 0;
        for (auto& x : engine_->conflicts()) if (x.id == c) id = folder_of(utf8(x.file));
        engine_->switch_conflict(c);
        show_lists();
        tell([this, id] { check(id); });
    }});
}
void Worker::clear_conflicts() { add({Kind::quick, 0, nullptr, [this](const Job&) { engine_->clear_conflicts(); show_lists(); }}); }

void Worker::restore(const std::string& snapshot) {
    app_.restoring = true;
    add({Kind::quick, 0, nullptr, [this, snapshot](const Job&) {
        auto r = engine_->restore(wide(snapshot));
        show_lists();
        std::string s = r.files + r.cues_only ? "Restored " + plural(r.files + r.cues_only, "music file", "music files") + (r.database ? " and rekordbox." : ".") : r.database ? "Restored rekordbox." : "Nothing had to be restored.";
        std::string bad;
        for (auto& p : r.problems) bad += "\n" + sentence(p);
        if (!bad.empty()) bad = plural(int(r.problems.size()), "item", "items") + " could not be restored:" + bad;
        tell([this, s, bad] {
            app_.restoring = false;
            if (!bad.empty()) { app_.note = bad; app_.go(Page::libraries); }
            app_.toast(s);
            for (auto& f : app_.folders) { if (f->phase == Phase::done) f->phase = Phase::ready; check(f->lib.id); }
        });
    }});
}
void Worker::start_fresh(const std::string& file) {
    add({Kind::quick, 0, nullptr, [this, file](const Job&) { engine_->forget(wide(file)); tell([this, id = folder_of(file)] { check(id); }); }});
}
void Worker::export_missing(int64_t folder) {
    ui::shell.later.push_back([this, folder] {
        const fs::path to = ui::pick_save(L"Export tracks for rekordbox", L"rekordbox XML", L"*.xml", L"DJSync for rekordbox.xml");
        if (to.empty()) return;
        add({Kind::quick, 0, nullptr, [this, folder, to](const Job&) {
            std::vector<TrackView> v;
            for (auto& t : views_[folder]) if (!t.in_rekordbox && t.problem.empty() && std::any_of(t.serato.begin(), t.serato.end(), [](auto& c) { return c.has_value(); })) v.push_back(t);
            if (v.empty()) throw std::runtime_error("none of these tracks has a hot cue yet, so there is nothing to export");
            export_rekordbox_xml(to, v);
            tell([this, n = int(v.size()), to] {
                app_.ask({"Exported " + plural(n, "track", "tracks") + " with their cues", "In rekordbox, open Preferences, Advanced, Database and choose this file under \xE2\x80\x9Crekordbox xml\xE2\x80\x9D. The tracks then show up in the tree under that name, and you can import them from there.",
                          "Show file", "Done", {}, [to] { ui::shell.later.push_back([to] { ui::show_in_explorer(to); }); }});
            });
        }});
    });
}

void Worker::pick_folder() { ui::shell.later.push_back([this] { if (const fs::path p = ui::pick_folder(L"Choose your music folder"); !p.empty()) { app_.setup.folder = app_.setup.own = utf8(p); app_.setup.chosen = true; } }); }
void Worker::pick_library(Program which) {
    ui::shell.later.push_back([this, which] {
        const bool s = which == Program::serato;
        const fs::path p = s ? ui::pick_file(L"Choose the Serato library", L"Serato library", L"master.sqlite;database V2") : ui::pick_file(L"Choose the rekordbox library", L"rekordbox library", L"master.db");
        if (p.empty()) return;
        add({Kind::quick, 0, nullptr, [this, p, s](const Job&) {
            try { if (s) serato_track_paths(p, data_ / "scratch"); else RekordboxProvider(p, data_ / "scratch").track_paths(); }
            catch (const std::exception&) { throw std::runtime_error(s ? "this is not a Serato library that DJSync can read. Nothing was changed" : "this is not a rekordbox library that DJSync can read. Nothing was changed"); }
            if (s) serato_library_ = p;
            else { engine_->set_rekordbox(p); own_rekordbox_ = true; watch_folders(); }
            tell([this, p, s] { app_.drop_toast(); (s ? chosen_serato_ : chosen_) = utf8(p); settings_changed(); if (!s) for (auto& f : app_.folders) check(f->lib.id); find_music(); });
        }});
    });
}
void Worker::forget_library(Program which) {
    const bool s = which == Program::serato;
    (s ? chosen_serato_ : chosen_).clear();
    settings_changed();
    add({Kind::quick, 0, nullptr, [this, s](const Job&) {
        if (s) serato_library_ = !given_serato_.empty() ? given_serato_ : find_serato_library();
        else { engine_->set_rekordbox(!given_.empty() ? given_ : RekordboxProvider::find_database()); own_rekordbox_ = !given_.empty(); watch_folders(); }
        tell([this, s] { if (!s) for (auto& f : app_.folders) check(f->lib.id); find_music(); });
    }});
}
void Worker::open_folder(int64_t folder) { if (auto* f = app_.find(folder)) ui::shell.later.push_back([p = wide(f->lib.folder)] { ui::show_in_explorer(p); }); }
void Worker::open_backups() {
    add({Kind::quick, 0, nullptr, [this](const Job&) {
        std::error_code e;
        fs::create_directories(data_ / "snapshots", e);
        tell([p = data_ / "snapshots"] { ui::shell.later.push_back([p] { ui::show_in_explorer(p); }); });
    }});
}
void Worker::open_project() { ui::shell.later.push_back([] { ui::open_page(djsync::kProject); }); }
void Worker::report_problem() { ui::shell.later.push_back([page = djsync::problem_page(app_.version)] { ui::open_page(page); }); }
void Worker::open_licenses() {
    add({Kind::quick, 0, nullptr, [this](const Job&) {
        fs::create_directories(data_);
        const fs::path p = data_ / "Licenses.txt";
        {
            std::ofstream out(p, std::ios::binary);
            for (int id : {text_license, text_third_party}) {
                HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
                if (HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr) out.write(static_cast<const char*>(LockResource(g)), SizeofResource(nullptr, r)) << "\n\n";
            }
            if (!out) throw_file_error("write", p, ERROR_WRITE_FAULT);
        }
        tell([p] { ui::shell.later.push_back([p] { ui::open_text(p); }); });
    }});
}

std::string Worker::saved() const {
    const auto& s = app_.settings;
    std::string o = "primary=" + std::to_string(int(s.primary)) + "\nmotion=" + std::to_string(int(s.motion)) + "\nframe_times=" + std::to_string(int(s.frame_times)) + "\nauto_sync=" + std::to_string(int(s.auto_sync)) + "\nkeep_in_tray=" + std::to_string(int(s.keep_in_tray)) + "\nknows_tray=" + std::to_string(int(s.knows_tray)) + "\nlook_for_updates=" + std::to_string(int(s.look_for_updates)) + "\ncount_copy=" + std::to_string(int(s.count_copy)) + "\nset_up_later=" + std::to_string(int(s.set_up_later)) + "\nversion=" + app_.version + "\nrekordbox=" + chosen_ + "\nserato=" + chosen_serato_;
    return o + "\nwindow=" + std::to_string(place.x) + " " + std::to_string(place.y) + " " + std::to_string(place.w) + " " + std::to_string(place.h) + " " + std::to_string(int(place.maximized)) + "\n";
}
void Worker::load() {
    std::ifstream in(data_ / "settings.txt", std::ios::binary);
    bool chose_count = false;
    for (std::string l; std::getline(in, l);) {
        const size_t e = l.find('=');
        if (e == l.npos) continue;
        const std::string k = l.substr(0, e), v = l.substr(e + 1);
        const int n = atoi(v.c_str());
        if (k == "primary") app_.settings.primary = Program(ImClamp(n, 0, 1));
        else if (k == "motion") app_.settings.motion = Motion(ImClamp(n, 0, 2));
        else if (k == "frame_times") app_.settings.frame_times = n != 0;
        else if (k == "auto_sync") app_.settings.auto_sync = n != 0;
        else if (k == "keep_in_tray") app_.settings.keep_in_tray = n != 0;
        else if (k == "set_up_later") app_.settings.set_up_later = n != 0;
        else if (k == "knows_tray") app_.settings.knows_tray = n != 0;
        else if (k == "look_for_updates") app_.settings.look_for_updates = n != 0;
        else if (k == "count_copy") { app_.settings.count_copy = n != 0; chose_count = true; }
        else if (k == "version") was_ = v;
        else if (k == "rekordbox") chosen_ = v;
        else if (k == "serato") chosen_serato_ = v;
        else if (k == "window") { int m = 0; if (sscanf_s(v.c_str(), "%d %d %d %d %d", &place.x, &place.y, &place.w, &place.h, &m) == 5) place.maximized = m != 0; else place = {}; }
    }
    if (!chose_count) app_.settings.count_copy = app_.settings.look_for_updates; // who wanted no connection before still gets none
}
void Worker::settings_changed() {
    looks_ = app_.settings.look_for_updates;
    counts_ = app_.settings.count_copy;
    const bool s_auto = app_.settings.auto_sync;
    const bool other = primary_.exchange(app_.settings.primary) != app_.settings.primary;
    add({Kind::quick, 0, nullptr, [this, s = saved()](const Job&) {
        WinFile f(data_ / "settings.new", WinFile::Mode::create);
        f.write(View(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
        f.flush();
        f.close();
        fs::rename(data_ / "settings.new", data_ / "settings.txt");
    }});
    if (other) for (auto& f : app_.folders) check(f->lib.id); // which cues go where depends on it
    if (auto_.exchange(s_auto) != s_auto) {
        add({Kind::quick, 0, nullptr, [this](const Job&) { if (engine_) watch_folders(); }});
        if (s_auto) { tried_.clear(); changed(0); }
    }
}

} // namespace app
