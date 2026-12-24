#include "core/engine.hpp"
#include "core/locate.hpp"
#include "core/mpeg.hpp"
#include "core/rekordbox.hpp"
#include "core/serato.hpp"
#include "core/tagfile.hpp"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <set>

using namespace djsync;
namespace fs = std::filesystem;

static std::string u8(const std::wstring& w) {
    auto s = fs::path(w).u8string();
    return {s.begin(), s.end()};
}
static std::string hex(View v, size_t max = 64) {
    std::string s;
    char b[4];
    for (size_t i = 0; i < v.size() && i < max; i++) { snprintf(b, sizeof b, "%02x ", v[i]); s += b; }
    return s;
}

static int dump_file(const fs::path& p) {
    printf("%s\n", u8(p.filename().wstring()).c_str());
    SeratoTags t = read_serato_tags(p);
    printf("  container %s  id3 %s\n  tags:", t.container.c_str(), t.id3_version.empty() ? "-" : t.id3_version.c_str());
    for (auto& n : t.names) printf(" [%s]", n.c_str());
    printf("\n");
    for (auto& n : t.notes) printf("  note: %s\n", n.c_str());
    if (t.container == "mp3") {
        MpegInfo m = read_mpeg_info(p, t.audio_offset);
        printf("  mpeg %d.%d %d Hz %d kbit/s  tag '%s' encoder '%s' crc %04x/%04x delay %d  case %s\n", m.version / 10, m.version % 10,
               m.sample_rate, m.bitrate, m.info_tag.c_str(), m.encoder.c_str(), m.crc_stored, m.crc_calc, m.enc_delay, to_string(m.timing));
    }
    if (t.markers1) {
        printf("  Markers_ %zu bytes, starts %s\n", t.markers1->size(), hex(*t.markers1, 28).c_str());
        try {
            auto m = t.container == "m4a" ? serato::parse_markers1_mp4(*t.markers1) : serato::parse_markers1(*t.markers1);
            for (size_t i = 0; i < m.markers.size(); i++)
                if (m.markers[i].start || m.markers[i].type != (i < 5 ? 0 : 3))
                    printf("    #%zu type %d start %d end %d rgb %06x lock %d\n", i, m.markers[i].type, m.markers[i].start ? int(*m.markers[i].start) : -1,
                           m.markers[i].end ? int(*m.markers[i].end) : -1, m.markers[i].rgb, m.markers[i].locked);
        } catch (const std::exception& e) { printf("    not decoded: %s\n", e.what()); }
    }
    if (t.markers2) {
        auto m = serato::parse_markers2(*t.markers2);
        printf("  Markers2 %zu bytes, base64 %zu, tail %s\n", m.tag_size, m.text.size(), hex(m.tail).c_str());
        for (auto& e : m.entries) printf("    %-8s %s\n", e.type.c_str(), hex(e.data, 40).c_str());
        for (auto& c : m.cues()) printf("    cue %d  %d ms  #%06x  \"%s\"%s\n", c.index + 1, c.ms, c.rgb, c.name.c_str(), c.loop_end ? "  with loop" : "");
        for (auto& l : m.loops()) printf("    loop %d  %d-%d ms  #%08x lock %d \"%s\"\n", l.index + 1, l.start, l.end, l.argb, l.locked, l.name.c_str());
    }
    return 0;
}

// Reads every audio file under a folder and reports counts only: no names, so the output can be shared.
static int survey(const fs::path& root) {
    std::map<std::string, int> n;
    std::map<std::string, std::string> example;
    std::set<uint32_t> cue_colors;
    int max_index = -1;
    for (auto& e : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied)) {
        if (!e.is_regular_file()) continue;
        std::wstring x = e.path().extension().wstring();
        std::transform(x.begin(), x.end(), x.begin(), ::towlower);
        if (x != L".mp3" && x != L".wav" && x != L".aif" && x != L".aiff" && x != L".flac" && x != L".m4a") continue;
        auto count = [&](const std::string& k) { if (!n[k]++) example[k] = u8(e.path().wstring()); };
        std::string c = "?";
        try {
            SeratoTags t = read_serato_tags(e.path());
            c = t.container + " ";
            count(c + "files");
            for (auto& o : t.notes) count(c + "note: " + o);
            for (auto& o : t.names) count(c + "has " + o);
            if (c == "mp3 ") {
                MpegInfo m = read_mpeg_info(e.path(), t.audio_offset);
                count(c + "timing " + to_string(m.timing) + " / " + (m.info_tag.empty() ? "none" : m.info_tag));
            }
            std::map<int, int32_t> new_ms;
            std::map<int, uint32_t> new_rgb;
            if (t.markers2) {
                auto m = serato::parse_markers2(*t.markers2);
                for (auto& k : m.entries) count(c + "entry " + k.type);
                count(c + "Markers2 tail " + hex(m.tail));
                Bytes again = serato::encode_markers2(m);
                count(c + (again == *t.markers2 ? "Markers2 round trip exact" : "Markers2 round trip DIFFERS"));
                for (auto& q : m.cues()) {
                    cue_colors.insert(q.rgb);
                    max_index = std::max<int>(max_index, q.index);
                    new_ms[q.index] = q.ms;
                    new_rgb[q.index] = q.rgb;
                    if (!q.name.empty()) count(c + "named cues");
                }
                if (!new_ms.empty()) count(c + "files with cues");
            }
            if (t.markers1) {
                auto m = c == "m4a " ? serato::parse_markers1_mp4(*t.markers1) : serato::parse_markers1(*t.markers1);
                count(c + "Markers_ entries " + std::to_string(m.markers.size()));
                for (int i = 0; i < 5 && i < int(m.markers.size()); i++) {
                    auto& k = m.markers[i];
                    bool a = k.start.has_value(), b = new_ms.count(i) != 0;
                    if (!a && !b) continue;
                    if (a != b) count(c + (a ? "slot only in Markers_" : "slot only in Markers2"));
                    else count(c + "slot in both, ms diff " + std::to_string(int(*k.start) - int(new_ms[i])) + (k.rgb == new_rgb[i] ? ", same color" : ", other color"));
                }
            }
        } catch (const std::exception& x2) { count(c + "ERROR " + x2.what()); }
    }
    for (auto& [k, v] : n) printf("%6d  %s\n", v, k.c_str());
    printf("highest cue index %d; cue colors:", max_index);
    for (uint32_t c : cue_colors) printf(" %06x", c);
    printf("\n");
    for (auto& [k, v] : example)
        if (k.find("ERROR") != k.npos || k.find("DIFFERS") != k.npos || k.find("note") != k.npos) fprintf(stderr, "example of '%s': %s\n", k.c_str(), v.c_str());
    return 0;
}

static int rb_schema(const fs::path& p) {
    Db d = Db::open_rekordbox(p);
    printf("journal %s, user_version %s\n", d.query("PRAGMA journal_mode")[0][0]->c_str(), d.query("PRAGMA user_version")[0][0]->c_str());
    for (auto& r : d.query("SELECT name, sql FROM sqlite_master WHERE type='table' ORDER BY name")) {
        printf("%s: %s rows\n", r[0]->c_str(), d.query("SELECT count(*) FROM \"" + *r[0] + "\"")[0][0]->c_str());
        if (*r[0] == "djmdCue" || *r[0] == "contentCue" || *r[0] == "agentRegistry" || *r[0] == "djmdProperty") printf("  %s\n", r[1]->c_str());
    }
    return 0;
}

static int rb_cues(const fs::path& p) {
    Db d = Db::open_rekordbox(p);
    for (auto& t : read_tracks(d)) {
        if (t.cues.empty()) continue;
        printf("%s\n", t.path.c_str());
        for (auto& c : t.cues)
            printf("   kind %d  %lld to %lld ms  color %d table %d  \"%s\"\n", c.kind, c.in_ms, c.out_ms, c.color, c.color_table.value_or(-1), c.comment.c_str());
    }
    return 0;
}

// Every row that differs between two copies of a database, table by table.
static int rb_diff(const fs::path& a, const fs::path& b) {
    Db x = Db::open_rekordbox(a), y = Db::open_rekordbox(b);
    for (auto& t : y.query("SELECT name FROM sqlite_master WHERE type='table' ORDER BY name")) {
        auto cols = y.columns(*t[0]);
        if (cols != x.columns(*t[0])) { printf("%s: columns differ\n", t[0]->c_str()); continue; }
        std::string sql = "SELECT * FROM \"" + *t[0] + "\"";
        std::map<std::string, Db::Row> old, now;
        for (auto& r : x.query(sql)) old[r[0].value_or("")] = r;
        for (auto& r : y.query(sql)) now[r[0].value_or("")] = r;
        auto show = [](const std::optional<std::string>& s) { return s ? "'" + *s + "'" : std::string("NULL"); };
        for (auto& [k, r] : now) {
            auto it = old.find(k);
            if (it == old.end()) {
                printf("+ %s %s\n", t[0]->c_str(), k.c_str());
                for (size_t i = 0; i < r.size(); i++) printf("      %s = %s\n", cols[i].c_str(), show(r[i]).c_str());
            } else if (it->second != r) {
                printf("~ %s %s\n", t[0]->c_str(), k.c_str());
                for (size_t i = 0; i < r.size(); i++)
                    if (r[i] != it->second[i]) printf("      %s: %s -> %s\n", cols[i].c_str(), show(it->second[i]).c_str(), show(r[i]).c_str());
            }
        }
        for (auto& [k, r] : old)
            if (!now.count(k)) {
                printf("- %s %s\n", t[0]->c_str(), k.c_str());
                for (size_t i = 0; i < r.size(); i++) printf("      %s = %s\n", cols[i].c_str(), show(r[i]).c_str());
            }
    }
    return 0;
}

static int rb_query(const fs::path& p, const std::string& sql) {
    Db d = Db::open_rekordbox(p);
    for (auto& r : d.query(sql)) {
        for (auto& v : r) printf("%s | ", v ? v->c_str() : "NULL");
        printf("\n");
    }
    return 0;
}

// Plans a cue change for every audio file under a folder without writing, and counts the ones that would be refused.
static int dry_run(const fs::path& root) {
    std::map<std::string, int> n;
    std::map<std::string, std::string> example;
    for (auto& e : fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied)) {
        std::wstring x = e.path().extension().wstring();
        std::transform(x.begin(), x.end(), x.begin(), ::towlower);
        if (!e.is_regular_file() || (x != L".mp3" && x != L".wav" && x != L".aif" && x != L".aiff" && x != L".flac" && x != L".m4a")) continue;
        std::string k, c = u8(x);
        try {
            SeratoTags t = read_serato_tags(e.path());
            c = t.container;
            auto old = marker_tags(t);
            auto cues = serato::hot_cues(old, c == "m4a");
            bool had = old.markers1 || old.markers2;
            if (!(serato::apply_edits(old, c, {}) == old)) throw std::logic_error("no edits, but the tags changed");
            std::vector<serato::CueEdit> edits;
            for (int i = 0; i < serato::kSlots; i++) {
                auto it = std::find_if(cues.begin(), cues.end(), [&](auto& q) { return q.slot == i; });
                if (it != cues.end() && it->has_loop) continue;
                edits.push_back({i, serato::HotCue{i, 1000 * (i + 1), 0xCC0000, "test", false}});
            }
            auto plan = plan_tags(e.path(), serato::apply_edits(old, c, edits));
            k = c + (had ? " with Serato tags: ok" : " without Serato tags: ok") + (plan.empty() ? ", NO CHANGE" : "");
        } catch (const std::exception& q) { k = c + " refused: " + q.what(); }
        if (!n[k]++) example[k] = u8(e.path().wstring());
    }
    for (auto& [k, v] : n) printf("%6d  %s\n", v, k.c_str());
    for (auto& [k, v] : example) if (k.find("ok") == k.npos) fprintf(stderr, "example of '%s': %s\n", k.c_str(), v.c_str());
    return 0;
}

// The command line tool only writes below a folder that holds this marker file.
// --real-library lifts that for the rekordbox database alone, never for music files.
static void require_copy(const fs::path& p) {
    for (fs::path d = fs::absolute(p).parent_path(); d.has_relative_path(); d = d.parent_path())
        if (fs::exists(d / ".djsync-copies")) return;
    throw std::runtime_error("refused: " + u8(p.filename().wstring()) + " is not inside a folder marked as copies");
}

static fs::path wide(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
static std::string same_path(const fs::path& p) {
    std::wstring s = fs::absolute(p).lexically_normal().make_preferred().wstring();
    CharLowerBuffW(s.data(), DWORD(s.size()));
    return u8(s);
}

// Each line: serato|rb <tab> file <tab> pad 1-8 <tab> set|delete <tab> ms <tab> color <tab> name
// Color is RRGGBB for serato, and a rekordbox color number or - for rb.
static int apply(const fs::path& snapshots, const fs::path& db, const fs::path& script, bool real) {
    require_copy(snapshots / "x");
    std::map<std::string, std::vector<serato::CueEdit>> files;
    std::map<std::string, std::vector<RbEdit>> tracks;
    std::ifstream in(script, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> f(1);
        for (char c : line) { if (c == '\t') f.emplace_back(); else f.back().push_back(c); }
        if (f.size() < 4) continue;
        f.resize(7);
        int slot = std::stoi(f[2]) - 1;
        bool set = f[3] == "set";
        if (f[0] == "serato") {
            serato::CueEdit e{slot, {}};
            if (set) e.to = serato::HotCue{slot, std::stoi(f[4]), uint32_t(std::stoul(f[5], nullptr, 16)), f[6], false};
            files[f[1]].push_back(e);
        } else if (f[0] == "rb") {
            RbEdit e{slot, {}};
            if (set) e.to = RbValue{std::stoll(f[4]), f[5] == "-" ? std::nullopt : std::optional<int>(std::stoi(f[5])), f[6]};
            tracks[same_path(wide(f[1]))].push_back(e);
        }
    }
    for (auto& [p, e] : files) require_copy(wide(p));
    if (!tracks.empty() && !real) require_copy(db);
    Snapshot snap = Snapshot::create(snapshots);
    printf("snapshot %s\n", u8(snap.folder().filename().wstring()).c_str());
    int failed = 0;
    for (auto& [p, e] : files) {
        try {
            SeratoTags t = read_serato_tags(wide(p));
            bool wrote = snap.write_tags(wide(p), serato::apply_edits(marker_tags(t), t.container, e)).has_value();
            printf("serato  %-9s %s\n", wrote ? "written" : "no change", u8(wide(p).filename().wstring()).c_str());
        } catch (const std::exception& x) { failed++; printf("serato  FAILED    %s\n", x.what()); }
    }
    if (!tracks.empty()) {
        // Reading needs its own copy: opening the real file could create side files next to it.
        fs::path tmp = snap.folder() / "read";
        fs::create_directory(tmp);
        copy_database(db, tmp);
        std::vector<RbTrackEdit> edits;
        std::map<std::string, std::string> names;
        for (auto& t : read_tracks(Db::open_rekordbox(tmp / db.filename()))) {
            auto it = t.path.empty() ? tracks.end() : tracks.find(same_path(wide(t.path)));
            if (it == tracks.end()) continue;
            edits.push_back({t.id, it->second});
            names[t.id] = u8(wide(t.path).filename().wstring());
            tracks.erase(it);
        }
        fs::remove_all(tmp);
        for (auto& [p, e] : tracks) { failed++; printf("rekordbox FAILED  not in the collection: %s\n", p.c_str()); }
        for (auto& r : snap.write_rekordbox(db, edits)) {
            if (!r.error.empty()) failed++;
            printf("rekordbox %d changed  %s  %s\n", r.changed, names[r.content_id].c_str(), r.error.c_str());
        }
    }
    return failed ? 1 : 0;
}

#include "core/engine.hpp"
static int restore(const fs::path& snapshot, const fs::path& db, bool real) {
    require_copy(snapshot);
    if (fs::exists(db) && !real) require_copy(db);
    Snapshot undo = Snapshot::create(snapshot.parent_path());
    auto r = Snapshot::open(snapshot).restore(undo);
    printf("files restored exactly %d, cue tags only %d, already as before %d, rekordbox %s\n", r.files, r.cues_only, r.unchanged, r.database ? "restored" : "unchanged");
    for (auto& p : r.problems) printf("problem: %s\n", p.c_str());
    return r.problems.empty() ? 0 : 1;
}

static int sync(int argc, wchar_t** argv) {
    fs::path data = argv[2], folder = argv[3], db = argv[4];
    SyncOptions o;
    bool wait = false;
    for (int i = 5; i < argc; i++) {
        std::wstring_view a = argv[i];
        if (a == L"--preview") o.preview = true;
        else if (a == L"--primary-rekordbox") o.primary = Side::rekordbox;
        else if (a == L"--allow-deletes") o.allow_deletes = true;
        else if (a == L"--wait") wait = true;
        else throw std::runtime_error("unknown option " + u8(argv[i]));
    }
    require_copy(data / "x");
    if (!o.preview) { require_copy(folder / "x"); require_copy(db); }
    Engine e(data, db);
    for (auto& p : e.repairs()) printf("repair: %s\n", p.c_str());
    for (;;) {
        SyncReport r = e.sync(folder, o);
        printf("%zu tracks, %zu opened. %s %d to Serato, %d to rekordbox, %d comments, %d conflicts, %d tracks lose a cue\n", r.tracks, r.read, o.preview ? "Would write" : "Wrote", r.to_serato, r.to_rekordbox, r.comments, r.conflicts, r.deletes);
        if (r.ask_deletes) printf("Nothing was written: this would delete cues from %d tracks. Use --allow-deletes to go ahead\n", r.deletes);
        if (!r.rekordbox_problem.empty()) printf("rekordbox: %s\n", r.rekordbox_problem.c_str());
        if (r.put_back) printf("%d cues put back after Serato saved over them\n", r.put_back);
        if (r.serato_open && r.to_serato) printf("Serato is open: load changed tracks again\n");
        std::map<std::string, int> why;
        for (auto& p : r.problems) why["problem: " + p.text]++;
        for (auto& p : r.not_in_rekordbox) why[p.text]++;
        for (auto& p : r.notes) why["note: " + p.text]++;
        for (auto& [k, n] : why) printf("%5d  %s\n", n, k.c_str());
        if (!r.snapshot.empty()) printf("backup %s\n", u8(r.snapshot.filename().wstring()).c_str());
        if (r.waiting_tracks) printf("%d tracks waiting for rekordbox to close\n", r.waiting_tracks);
        if (!r.waiting_tracks || !wait || o.preview) return r.ask_deletes ? 2 : 0;
        fflush(stdout);
        wait_for_exit(rekordbox_exe, nullptr);
    }
}
static int undo_sync(const fs::path& data, const fs::path& snapshot, const fs::path& db) {
    require_copy(data / "x");
    require_copy(db);
    auto r = Engine(data, db).restore(snapshot);
    printf("files restored exactly %d, cue tags only %d, already as before %d, rekordbox %s\n", r.files, r.cues_only, r.unchanged, r.database ? "restored" : "unchanged");
    for (auto& p : r.problems) printf("problem: %s\n", p.c_str());
    return r.problems.empty() ? 0 : 1;
}

// What the first start would find on this PC. Only reads.
static int find_libraries(const fs::path& serato_library, const fs::path& rekordbox_library) {
    const fs::path scratch = fs::temp_directory_path() / "djsync-find";
    std::vector<std::string> s, r;
    printf("Serato     %s\n", utf8(serato_library).c_str());
    if (!serato_library.empty()) printf("           %zu tracks\n", (s = serato_track_paths(serato_library, scratch)).size());
    printf("rekordbox  %s\n", utf8(rekordbox_library).c_str());
    if (!rekordbox_library.empty()) printf("           %zu tracks\n", (r = RekordboxProvider(rekordbox_library, scratch).track_paths()).size());
    for (auto& h : suggest_folders(s, r, 4)) printf("%6d %6d  %s\n", h.serato, h.rekordbox, utf8(h.folder).c_str());
    std::error_code e;
    fs::remove_all(scratch, e);
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::wstring cmd = argc > 1 ? argv[1] : L"";
    try {
        if (cmd == L"tags" && argc > 2) { for (int i = 2; i < argc; i++) dump_file(argv[i]); return 0; }
        if (cmd == L"survey" && argc == 3) return survey(argv[2]);
        if (cmd == L"dry-run" && argc == 3) return dry_run(argv[2]);
        bool real = argc > 2 && std::wstring_view(argv[argc - 1]) == L"--real-library";
        int n = argc - real;
        if (cmd == L"apply" && n == 5) return apply(argv[2], argv[3], argv[4], real);
        if (cmd == L"restore" && n == 4) return restore(argv[2], argv[3], real);
        if (cmd == L"sync" && argc >= 5) return sync(argc, argv);
        if (cmd == L"undo" && argc == 5) return undo_sync(argv[2], argv[3], argv[4]);
        // For tests on copies: points a database copy at copied music.
        if (cmd == L"rb-relocate" && argc == 5) {
            require_copy(argv[2]);
            Db d = Db::open_rekordbox(argv[2], true);
            d.exec("UPDATE djmdContent SET FolderPath=? WHERE FolderPath=?", {u8(argv[4]), u8(argv[3])});
            printf("%lld\n", d.changes());
            return 0;
        }
        if (cmd == L"find") return find_libraries(argc > 2 ? fs::path(argv[2]) : find_serato_library(), argc > 3 ? fs::path(argv[3]) : RekordboxProvider::find_database());
        if (cmd == L"rb-schema" && argc == 3) return rb_schema(argv[2]);
        if (cmd == L"rb-cues" && argc == 3) return rb_cues(argv[2]);
        if (cmd == L"rb-query" && argc == 4) return rb_query(argv[2], u8(argv[3]));
        if (cmd == L"rb-checkpoint" && argc == 3) { require_copy(argv[2]); Db::open_rekordbox(argv[2], true).query("PRAGMA wal_checkpoint(TRUNCATE)"); return 0; }
        if (cmd == L"rb-diff" && argc == 4) return rb_diff(argv[2], argv[3]);
    } catch (const std::exception& e) {
        fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
    fprintf(stderr, "usage:\n  djsync-cli tags <file>...\n  djsync-cli survey <folder>\n  djsync-cli dry-run <folder>\n  djsync-cli find [<Serato library> [<rekordbox library>]]\n  djsync-cli rb-schema <db copy>\n"
                    "  djsync-cli rb-cues <db copy>\n  djsync-cli rb-query <db copy> <sql>\n  djsync-cli rb-diff <before> <after>\n"
                    "  djsync-cli apply <snapshots> <db copy or -> <edits.tsv> [--real-library]\n  djsync-cli restore <snapshot> <db copy or -> [--real-library]\n"
                    "  djsync-cli sync <data folder> <music folder> <db copy> [--preview] [--primary-rekordbox] [--allow-deletes] [--wait]\n"
                    "  djsync-cli undo <data folder> <snapshot> <db copy>\n");
    return 2;
}
