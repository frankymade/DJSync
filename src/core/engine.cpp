#include "core/engine.hpp"
#include <windows.h>
#include <algorithm>
#include <map>
#include <set>

namespace djsync {
namespace fs = std::filesystem;

namespace {

using Slots = std::array<MaybeCue, serato::kSlots>;
using Text = std::optional<std::string>;


// "ms,rgb,loop,name"
Text pack(const MaybeCue& c) {
    if (!c) return {};
    return std::to_string(c->ms) + "," + std::to_string(c->rgb) + "," + (c->has_loop ? "1," : "0,") + c->name;
}
MaybeCue unpack(const Text& t, int slot) {
    if (!t) return {};
    size_t a = t->find(','), b = t->find(',', a + 1), c = t->find(',', b + 1);
    if (c == t->npos) throw std::runtime_error("DJSync's own database is damaged");
    return HotCue{slot, std::stoi(*t), uint32_t(std::stoul(t->substr(a + 1))), t->substr(c + 1), (*t)[b + 1] == '1'};
}
// Every pad of one track, for the file cache: length-prefixed, since a name may hold anything.
std::string pack_all(const std::vector<HotCue>& v) {
    std::string s;
    for (auto& c : v) { std::string x = std::to_string(c.slot) + ":" + *pack(c); s += std::to_string(x.size()) + ":" + x; }
    return s;
}
std::vector<HotCue> unpack_all(const std::string& s) {
    std::vector<HotCue> v;
    for (size_t at = 0; at < s.size();) {
        size_t c = s.find(':', at), n = std::stoul(s.substr(at, c - at));
        std::string x = s.substr(c + 1, n);
        size_t d = x.find(':');
        v.push_back(*unpack(x.substr(d + 1), std::stoi(x)));
        at = c + 1 + n;
    }
    return v;
}
std::string num(int64_t v) { return std::to_string(v); }

struct Stamp {
    uint64_t size = 0;
    int64_t time = 0;
    bool operator==(const Stamp&) const = default;
};
Stamp stamp(const fs::directory_entry& e) { return {e.file_size(), e.last_write_time().time_since_epoch().count()}; }

struct Track {
    fs::path file;
    std::string key;
    Stamp at;
    LibTrack serato, rekordbox;
    Slots s, r;
    std::array<std::optional<Agreed>, serato::kSlots> agreed;
    std::array<SlotPlan, serato::kSlots> plan;
    std::array<bool, serato::kSlots> by_choice{}, put_back{};
    bool usable = false, wrote_serato = false, wrote_rekordbox = false;
    Text copied;            // the comment both programs had after an earlier sync
    bool comment = false;   // Serato's goes to rekordbox
    std::string error; // it was left out, or a write failed
    bool fresh = false;

    bool write_s(int i) const { return usable && !plan[i].blocked && plan[i].want.serato != s[i]; }
    bool write_r(int i) const { return usable && !plan[i].blocked && plan[i].want.rekordbox != r[i]; }
    bool same_comment() const { return one_line(rekordbox.comment) == serato.comment; }
    // Only into an empty field, or over the comment DJSync knows from Serato. What the user wrote or cleared in rekordbox stays.
    bool wants_comment() const {
        const std::string now = one_line(rekordbox.comment);
        return usable && !serato.comment.empty() && now != serato.comment && (now.empty() ? copied != serato.comment : copied == now);
    }
    bool any_r() const { if (comment) return true; for (int i = 0; i < serato::kSlots; i++) if (write_r(i)) return true; return false; }
};

Slots slots_of(const std::vector<HotCue>& v) {
    Slots s;
    for (auto& c : v) if (c.slot >= 0 && c.slot < serato::kSlots) s[size_t(c.slot)] = c;
    return s;
}

std::wstring extension(const fs::path& p) {
    std::wstring x = p.extension().wstring();
    for (wchar_t& c : x) c = wchar_t(towlower(c));
    return x;
}

std::vector<Track> list_music(const fs::path& folder) {
    std::error_code e;
    if (!fs::is_directory(long_path(folder), e)) throw std::runtime_error("the folder " + utf8(folder) + " is not there. If it is on an external drive, plug it in");
    std::vector<Track> out;
    std::vector<fs::path> temps;
    try {
    for (auto it = fs::recursive_directory_iterator(long_path(folder), fs::directory_options::skip_permission_denied); it != fs::recursive_directory_iterator(); ++it) {
        if (!it->is_regular_file(e)) continue;
        std::wstring p = it->path().wstring();
        if (extension(it->path()) == kTempSuffix) { temps.push_back(it->path()); continue; }
        if (!is_music(it->path())) continue;
        p = p.rfind(L"\\\\?\\UNC\\", 0) == 0 ? L"\\\\" + p.substr(8) : p.substr(4);
        Track t;
        t.file = p;
        t.key = path_key(p);
        t.at = stamp(*it);
        out.push_back(std::move(t));
    }
    } catch (const fs::filesystem_error&) { throw std::runtime_error("the folder " + utf8(folder) + " could not be read to the end. Nothing was changed. Check the drive and try again"); }
    // An interrupted write leaves its unfinished copy. It is worthless as long as the original is there.
    for (auto& t : temps) if (fs::exists(fs::path(t).replace_extension(), e)) remove_quietly(t);
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.key < b.key; });
    return out;
}

struct Transaction {
    const Db& d;
    bool done = false;
    explicit Transaction(const Db& db) : d(db) { d.exec("BEGIN IMMEDIATE"); }
    void commit() { d.exec("COMMIT"); done = true; }
    ~Transaction() { if (!done) try { d.exec("ROLLBACK"); } catch (...) {} }
};

} // namespace

Engine::Engine(fs::path data, fs::path rb) : data_(std::move(data)), rb_(std::move(rb)), lock_(INVALID_HANDLE_VALUE), db_([&] {
    fs::create_directories(data_);
    for (int i = 0; i < 40; i++) { // Windows needs a moment to let go of the lock of a DJSync that was just ended
        lock_ = CreateFileW(long_path(data_ / "lock").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        const DWORD e = GetLastError();
        if (lock_ != INVALID_HANDLE_VALUE || (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED)) break;
        if (i < 39) Sleep(50);
        SetLastError(e);
    }
    if (lock_ == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_SHARING_VIOLATION) throw std::runtime_error("DJSync is already running");
        throw_file_error("open", data_, GetLastError());
    }
    try {
        return Db::open_own(data_ / "djsync.db");
    } catch (...) { CloseHandle(lock_); throw; }
}()) {
    try {
        std::string v = *db_.query("PRAGMA user_version")[0][0];
        if (v != "0" && v != "1" && v != "2" && v != "3") throw std::runtime_error("this data was saved by a newer version of DJSync");
        if (v == "0") {
            Transaction x(db_);
            db_.exec("CREATE TABLE tracks (key TEXT PRIMARY KEY, content_id TEXT) WITHOUT ROWID");
            db_.exec("CREATE TABLE agreed (key TEXT, slot INTEGER, serato TEXT, rekordbox TEXT, PRIMARY KEY (key, slot)) WITHOUT ROWID");
            // Written while Serato was open: `old` coming back means Serato saved over it, not that the user undid it.
            db_.exec("CREATE TABLE watched (key TEXT, slot INTEGER, old TEXT, new TEXT, again INTEGER, PRIMARY KEY (key, slot)) WITHOUT ROWID");
            db_.exec("CREATE TABLE conflicts (id INTEGER PRIMARY KEY, time TEXT, path TEXT, key TEXT, slot INTEGER, serato TEXT, rekordbox TEXT, winner INTEGER, offset INTEGER)");
            // The user's choice for a pad, until both programs have it.
            db_.exec("CREATE TABLE chosen (key TEXT, slot INTEGER, serato TEXT, rekordbox TEXT, seen_serato TEXT, seen_rekordbox TEXT, PRIMARY KEY (key, slot)) WITHOUT ROWID");
            db_.exec("CREATE TABLE history (id INTEGER PRIMARY KEY, time TEXT, folder TEXT, snapshot TEXT, to_serato INTEGER, to_rekordbox INTEGER, conflicts INTEGER, problems INTEGER)");
            db_.exec("PRAGMA user_version=1");
            x.commit();
            v = "1";
        }
        if (v == "1") {
            Transaction x(db_);
            db_.exec("DROP TABLE IF EXISTS files"); // only a cache
            db_.exec("CREATE TABLE files (key TEXT PRIMARY KEY, size INTEGER, time INTEGER, tags INTEGER, offset INTEGER, cues TEXT, title TEXT, artist TEXT, seconds REAL) WITHOUT ROWID");
            db_.exec("ALTER TABLE history ADD COLUMN restored INTEGER DEFAULT 0");
            db_.exec("CREATE TABLE folders (id INTEGER PRIMARY KEY, folder TEXT, key TEXT UNIQUE, volume INTEGER, synced TEXT, waiting INTEGER DEFAULT 0)");
            db_.exec("PRAGMA user_version=2");
            x.commit();
            v = "2";
        }
        if (v == "2") {
            Transaction x(db_);
            db_.exec("ALTER TABLE files ADD COLUMN comment TEXT");
            db_.exec("UPDATE files SET size=-1"); // read every file again, for its comment
            db_.exec("ALTER TABLE history ADD COLUMN comments INTEGER DEFAULT 0");
            // The comment both programs had after the last sync, and the rekordbox entry that had it.
            db_.exec("CREATE TABLE comments (key TEXT PRIMARY KEY, content_id TEXT, comment TEXT) WITHOUT ROWID");
            db_.exec("PRAGMA user_version=3");
            x.commit();
        }
        std::error_code e;
        fs::remove_all(data_ / "scratch", e);
        repairs_ = recover(data_ / "snapshots");
    } catch (...) { CloseHandle(lock_); throw; }
}
bool is_music(const fs::path& p) {
    const std::wstring x = extension(p);
    if (x != L".mp3" && x != L".wav" && x != L".aif" && x != L".aiff" && x != L".flac" && x != L".m4a" && x != L".ogg") return false;
    return p.filename().wstring().rfind(L"._", 0) != 0; // macOS side files
}

Engine::~Engine() { CloseHandle(lock_); }

SyncReport Engine::sync(const fs::path& folder, const SyncOptions& o) {
    SyncReport rep;
    auto stop = [&] { return rep.cancelled = rep.cancelled || (o.cancel && *o.cancel); };
    size_t written = 0, writes = 0;
    auto tell = [&](const char* stage, size_t done, size_t total) {
        if (o.progress) o.progress({stage, done, total, writes ? float(written) / float(writes) : o.preview && total ? float(done) / float(total) : 0.0f});
    };

    // 1. Read both sides. Only files whose size or time changed are opened.
    tell("Looking for music", 0, 0);
    std::vector<Track> tracks = list_music(folder);
    if (!o.only.empty()) std::erase_if(tracks, [k = path_key(o.only)](auto& t) { return t.key != k; });
    rep.tracks = tracks.size();
    SeratoProvider serato;
    RekordboxProvider rekordbox(rb_, data_ / "scratch");
    rep.serato_open = process_running(serato_exe);

    std::map<std::string, Db::Row> cache;
    for (auto& r : db_.query("SELECT key, size, time, tags, offset, cues, title, artist, seconds, comment FROM files")) cache[*r[0]] = r;
    std::vector<Track*> opened;
    for (size_t i = 0; i < tracks.size(); i++) {
        if (stop()) return rep;
        Track& t = tracks[i];
        auto it = cache.find(t.key);
        if (it != cache.end() && it->second[1] == num(int64_t(t.at.size)) && it->second[2] == num(t.at.time)) {
            auto& r = it->second;
            t.serato = {t.file, unpack_all(*r[5]), {}, {}, r[3] == "1", std::stoi(*r[4]), r[6].value_or(""), r[7].value_or(""), std::stod(r[8].value_or("0")), r[9].value_or("")};
        } else {
            t.serato = serato.read({t.file})[0];
            rep.read++;
            opened.push_back(&t);
        }
        tell("Reading Serato cues", i + 1, tracks.size());
    }
    auto remember = [&](const std::vector<Track*>& v) {
        for (Track* t : v) {
            if (!t->serato.problem.empty()) continue; // look again next time
            db_.exec("INSERT OR REPLACE INTO files VALUES (?,?,?,?,?,?,?,?,?,?)", {t->key, num(int64_t(t->at.size)), num(t->at.time), num(t->serato.has_tags), num(t->serato.offset), pack_all(t->serato.cues), t->serato.title, t->serato.artist, std::to_string(t->serato.seconds), t->serato.comment});
        }
    };
    if (!opened.empty()) { Transaction x(db_); remember(opened); x.commit(); }

    bool can_write_rb = false, rb_open = false, finished = false;
    auto view = [&](const Track& t) {
        TrackView v{t.file, t.serato.title, t.serato.artist, t.serato.seconds};
        if (v.title.empty()) v.title = utf8(t.file.stem());
        v.offset = t.serato.offset;
        v.in_rekordbox = t.rekordbox.problem != kNotInCollection;
        v.can_start_fresh = t.fresh;
        v.problem = t.error;
        v.serato = slots_of(t.serato.cues);
        v.rekordbox = slots_of(t.rekordbox.cues);
        v.comment = t.serato.comment;
        v.rekordbox_comment = one_line(t.rekordbox.comment);
        if (!t.usable) return v;
        v.copy_comment = can_write_rb && t.comment && !t.same_comment();
        for (int i = 0; i < serato::kSlots; i++) {
            const auto& p = t.plan[i];
            if (p.blocked) continue;
            const uint8_t bit = uint8_t(1 << i);
            if (p.want.serato != v.serato[size_t(i)]) v.to_serato |= bit;
            if (can_write_rb && p.want.rekordbox != v.rekordbox[size_t(i)]) v.to_rekordbox |= bit;
            if (p.conflict && !finished) v.conflict |= bit;
        }
        v.waiting = (v.to_rekordbox || v.copy_comment) && rb_open;
        return v;
    };
    auto show = [&] { rep.views.clear(); for (auto& t : tracks) rep.views.push_back(view(t)); };

    tell("Reading rekordbox cues", 0, 0);
    std::vector<fs::path> files;
    for (auto& t : tracks) files.push_back(t.file);
    std::vector<LibTrack> in_rb;
    try {
        if (rb_.empty() || !fs::exists(rb_)) throw std::runtime_error("the rekordbox library was not found");
        in_rb = rekordbox.read(files);
    } catch (const std::exception& e) {
        rep.rekordbox_problem = e.what();
        for (auto& t : tracks) t.error = t.serato.problem.empty() ? "the rekordbox library could not be read" : t.serato.problem;
        show();
        return rep;
    }
    rep.rekordbox_problem = rekordbox.read_only();
    can_write_rb = rep.rekordbox_problem.empty();

    // 2. Decide.
    std::map<std::string, std::array<std::optional<Agreed>, serato::kSlots>> agreed;
    for (auto& r : db_.query("SELECT key, slot, serato, rekordbox FROM agreed")) { int i = std::stoi(*r[1]); agreed[*r[0]][size_t(i)] = Agreed{unpack(r[2], i), unpack(r[3], i)}; }
    std::map<std::string, std::string> ids;
    for (auto& r : db_.query("SELECT key, content_id FROM tracks")) ids[*r[0]] = *r[1];
    std::map<std::string, Db::Row> copied;
    for (auto& r : db_.query("SELECT key, content_id, comment FROM comments")) copied[*r[0]] = r;
    std::map<std::pair<std::string, int>, Db::Row> watched, chosen;
    for (auto& r : db_.query("SELECT key, slot, old, new, again FROM watched")) watched[{*r[0], std::stoi(*r[1])}] = r;
    for (auto& r : db_.query("SELECT key, slot, serato, rekordbox, seen_serato, seen_rekordbox FROM chosen")) chosen[{*r[0], std::stoi(*r[1])}] = r;
    std::vector<std::pair<std::string, int>> unwatch, unchoose;

    for (size_t n = 0; n < tracks.size(); n++) {
        Track& t = tracks[n];
        t.rekordbox = std::move(in_rb[n]);
        if (!t.serato.problem.empty()) { rep.problems.push_back({t.file, t.error = t.serato.problem}); continue; }
        if (!t.rekordbox.problem.empty()) { if (t.rekordbox.problem != kNotInCollection) t.error = t.rekordbox.problem; (t.rekordbox.problem == kNotInCollection ? rep.not_in_rekordbox : rep.problems).push_back({t.file, t.rekordbox.problem}); continue; }
        if (auto it = agreed.find(t.key); it != agreed.end()) {
            // Removed from rekordbox and added again: a new, empty entry, not a track whose cues were deleted.
            if (ids[t.key] == t.rekordbox.id) t.agreed = it->second;
            if (!t.serato.has_tags) { t.fresh = true; rep.problems.push_back({t.file, t.error = "its Serato tags are gone, so its cues were left alone. If you replaced the file, choose Start fresh for this track"}); continue; }
        }
        t.usable = true;
        if (auto it = copied.find(t.key); it != copied.end() && it->second[1] == t.rekordbox.id) t.copied = it->second[2];
        t.comment = t.wants_comment();
        t.s = slots_of(t.serato.cues);
        t.r = slots_of(t.rekordbox.cues);
        for (auto& c : t.rekordbox.cues) if (c.slot >= serato::kSlots) { rep.notes.push_back({t.file, "rekordbox has hot cues past pad H, which Serato does not have"}); break; }
        for (int i = 0; i < serato::kSlots; i++) {
            MaybeCue s = t.s[i];
            if (auto w = watched.find({t.key, i}); w != watched.end()) {
                auto& r = w->second;
                if (pack(s) == r[2] && r[4] == "0") { s = unpack(r[3], i); t.put_back[i] = true; }
                else if (pack(s) != r[3] || !rep.serato_open) unwatch.push_back(w->first);
            }
            t.plan[i] = plan_slot(s, t.r[i], t.agreed[i], t.serato.offset, o.primary);
            if (auto c = chosen.find({t.key, i}); c != chosen.end()) {
                auto& r = c->second;
                bool known = (pack(s) == r[2] || pack(s) == r[4]) && (pack(t.r[i]) == r[3] || pack(t.r[i]) == r[5]);
                if (known && !t.plan[i].blocked) { t.plan[i] = {{unpack(r[2], i), unpack(r[3], i)}, false, false}; t.by_choice[i] = true; }
                else unchoose.push_back(c->first);
            }
            if (t.plan[i].blocked) {
                if (!same_cue(s, t.r[i], t.serato.offset)) rep.notes.push_back({t.file, "pad " + num(i + 1) + " is a loop, which is not synced yet"});
                continue;
            }
        }
    }

    rb_open = process_running(rekordbox_exe);
    const bool rb_now = can_write_rb && !rb_open;
    for (auto& t : tracks) {
        bool loses = false, waits = false;
        for (int i = 0; i < serato::kSlots; i++) {
            bool ws = t.write_s(i), wr = t.write_r(i) && can_write_rb;
            rep.to_serato += ws;
            rep.to_rekordbox += wr;
            if (wr && rb_open) { rep.waiting++; waits = true; }
            if (!t.by_choice[i] && !t.put_back[i]) loses |= (ws && !t.plan[i].want.serato) || (wr && !t.plan[i].want.rekordbox);
            rep.conflicts += t.usable && t.plan[i].conflict;
        }
        if (t.comment && can_write_rb) { rep.comments++; if (rb_open) { rep.waiting_comments++; waits = true; } }
        rep.waiting_tracks += waits;
        rep.deletes += loses;
    }
    rep.ask_deletes = rep.deletes > kAskBeforeDeleting && !o.allow_deletes;
    if (o.preview || rep.ask_deletes) { show(); return rep; }
    rep.to_serato = rep.to_rekordbox = rep.conflicts = rep.comments = 0; // from here on: what was really written
    if (stop()) { show(); return rep; }

    // 3. Write. The backup is only made when there is something to write.
    std::optional<Snapshot> snap;
    auto backup = [&]() -> Snapshot& {
        if (snap) return *snap;
        snap = Snapshot::create(data_ / "snapshots");
        snap->db().exec("CREATE TABLE agreed (path TEXT, slot INTEGER, serato TEXT, rekordbox TEXT)");
        snap->db().exec("CREATE TABLE comments (path TEXT, content_id TEXT, comment TEXT)");
        Transaction x(snap->db());
        for (auto& t : tracks) if (t.comment && rb_now) snap->db().exec("INSERT INTO comments VALUES (?,?,?)", {utf8(t.file), t.rekordbox.id, t.copied});
        for (auto& t : tracks)
            for (int i = 0; i < serato::kSlots; i++) {
                if (!t.write_s(i) && !(t.write_r(i) && rb_now)) continue;
                // After a restore, a deletion that was undone must not be repeated, so such a pad starts fresh.
                bool keep = t.agreed[i] && t.plan[i].want.serato && t.plan[i].want.rekordbox;
                snap->db().exec("INSERT INTO agreed VALUES (?,?,?,?)", {utf8(t.file), num(i), keep ? pack(t.agreed[i]->serato) : Text{}, keep ? pack(t.agreed[i]->rekordbox) : Text{}});
            }
        x.commit();
        return *snap;
    };

    std::vector<Track*> to_write, busy;
    for (auto& t : tracks) for (int i = 0; i < serato::kSlots; i++) if (t.write_s(i)) { to_write.push_back(&t); break; }
    auto write_one = [&](Track& t) {
        LibEdit e{t.file, {}, {}};
        for (int i = 0; i < serato::kSlots; i++) if (t.write_s(i)) e.edits.push_back({i, t.plan[i].want.serato});
        std::error_code x;
        fs::directory_entry now(long_path(t.file), x);
        if (x || !now.exists(x)) return LibResult{t.file, false, "the file or its drive is missing", false};
        if (!(stamp(now) == t.at)) return LibResult{t.file, false, "it changed during the sync. Sync again", false};
        Snapshot& b = backup();
        if (rep.serato_open)
            for (auto& c : e.edits)
                db_.exec("INSERT OR REPLACE INTO watched VALUES (?,?,?,?,?)", {t.key, num(c.slot), pack(t.s[c.slot]), pack(c.to), num(t.put_back[c.slot])});
        return serato.write(b, {e})[0];
    };
    if (rb_now) for (auto& t : tracks) writes += t.any_r();
    writes += to_write.size();
    size_t done = 0;
    auto run = [&](const std::vector<Track*>& v, bool last) {
        for (Track* t : v) {
            if (stop()) return;
            LibResult r;
            try { r = write_one(*t); } catch (const std::exception& e) { r.error = e.what(); }
            if (r.in_use && !last) { busy.push_back(t); continue; }
            if (!r.error.empty()) rep.problems.push_back({t->file, t->error = r.error});
            t->wrote_serato = r.changed;
            if (r.changed && o.written) {
                TrackView now = view(*t);
                for (int i = 0; i < serato::kSlots; i++) if (now.to_serato >> i & 1) now.serato[size_t(i)] = t->plan[i].want.serato;
                now.to_serato = 0;
                t->serato.cues.clear(); // read back for real below
                for (auto& c : now.serato) if (c) t->serato.cues.push_back(*c);
                o.written(now);
            }
            written++;
            tell("Writing Serato cues", ++done, to_write.size());
        }
    };
    run(to_write, false);
    for (int tries = 3; tries && !busy.empty() && !stop(); tries--) { Sleep(300); auto v = std::move(busy); busy.clear(); run(v, tries == 1); }

    step("between the two programs");
    if (rb_now && !stop()) {
        std::vector<LibEdit> edits;
        std::vector<Track*> owner;
        for (auto& t : tracks) {
            if (!t.any_r()) continue;
            LibEdit e{t.file, {}, {}};
            for (int i = 0; i < serato::kSlots; i++) if (t.write_r(i)) e.edits.push_back({i, t.plan[i].want.rekordbox});
            if (t.comment) e.comment = RbComment{t.rekordbox.comment, t.serato.comment};
            { edits.push_back(e); owner.push_back(&t); }
        }
        if (!edits.empty()) {
            tell("Writing to rekordbox", 0, edits.size());
            try {
                auto res = rekordbox.write(backup(), edits, [&](size_t n) { written = done + n; tell("Writing to rekordbox", n, edits.size()); return !stop(); });
                for (size_t i = 0; i < res.size(); i++) {
                    owner[i]->wrote_rekordbox = res[i].changed;
                    if (!res[i].error.empty()) rep.problems.push_back({owner[i]->file, owner[i]->error = res[i].error});
                    if (!res[i].changed || !o.written) continue;
                    TrackView v = view(*owner[i]);
                    for (int k = 0; k < serato::kSlots; k++) if (v.to_rekordbox >> k & 1) v.rekordbox[size_t(k)] = owner[i]->plan[k].want.rekordbox;
                    v.to_rekordbox = 0;
                    if (v.copy_comment) v.rekordbox_comment = v.comment;
                    v.copy_comment = false;
                    o.written(v);
                }
            } catch (const std::exception& e) { if (!stop()) rep.rekordbox_problem = e.what(); }
        }
    }
    step("before remembering");

    // 4. Read back what was written, and remember only what both programs really hold.
    tell("Checking", 0, 0);
    std::vector<Track*> again, rb_again;
    std::vector<fs::path> rb_files;
    for (auto& t : tracks) {
        if (t.wrote_serato) {
            std::error_code x;
            fs::directory_entry now(long_path(t.file), x);
            if (!x && now.exists(x)) t.at = stamp(now);
            t.serato = serato.read({t.file})[0];
            if (!t.serato.problem.empty()) { t.usable = false; rep.problems.push_back({t.file, t.error = t.serato.problem}); }
            again.push_back(&t);
        }
        if (t.wrote_rekordbox) { rb_again.push_back(&t); rb_files.push_back(t.file); }
    }
    if (!rb_again.empty()) {
        try {
            auto now = rekordbox.read(rb_files);
            for (size_t i = 0; i < now.size(); i++) rb_again[i]->rekordbox = now[i];
        } catch (const std::exception& e) {
            rep.rekordbox_problem = e.what();
            for (Track* t : rb_again) t->usable = false;
        }
    }

    std::vector<std::pair<std::string, Db::Args>> sql;
    const std::string now = utc_now(false);
    for (auto& t : tracks) {
        if (!t.usable) continue;
        Slots s = t.wrote_serato ? slots_of(t.serato.cues) : t.s, r = t.wrote_rekordbox ? slots_of(t.rekordbox.cues) : t.r;
        if (t.wrote_rekordbox && t.comment && t.same_comment()) rep.comments++;
        if (!t.serato.comment.empty() && t.same_comment() && t.copied != t.serato.comment) sql.push_back({"INSERT OR REPLACE INTO comments VALUES (?,?,?)", {t.key, t.rekordbox.id, t.serato.comment}});
        bool any = false;
        for (int i = 0; i < serato::kSlots; i++) {
            auto& p = t.plan[i];
            if (p.blocked) continue;
            if (t.wrote_serato && t.write_s(i) && s[i] == p.want.serato) { rep.to_serato++; rep.put_back += t.put_back[i]; }
            if (t.wrote_rekordbox && t.write_r(i) && r[i] == p.want.rekordbox) rep.to_rekordbox++;
            if (s[i] != p.want.serato || r[i] != p.want.rekordbox) { any |= t.agreed[i].has_value(); continue; } // not done yet: the next sync plans it again
            if (p.conflict) {
                rep.conflicts++;
                sql.push_back({"INSERT INTO conflicts (time, path, key, slot, serato, rekordbox, winner, offset) VALUES (?,?,?,?,?,?,?,?)",
                               {now, utf8(t.file), t.key, num(i), pack(t.s[i]), pack(t.r[i]), num(int(o.primary)), num(t.serato.offset)}});
            }
            if (t.by_choice[i]) unchoose.push_back({t.key, i});
            std::optional<Agreed> a;
            if (s[i] || r[i]) a = Agreed{s[i], r[i]};
            any |= a.has_value();
            bool stale = ids.count(t.key) && ids[t.key] != t.rekordbox.id;
            if (a == t.agreed[i] && !stale) continue;
            if (a) sql.push_back({"INSERT OR REPLACE INTO agreed VALUES (?,?,?,?)", {t.key, num(i), pack(a->serato), pack(a->rekordbox)}});
            else sql.push_back({"DELETE FROM agreed WHERE key=? AND slot=?", {t.key, num(i)}});
        }
        if (any && (!ids.count(t.key) || ids[t.key] != t.rekordbox.id)) {
            // Pads that are not settled must not keep an agreement made with the old rekordbox entry.
            if (ids.count(t.key)) sql.insert(sql.begin(), {"DELETE FROM agreed WHERE key=?", {t.key}});
            sql.push_back({"INSERT OR REPLACE INTO tracks VALUES (?,?)", {t.key, t.rekordbox.id}});
        }
    }
    for (auto& [k, i] : unwatch) sql.push_back({"DELETE FROM watched WHERE key=? AND slot=?", {k, num(i)}});
    for (auto& [k, i] : unchoose) sql.push_back({"DELETE FROM chosen WHERE key=? AND slot=?", {k, num(i)}});
    if (snap) {
        rep.snapshot = snap->folder();
        sql.push_back({"INSERT INTO history (time, folder, snapshot, to_serato, to_rekordbox, conflicts, problems, comments) VALUES (?,?,?,?,?,?,?,?)",
                       {now, utf8(folder), utf8(rep.snapshot), num(rep.to_serato), num(rep.to_rekordbox), num(rep.conflicts), num(int64_t(rep.problems.size())), num(rep.comments)}});
    }
    if (!sql.empty() || !again.empty()) {
        Transaction x(db_);
        remember(again);
        for (auto& [q, a] : sql) db_.exec(q, a);
        x.commit();
    }
    finished = true;
    show();
    snap.reset();
    if (!rep.snapshot.empty()) prune_snapshots(data_ / "snapshots");
    return rep;
}

Snapshot::Restored Engine::restore(const fs::path& folder) {
    Snapshot from = Snapshot::open(folder);
    if (!from.db().query("SELECT 1 FROM rekordbox").empty() && process_running(rekordbox_exe)) throw std::runtime_error("rekordbox is open. Close it, then try again");
    std::vector<Db::Row> pads;
    if (!from.db().columns("agreed").empty()) pads = from.db().query("SELECT path, slot, serato, rekordbox FROM agreed");
    std::vector<Db::Row> comments;
    if (!from.db().columns("comments").empty()) comments = from.db().query("SELECT path, content_id, comment FROM comments");
    Snapshot undo = Snapshot::create(data_ / "snapshots");
    undo.db().exec("CREATE TABLE agreed (path TEXT, slot INTEGER, serato TEXT, rekordbox TEXT)");
    undo.db().exec("CREATE TABLE comments (path TEXT, content_id TEXT, comment TEXT)");
    {
        Transaction x(undo.db());
        for (auto& c : comments) {
            auto a = db_.query("SELECT comment FROM comments WHERE key=? AND content_id=?", {path_key(from_utf8(*c[0])), c[1]});
            undo.db().exec("INSERT INTO comments VALUES (?,?,?)", {c[0], c[1], a.empty() ? Text{} : a[0][0]});
        }
        for (auto& p : pads) {
            auto a = db_.query("SELECT serato, rekordbox FROM agreed WHERE key=? AND slot=?", {path_key(from_utf8(*p[0])), p[1]});
            undo.db().exec("INSERT INTO agreed VALUES (?,?,?,?)", {p[0], p[1], a.empty() ? Text{} : a[0][0], a.empty() ? Text{} : a[0][1]});
        }
        x.commit();
    }
    // Forget first. If this is interrupted, the next sync combines cues instead of deleting any.
    {
        Transaction x(db_);
        for (auto& p : pads)
            for (const char* t : {"agreed", "watched", "chosen"}) db_.exec(std::string("DELETE FROM ") + t + " WHERE key=? AND slot=?", {path_key(from_utf8(*p[0])), p[1]});
        for (auto& c : comments) db_.exec("DELETE FROM comments WHERE key=?", {path_key(from_utf8(*c[0]))});
        x.commit();
    }
    auto r = from.restore(undo);
    if (r.files || r.cues_only || r.database) {
        auto h = db_.query("SELECT folder FROM history WHERE snapshot=?", {utf8(folder)});
        db_.exec("INSERT INTO history (time, folder, snapshot, to_serato, to_rekordbox, conflicts, problems, restored) VALUES (?,?,?,?,?,0,?,1)",
                 {utc_now(false), h.empty() ? "" : h[0][0], utf8(undo.folder()), num(r.files + r.cues_only), num(r.database), num(int64_t(r.problems.size()))});
    }
    if (r.problems.empty()) {
        Transaction x(db_);
        for (auto& p : pads) if (p[2] && p[3]) db_.exec("INSERT OR REPLACE INTO agreed VALUES (?,?,?,?)", {path_key(from_utf8(*p[0])), p[1], p[2], p[3]});
        for (auto& c : comments) if (c[2]) db_.exec("INSERT OR REPLACE INTO comments VALUES (?,?,?)", {path_key(from_utf8(*c[0])), c[1], c[2]});
        x.commit();
    }
    return r;
}

std::vector<Conflict> Engine::conflicts() const {
    std::vector<Conflict> v;
    // Only the latest one of a pad can still be switched.
    for (auto& r : db_.query("SELECT c.id, c.time, c.path, c.slot, c.serato, c.rekordbox, c.winner, f.title, f.artist, h.key FROM conflicts c LEFT JOIN files f ON f.key=c.key "
                             "LEFT JOIN chosen h ON h.key=c.key AND h.slot=c.slot WHERE c.id IN (SELECT MAX(id) FROM conflicts GROUP BY key, slot) ORDER BY c.id DESC")) {
        int i = std::stoi(*r[3]);
        fs::path file = from_utf8(*r[2]);
        v.push_back({std::stoll(*r[0]), *r[1], file, i, unpack(r[4], i), unpack(r[5], i), Side(std::stoi(*r[6])), r[7] && !r[7]->empty() ? *r[7] : utf8(file.stem()), r[8].value_or(""), r[9].has_value()});
    }
    return v;
}

void Engine::switch_conflict(int64_t id) {
    auto q = db_.query("SELECT key, slot, serato, rekordbox, winner, offset FROM conflicts WHERE id=?", {num(id)});
    if (q.empty()) throw std::runtime_error("that conflict is no longer listed");
    auto& r = q[0];
    const int slot = std::stoi(*r[1]), offset = std::stoi(*r[5]);
    const Side now = Side(std::stoi(*r[4])) == Side::serato ? Side::rekordbox : Side::serato;
    // What both programs hold now: noted with an earlier choice, or else what the last sync left.
    auto a = db_.query("SELECT seen_serato, seen_rekordbox FROM chosen WHERE key=? AND slot=?", {r[0], r[1]});
    if (a.empty()) a = db_.query("SELECT serato, rekordbox FROM agreed WHERE key=? AND slot=?", {r[0], r[1]});
    Transaction x(db_);
    set_choice(*r[0], slot, unpack(r[2], slot), unpack(r[3], slot), offset, now, a.empty() ? Text{} : a[0][0], a.empty() ? Text{} : a[0][1]);
    db_.exec("UPDATE conflicts SET winner=? WHERE id=?", {num(int(now)), num(id)});
    x.commit();
}

void Engine::set_choice(const std::string& key, int slot, MaybeCue s, MaybeCue k, int offset, Side winner, const Text& seen_s, const Text& seen_r) {
    if (winner == Side::rekordbox) s = k ? MaybeCue(to_serato(*k, s, offset)) : std::nullopt;
    else k = s ? MaybeCue(to_rekordbox(*s, k, offset)) : std::nullopt;
    db_.exec("INSERT OR REPLACE INTO chosen VALUES (?,?,?,?,?,?)", {key, num(slot), pack(s), pack(k), seen_s, seen_r});
}

void Engine::choose(const fs::path& file, int slot, const MaybeCue& s, const MaybeCue& r, Side winner) {
    const std::string key = path_key(file);
    auto f = db_.query("SELECT offset FROM files WHERE key=?", {key});
    if (f.empty()) throw std::runtime_error("that track has changed. Check the folder again");
    const int offset = std::stoi(*f[0][0]);
    Transaction x(db_);
    db_.exec("INSERT INTO conflicts (time, path, key, slot, serato, rekordbox, winner, offset) VALUES (?,?,?,?,?,?,?,?)",
             {utc_now(false), utf8(file), key, num(slot), pack(s), pack(r), num(int(winner)), num(offset)});
    set_choice(key, slot, s, r, offset, winner, pack(s), pack(r));
    x.commit();
}
void Engine::clear_conflicts() { db_.exec("DELETE FROM conflicts WHERE NOT EXISTS (SELECT 1 FROM chosen h WHERE h.key=conflicts.key AND h.slot=conflicts.slot)"); }

// The drive, however Windows names it at the moment.
static std::optional<uint32_t> volume_of(const fs::path& p) {
    DWORD id = 0;
    fs::path root = p.root_path();
    if (root.empty() || !GetVolumeInformationW(root.c_str(), nullptr, 0, &id, nullptr, nullptr, nullptr, 0)) return {};
    return id;
}
std::vector<SyncedFolder> Engine::folders() const {
    std::vector<SyncedFolder> v;
    for (auto& r : db_.query("SELECT id, folder, volume, synced, waiting FROM folders ORDER BY id")) {
        SyncedFolder f{std::stoll(*r[0]), from_utf8(*r[1]), r[3].value_or(""), r[4] == "1"};
        std::error_code e;
        f.there = fs::is_directory(long_path(f.folder), e);
        if (!f.there && r[2]) {
            const DWORD drives = GetLogicalDrives();
            for (wchar_t c = L'A'; c <= L'Z' && f.moved_to.empty(); c++) {
                if (!(drives >> (c - L'A') & 1)) continue;
                fs::path p = fs::path(std::wstring{c, L':', L'\\'}) / f.folder.relative_path();
                if (auto id = volume_of(p); id && num(*id) == *r[2] && fs::is_directory(long_path(p), e)) f.moved_to = p;
            }
        }
        v.push_back(std::move(f));
    }
    return v;
}
void Engine::check_new_folder(const fs::path& folder) const {
    std::error_code e;
    if (!fs::is_directory(long_path(folder), e)) throw std::runtime_error("that folder is not there");
    const std::string key = path_key(folder), in = key.back() == '\\' ? key : key + "\\";
    for (auto& r : db_.query("SELECT key, folder FROM folders")) {
        const std::string other = r[0]->back() == '\\' ? *r[0] : *r[0] + "\\";
        if (other == in) throw std::runtime_error("you already added this folder");
        if (in.rfind(other, 0) == 0) throw std::runtime_error("this folder is already part of " + *r[1]);
        if (other.rfind(in, 0) == 0) throw std::runtime_error("you already added " + *r[1] + ", which is inside this folder. Remove it first");
    }
}
int64_t Engine::add_folder(const fs::path& folder) {
    check_new_folder(folder);
    const std::string key = path_key(folder);
    auto id = volume_of(fs::absolute(folder));
    db_.exec("INSERT INTO folders (folder, key, volume) VALUES (?,?,?)", {utf8(fs::absolute(folder).lexically_normal()), key, id ? Text(num(*id)) : Text{}});
    return std::stoll(*db_.query("SELECT last_insert_rowid()")[0][0]);
}
void Engine::remove_folder(int64_t id) { db_.exec("DELETE FROM folders WHERE id=?", {num(id)}); }
void Engine::mark_synced(int64_t id, bool waiting) { db_.exec("UPDATE folders SET synced=?, waiting=? WHERE id=?", {utc_now(false), num(waiting), num(id)}); }
void Engine::move_folder(int64_t id, const fs::path& to) {
    auto r = db_.query("SELECT folder, key FROM folders WHERE id=?", {num(id)});
    if (r.empty()) return;
    const std::string old_key = *r[0][1], new_key = path_key(to), old_path = *r[0][0], new_path = utf8(fs::absolute(to).lexically_normal());
    Transaction x(db_);
    for (const char* t : {"files", "agreed", "watched", "chosen", "tracks", "conflicts", "comments"})
        db_.exec(std::string("UPDATE OR REPLACE ") + t + " SET key=? || substr(key, length(?)+1) WHERE substr(key, 1, length(?))=?", {new_key, old_key, old_key, old_key});
    db_.exec("UPDATE conflicts SET path=? || substr(path, length(?)+1) WHERE substr(path, 1, length(?))=?", {new_path, old_path, old_path, old_path});
    db_.exec("UPDATE folders SET folder=?, key=? WHERE id=?", {new_path, new_key, num(id)});
    x.commit();
}

std::vector<HistoryItem> Engine::history() const {
    std::vector<HistoryItem> v;
    for (auto& r : db_.query("SELECT time, folder, snapshot, to_serato, to_rekordbox, conflicts, problems, restored, comments FROM history ORDER BY id DESC LIMIT 200")) {
        std::error_code e;
        fs::path snap = from_utf8(*r[2]);
        v.push_back({*r[0], from_utf8(r[1].value_or("")), snap, std::stoi(*r[3]), std::stoi(*r[4]), std::stoi(*r[5]), std::stoi(*r[6]), r[7] == "1", fs::exists(snap / "snapshot.db", e), std::stoi(r[8].value_or("0"))});
    }
    return v;
}

void Engine::forget(const fs::path& file) {
    Transaction x(db_);
    for (const char* t : {"agreed", "watched", "chosen", "tracks", "comments"}) db_.exec(std::string("DELETE FROM ") + t + " WHERE key=?", {path_key(file)});
    x.commit();
}

} // namespace djsync
