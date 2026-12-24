#include "core/journal.hpp"
#include <Windows.h>
#include <algorithm>
#include <set>

namespace djsync {
namespace fs = std::filesystem;

static Bytes to_bytes(const std::string& s) { return {s.begin(), s.end()}; }

static void put_be64(Bytes& b, uint64_t v) { put_be32(b, uint32_t(v >> 32)); put_be32(b, uint32_t(v)); }
static Bytes pack(const std::vector<Splice>& v) {
    Bytes b;
    for (auto& s : v) { put_be64(b, s.at); put_be64(b, s.remove); put_be64(b, s.insert.size()); put(b, View(s.insert)); }
    return b;
}
static std::vector<Splice> unpack(const Bytes& b) {
    std::vector<Splice> v;
    Reader r(b);
    while (r.left()) {
        Splice s;
        s.at = r.be64();
        s.remove = r.be64();
        View d = r.take(size_t(r.be64()));
        s.insert.assign(d.begin(), d.end());
        v.push_back(std::move(s));
    }
    return v;
}
static Sha sha_from_hex(const std::string& h) {
    Sha s{};
    if (h.size() != 64) throw std::runtime_error("the backup is damaged");
    for (size_t i = 0; i < 32; i++) s[i] = uint8_t(std::stoi(h.substr(i * 2, 2), nullptr, 16));
    return s;
}

Snapshot Snapshot::create(const fs::path& root) {
    fs::create_directories(root);
    std::string name = utc_now(true).substr(0, 23);
    std::replace(name.begin(), name.end(), ':', '-');
    fs::path dir = root / name;
    for (int i = 2; !fs::create_directory(dir); i++) dir = root / (name + "_" + std::to_string(i));
    Db d = Db::open_own(dir / "snapshot.db");
    d.exec("BEGIN");
    d.exec("CREATE TABLE files (id INTEGER PRIMARY KEY, path TEXT, done INTEGER, before TEXT, after TEXT, has1 INTEGER, has2 INTEGER, new1 INTEGER, new2 INTEGER, "
           "undo BLOB, old_markers1 BLOB, old_markers2 BLOB, new_markers1 BLOB, new_markers2 BLOB)");
    d.exec("CREATE TABLE rekordbox (path TEXT, done INTEGER, before TEXT, after TEXT)");
    d.exec("CREATE TABLE old_comments (content_id TEXT, old TEXT, new TEXT)"); // missing in the backups of DJSync 0.1.3 and older
    d.exec("CREATE TABLE old_cues (content_id TEXT, slot INTEGER, ms INTEGER, color INTEGER, name TEXT)"); // ms NULL: the pad was empty
    step("backup half made");
    d.exec("COMMIT");
    return Snapshot(dir, std::move(d));
}

Snapshot Snapshot::open(const fs::path& folder) {
    if (!fs::exists(folder / "snapshot.db")) throw std::runtime_error("this backup is missing its contents");
    return Snapshot(folder, Db::open_own(folder / "snapshot.db"));
}

std::optional<FileChange> Snapshot::write_tags(const fs::path& file, const serato::MarkerTags& want) {
    std::string id;
    auto c = djsync::write_tags(file, want, [&](const FileChange& f) {
        auto flag = [](const std::optional<Bytes>& b) { return std::string(b ? "1" : "0"); };
        db_.exec("INSERT INTO files (path, done, before, after, has1, has2, new1, new2, undo, old_markers1, old_markers2, new_markers1, new_markers2) VALUES (?,0,?,?,?,?,?,?,?,?,?,?,?)",
                 {utf8(fs::absolute(f.path)), hex(f.before), hex(f.after), flag(f.old_tags.markers1), flag(f.old_tags.markers2), flag(f.new_tags.markers1), flag(f.new_tags.markers2)},
                 {pack(f.undo), f.old_tags.markers1.value_or(Bytes{}), f.old_tags.markers2.value_or(Bytes{}), f.new_tags.markers1.value_or(Bytes{}), f.new_tags.markers2.value_or(Bytes{})});
        id = *db_.query("SELECT last_insert_rowid()")[0][0];
    });
    if (c) db_.exec("UPDATE files SET done=1 WHERE id=?", {id});
    return c;
}

// A virus scanner or a helper of rekordbox may hold the database for a moment, above all right after rekordbox closed.
template <class F>
static void patiently(F f) {
    for (int tries = 10;; tries--) {
        try { return f(); } catch (const FileError& e) { if (!tries || !e.in_use()) throw; }
        Sleep(300);
    }
}

std::vector<RbResult> Snapshot::write_rekordbox(const fs::path& db, const std::vector<RbTrackEdit>& tracks, const Tick& tick) {
    if (process_running(rekordbox_exe)) throw std::runtime_error("rekordbox is open. Close it, then try again");
    std::string before;
    fs::path backup = dir_ / "rekordbox", work = dir_ / "work";
    fs::create_directory(backup);
    fs::remove_all(work);
    fs::create_directory(work);
    struct Cleanup { const fs::path& w; ~Cleanup() { std::error_code e; fs::remove_all(w, e); } } clean{work};
    patiently([&] {
        before = database_state(db);
        copy_database(db, backup);
        copy_database(db, work);
    });
    if (database_state(backup / db.filename()) != before || database_state(work / db.filename()) != before) throw std::runtime_error("the rekordbox database changed while it was being backed up. Try again");
    std::vector<Db::Args> old, comments;
    {
        // Opens a second copy, since opening the backup itself could change it.
        Db d = Db::open_rekordbox(work / db.filename());
        for (auto& t : tracks) {
            if (t.comment) comments.push_back({t.content_id, t.comment->was, t.comment->to});
            for (auto& e : t.edits) {
                auto r = d.query("SELECT InMsec, ColorTableIndex, Comment FROM djmdCue WHERE ContentID=? AND Kind=? AND rb_local_deleted=0", {t.content_id, std::to_string(kind_of_slot(e.slot))});
                Db::Args a{t.content_id, std::to_string(e.slot), {}, {}, {}};
                if (!r.empty()) { a[2] = r[0][0]; a[3] = r[0][1]; a[4] = r[0][2]; }
                old.push_back(a);
            }
        }
    }
    auto result = apply_to_copy(work / db.filename(), tracks, tick);
    if (std::none_of(result.begin(), result.end(), [](auto& r) { return r.any(); })) return result;
    // Tracks that were skipped have nothing to restore.
    std::set<std::string> changed, commented;
    for (auto& t : result) { if (t.changed > 0) changed.insert(t.content_id); if (t.comment) commented.insert(t.content_id); }
    db_.exec("BEGIN"); // an error leaves this open, and closing the backup then drops it
    for (auto& a : old) if (changed.count(*a[0])) db_.exec("INSERT INTO old_cues VALUES (?,?,?,?,?)", a);
    for (auto& a : comments) if (commented.count(*a[0])) db_.exec("INSERT INTO old_comments VALUES (?,?,?)", a);
    db_.exec("COMMIT");
    db_.exec("INSERT INTO rekordbox VALUES (?,0,?,?)", {utf8(fs::absolute(db)), before, database_state(work / db.filename())});
    step("database recorded");
    patiently([&] { swap_database(db, work / db.filename(), before); });
    db_.exec("UPDATE rekordbox SET done=1");
    return result;
}

Snapshot::Restored Snapshot::restore(Snapshot& undo) const {
    Restored out;
    // Latest first, in case one file was changed twice.
    for (auto& r : db_.query("SELECT path, before, after, has1, has2, new1, new2, undo, old_markers1, old_markers2, new_markers1, new_markers2 FROM files ORDER BY id DESC")) {
        fs::path p = from_utf8(*r[0]);
        try {
            FileChange c;
            c.path = p;
            c.before = sha_from_hex(*r[1]);
            c.after = sha_from_hex(*r[2]);
            c.undo = unpack(to_bytes(r[7].value_or("")));
            auto tag = [&](int has, int data) { return r[has] == "1" ? std::optional<Bytes>(to_bytes(r[data].value_or(""))) : std::nullopt; };
            c.old_tags = {tag(3, 8), tag(4, 9)};
            c.new_tags = {tag(5, 10), tag(6, 11)};
            Sha now = hash_file(p);
            if (now == c.before) { out.unchanged++; continue; }
            if (now == c.after) {
                std::string id;
                undo_change(c, [&](const FileChange& f) {
                    auto flag = [](const std::optional<Bytes>& b) { return std::string(b ? "1" : "0"); };
                    undo.db_.exec("INSERT INTO files (path, done, before, after, has1, has2, new1, new2, undo, old_markers1, old_markers2, new_markers1, new_markers2) VALUES (?,0,?,?,?,?,?,?,?,?,?,?,?)",
                                  {utf8(f.path), hex(f.before), hex(f.after), flag(f.old_tags.markers1), flag(f.old_tags.markers2), flag(f.new_tags.markers1), flag(f.new_tags.markers2)},
                                  {pack(f.undo), f.old_tags.markers1.value_or(Bytes{}), f.old_tags.markers2.value_or(Bytes{}), f.new_tags.markers1.value_or(Bytes{}), f.new_tags.markers2.value_or(Bytes{})});
                    id = *undo.db_.query("SELECT last_insert_rowid()")[0][0];
                });
                undo.db_.exec("UPDATE files SET done=1 WHERE id=?", {id});
                out.files++;
            } else {
                // Something else changed the file since. Keep that, and put back only the cue tags.
                if (undo.write_tags(p, c.old_tags)) out.cues_only++;
                else out.unchanged++;
            }
        } catch (const std::exception& e) { out.problems.push_back(utf8(p.filename()) + ": " + e.what()); }
    }
    for (auto& r : db_.query("SELECT path, before, after FROM rekordbox")) {
        fs::path db = from_utf8(*r[0]);
        try {
            std::string now = database_state(db);
            if (now == *r[1]) continue;
            if (now == *r[2]) {
                fs::path keep = undo.dir_ / "rekordbox";
                fs::create_directory(keep);
                copy_database(db, keep);
                undo.db_.exec("INSERT INTO rekordbox VALUES (?,0,?,?)", {*r[0], now, *r[1]});
                patiently([&] { swap_database(db, dir_ / "rekordbox" / db.filename(), now); });
                undo.db_.exec("UPDATE rekordbox SET done=1");
            } else {
                // rekordbox has been used since. Putting the old database back would lose that work, so restore only the cues and comments.
                std::vector<RbTrackEdit> edits;
                for (auto& q : db_.query("SELECT content_id, slot, ms, color, name FROM old_cues ORDER BY content_id")) {
                    if (edits.empty() || edits.back().content_id != *q[0]) edits.push_back({*q[0], {}, {}});
                    RbEdit e{std::stoi(*q[1]), {}};
                    if (q[2]) e.to = RbValue{std::stoll(*q[2]), q[3] && *q[3] != "0" ? std::optional<int>(std::stoi(*q[3])) : std::nullopt, q[4].value_or("")};
                    edits.back().edits.push_back(e);
                }
                // A comment typed since then stays.
                if (!db_.columns("old_comments").empty())
                    for (auto& q : db_.query("SELECT content_id, old, new FROM old_comments")) {
                        auto it = std::find_if(edits.begin(), edits.end(), [&](auto& e) { return e.content_id == *q[0]; });
                        if (it == edits.end()) it = edits.insert(it, RbTrackEdit{*q[0], {}, {}});
                        it->comment = RbComment{*q[2], *q[1]};
                    }
                for (auto& t : undo.write_rekordbox(db, edits))
                    if (!t.error.empty()) out.problems.push_back("rekordbox track " + t.content_id + ": " + t.error);
            }
            out.database = true;
        } catch (const std::exception& e) { out.problems.push_back(std::string("rekordbox: ") + e.what()); }
    }
    return out;
}

// One interrupted replacement. `was` and `now` are the states before and after it. True once nothing is left to do.
template <class State, class Sound>
static bool settle(const fs::path& p, const std::string& was, const std::string& now, State state, Sound sound) {
    fs::path old = p, tmp = p;
    old += kOldSuffix;
    tmp += kTempSuffix;
    std::error_code e;
    const bool have = fs::exists(long_path(p), e), kept = fs::exists(long_path(old), e);
    if (!have && !kept) return !fs::exists(long_path(tmp), e) && fs::exists(long_path(p.parent_path()), e); // the drive may be unplugged
    if (kept) {
        std::string s = have ? state(p) : "";
        if (!have || (s != now && s != was && !sound(p, old))) {
            if (state(old) != was) return false;
            put_back(p, old);
        } else remove_quietly(old);
    }
    remove_quietly(tmp); // never the only copy: the target exists here
    return true;
}

std::vector<std::string> recover(const fs::path& root) {
    std::vector<std::string> out;
    std::vector<fs::path> unfinished;
    for (auto& dir : list_snapshots(root)) {
        std::error_code e;
        fs::remove_all(dir / "work", e);
        try {
            Snapshot s = Snapshot::open(dir);
            // Its last table is made before anything is written. Without it, DJSync ended while making this backup, and it holds nothing.
            if (s.db().query("SELECT 1 FROM sqlite_master WHERE name='old_cues'").empty()) { unfinished.push_back(dir); continue; }
            auto each = [&](const char* table, auto state, auto sound) {
                for (auto& r : s.db().query(std::string("SELECT rowid, path, before, after FROM ") + table + " WHERE done=0")) {
                    fs::path p = from_utf8(*r[1]);
                    try {
                        if (settle(p, *r[2], *r[3], state, sound)) s.db().exec(std::string("UPDATE ") + table + " SET done=1 WHERE rowid=?", {r[0]});
                        else out.push_back(utf8(p) + " was left unfinished by an interrupted sync and could not be repaired. Both copies were kept");
                    } catch (const std::exception& x) { out.push_back(utf8(p.filename()) + ": " + x.what()); }
                }
            };
            each("files", [](const fs::path& p) { return hex(hash_file(p)); },
                 // Another program changed the new file since. It is fine if the audio is intact.
                 [](const fs::path& p, const fs::path& old) { try { return fingerprint(p).audio == fingerprint(old).audio; } catch (...) { return false; } });
            each("rekordbox", [](const fs::path& p) { return database_state(p); },
                 // rekordbox has used the new database since. Check a copy, so nothing is created beside the real one.
                 [&](const fs::path& p, const fs::path&) {
                     fs::path w = dir / "work";
                     bool good = false;
                     try {
                         fs::create_directory(w);
                         copy_database(p, w, true);
                         good = Db::open_rekordbox(w / p.filename(), true).query("PRAGMA integrity_check")[0][0] == "ok";
                     } catch (...) {}
                     std::error_code x;
                     fs::remove_all(w, x);
                     return good;
                 });
        } catch (const std::exception& x) { out.push_back("backup " + utf8(dir.filename()) + ": " + x.what()); }
    }
    for (auto& dir : unfinished) {
        std::error_code e;
        for (const char* f : {"snapshot.db-journal", "snapshot.db-wal", "snapshot.db-shm", "snapshot.db"}) fs::remove(dir / f, e);
        fs::remove(dir, e); // stays if there is anything else in it
    }
    return out;
}

std::vector<fs::path> list_snapshots(const fs::path& root) {
    std::vector<fs::path> v;
    if (fs::exists(root))
        for (auto& e : fs::directory_iterator(root))
            if (e.is_directory() && fs::exists(e.path() / "snapshot.db")) v.push_back(e.path());
    std::sort(v.begin(), v.end());
    return v;
}

void prune_snapshots(const fs::path& root, int keep) {
    auto v = list_snapshots(root);
    for (size_t i = 0; i + size_t(keep) < v.size(); i++) fs::remove_all(v[i]);
}

} // namespace djsync
