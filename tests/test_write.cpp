#include "core/library.hpp"
#include "doctest.h"
#include "sqlite3mc_amalgamation.h"
#include <windows.h>
#include <fstream>

using namespace djsync;
namespace fs = std::filesystem;
using serato::CueEdit;
using serato::HotCue;

namespace {

struct TempDir {
    fs::path p = fs::temp_directory_path() / ("djsync-test-" + new_uuid());
    TempDir() { fs::create_directories(p); }
    ~TempDir() { std::error_code e; fs::remove_all(p, e); }
};
void save(const fs::path& p, const Bytes& b) { std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size())); }
Bytes load(const fs::path& p) { std::ifstream f(p, std::ios::binary); return Bytes(std::istreambuf_iterator<char>(f), {}); }
void le32(Bytes& b, uint32_t v) { for (int s = 0; s < 32; s += 8) b.push_back(uint8_t(v >> s)); }

Bytes noise(size_t n, uint32_t seed) {
    Bytes b(n);
    for (auto& x : b) { seed = seed * 1103515245 + 12345; x = uint8_t(seed >> 16) & 0x7F; }
    return b;
}
Bytes id3(int ver, size_t padding, bool flags = false) {
    Bytes f;
    put(f, "TIT2"); put_be32(f, 6); f.insert(f.end(), {0, 0, 0}); put(f, "Title");
    put(f, "APIC"); if (ver == 4) f.insert(f.end(), {0, 0, 2, 0x2C}); else put_be32(f, 300); // both mean 300
    f.insert(f.end(), {0, 0}); put(f, View(noise(300, 5)));
    f.resize(f.size() + padding);
    Bytes t{'I', 'D', '3', uint8_t(ver), 0, uint8_t(flags ? 0x80 : 0), 0, 0, uint8_t(f.size() >> 7), uint8_t(f.size() & 127)};
    put(t, View(f));
    return t;
}
Bytes mpeg_audio() {
    Bytes b;
    for (int i = 0; i < 20; i++) { // 128 kbit/s, 44.1 kHz, 417 bytes
        Bytes f = noise(417, uint32_t(i));
        f[0] = 0xFF; f[1] = 0xFB; f[2] = 0x90; f[3] = 0x00;
        put(b, View(f));
    }
    return b;
}
Bytes mp3(int ver, size_t padding) { Bytes b = ver ? id3(ver, padding) : Bytes{}; put(b, View(mpeg_audio())); return b; }
Bytes riff(bool wav, const Bytes& tag) {
    auto n = [&](Bytes& b, uint32_t v) { if (wav) le32(b, v); else put_be32(b, v); };
    Bytes c;
    put(c, wav ? "WAVE" : "AIFF");
    put(c, wav ? "fmt " : "COMM"); n(c, 16); put(c, View(noise(16, 1)));
    put(c, wav ? "data" : "SSND"); n(c, 1001); put(c, View(noise(1001, 2))); c.push_back(0);
    if (!tag.empty()) { put(c, wav ? "id3 " : "ID3 "); n(c, uint32_t(tag.size())); put(c, View(tag)); if (tag.size() & 1) c.push_back(0); }
    put(c, "LAST"); n(c, 2); put(c, "xy");
    Bytes b;
    put(b, wav ? "RIFF" : "FORM"); n(b, uint32_t(c.size())); put(b, View(c));
    return b;
}
Bytes flac(int padding, bool comments) {
    Bytes b;
    put(b, "fLaC");
    Bytes info = noise(34, 3);
    b.push_back(!comments && padding < 0 ? 0x80 : 0); b.insert(b.end(), {0, 0, 34}); put(b, View(info));
    if (comments) {
        Bytes c;
        le32(c, 4); put(c, "test"); le32(c, 1); le32(c, 9); put(c, "TITLE=abc");
        b.push_back(padding < 0 ? 0x84 : 4); b.insert(b.end(), {0, 0, uint8_t(c.size())}); put(b, View(c));
    }
    if (padding >= 0) { b.push_back(0x81); b.insert(b.end(), {0, uint8_t(padding >> 8), uint8_t(padding)}); b.resize(b.size() + size_t(padding)); }
    b.push_back(0xFF); b.push_back(0xF8);
    put(b, View(noise(5000, 4)));
    return b;
}
Bytes atom(const char* id, const Bytes& d) { Bytes b; put_be32(b, uint32_t(d.size() + 8)); put(b, id); put(b, View(d)); return b; }
Bytes cat(std::initializer_list<Bytes> v) { Bytes b; for (auto& x : v) put(b, View(x)); return b; }
Bytes m4a(bool moov_first, int free_space) {
    Bytes audio = noise(4000, 9), ftyp = atom("ftyp", Bytes{'M', '4', 'A', ' ', 0, 0, 0, 0});
    auto moov = [&](uint32_t first) {
        Bytes stco{0, 0, 0, 0, 0, 0, 0, 2};
        put_be32(stco, first); put_be32(stco, first + 1000);
        Bytes title = atom("\xA9nam", atom("data", Bytes{0, 0, 0, 1, 0, 0, 0, 0, 'h', 'i'}));
        Bytes meta = cat({Bytes(4), atom("hdlr", noise(25, 1)), atom("ilst", title)});
        if (free_space >= 0) put(meta, View(atom("free", Bytes(size_t(free_space)))));
        return atom("moov", cat({atom("mvhd", noise(100, 2)), atom("trak", atom("mdia", atom("minf", atom("stbl", atom("stco", stco))))), atom("udta", atom("meta", meta))}));
    };
    uint32_t start = uint32_t(ftyp.size() + (moov_first ? moov(0).size() : 0) + 8);
    return moov_first ? cat({ftyp, moov(start), atom("mdat", audio)}) : cat({ftyp, atom("mdat", audio), moov(start)});
}

serato::MarkerTags edited(const fs::path& p, const std::vector<CueEdit>& e) {
    auto t = read_serato_tags(p);
    return serato::apply_edits(marker_tags(t), t.container, e);
}
const std::vector<CueEdit> kTwo = {{0, HotCue{0, 1234, 0xCC0000, "Intro", false}}, {6, HotCue{6, 60000, 0x00CC00, "Drop \xC3\xA9", false}}};

} // namespace

TEST_CASE("cues can be written to every format, changed, and undone exactly") {
    struct Case { const char* name; Bytes data; };
    const Case cases[] = {
        {"no tag.mp3", mp3(0, 0)}, {"v23 tight.mp3", mp3(3, 0)}, {"v23 roomy.mp3", mp3(3, 3000)}, {"v24.mp3", mp3(4, 10)},
        {"plain.wav", riff(true, {})}, {"tagged.wav", riff(true, id3(3, 0))}, {"odd.wav", riff(true, id3(3, 1))},
        {"plain.aiff", riff(false, {})}, {"tagged.aif", riff(false, id3(4, 7))},
        {"no padding.flac", flac(-1, true)}, {"padding.flac", flac(4000, true)}, {"no comments.flac", flac(100, false)}, {"bare.flac", flac(-1, false)},
        {"end.m4a", m4a(false, -1)}, {"front.m4a", m4a(true, -1)}, {"front free.m4a", m4a(true, 5000)}, {"front small free.m4a", m4a(true, 5)}};
    TempDir d;
    for (auto& c : cases) {
        CAPTURE(c.name);
        fs::path f = d.p / c.name;
        save(f, c.data);
        Fingerprint before = fingerprint(f);
        const bool mp4 = before.container == "m4a";
        Snapshot one = Snapshot::create(d.p / "snaps");
        REQUIRE(one.write_tags(f, edited(f, kTwo)));
        auto cues = serato::hot_cues(marker_tags(read_serato_tags(f)), mp4);
        REQUIRE(cues.size() == 2);
        CHECK(cues[0] == *kTwo[0].to);
        CHECK(cues[1] == *kTwo[1].to);
        CHECK(fingerprint(f) == before);
        CHECK_FALSE(one.write_tags(f, edited(f, kTwo))); // nothing left to do

        Bytes middle = load(f);
        Snapshot two = Snapshot::create(d.p / "snaps");
        REQUIRE(two.write_tags(f, edited(f, {{0, {}}, {3, HotCue{3, 99, 0x0000CC, "", false}}})));
        cues = serato::hot_cues(marker_tags(read_serato_tags(f)), mp4);
        REQUIRE(cues.size() == 2);
        CHECK(cues[0].slot == 3);
        CHECK(fingerprint(f) == before);

        Snapshot undo = Snapshot::create(d.p / "snaps");
        CHECK(two.restore(undo).files == 1);
        CHECK((load(f) == middle));
        CHECK(one.restore(undo).files == 1);
        CHECK((load(f) == c.data));
        CHECK_FALSE(fs::exists(f.wstring() + kTempSuffix));
    }
}

TEST_CASE("restore after another program changed the file puts back only the cues") {
    TempDir d;
    fs::path f = d.p / "a.mp3";
    save(f, mp3(3, 3000));
    Snapshot s = Snapshot::create(d.p / "s"), undo = Snapshot::create(d.p / "s");
    s.write_tags(f, edited(f, kTwo));
    Bytes b = load(f);
    b[21] = 'X'; // the title
    save(f, b);
    auto r = s.restore(undo);
    CHECK(r.cues_only == 1);
    CHECK(load(f)[21] == 'X');
    CHECK_FALSE(read_serato_tags(f).markers2);
}

TEST_CASE("layouts DJSync does not know are refused and left alone") {
    TempDir d;
    Bytes twice = mp3(3, 0), unsync = id3(3, 50, true), id3_flac = id3(3, 5), wrong_size = riff(true, {}), cut = riff(true, {});
    put(unsync, View(mpeg_audio()));
    put(id3_flac, View(flac(10, true)));
    wrong_size[4]++;
    cut.resize(cut.size() - 700);
    Bytes frag = m4a(true, 5);
    put(frag, View(atom("moof", Bytes(20))));
    Bytes v22 = mp3(3, 0);
    v22[3] = 2;
    struct Case { const char* name; Bytes data; };
    for (auto& c : {Case{"unsync.mp3", unsync}, Case{"id3.flac", id3_flac}, Case{"size.wav", wrong_size}, Case{"cut.wav", cut}, Case{"frag.m4a", frag}, Case{"v22.mp3", v22},
                    Case{"really aiff.wav", riff(false, {})}, Case{"not audio.mp3", Bytes(5000, 0)}, Case{"empty.mp3", Bytes{}}}) {
        CAPTURE(c.name);
        fs::path f = d.p / c.name;
        save(f, c.data);
        serato::MarkerTags want = serato::apply_edits({}, "mp3", kTwo);
        if (std::string(c.name).ends_with("flac")) want.markers1.reset();
        CHECK_THROWS(write_tags(f, want, {}));
        CHECK((load(f) == c.data));
        CHECK_FALSE(fs::exists(f.wstring() + kTempSuffix));
    }
}

TEST_CASE("a write that cannot finish leaves the original file") {
    TempDir d;
    fs::path f = d.p / "a.mp3";
    const Bytes orig = mp3(3, 0);
    save(f, orig);
    auto want = edited(f, kTwo);
    SUBCASE("backup fails") { CHECK_THROWS(write_tags(f, want, [](auto&) { throw std::runtime_error("no space for the backup"); })); }
    SUBCASE("the new file is damaged just before the swap") {
        CHECK_THROWS_WITH(write_tags(f, want, [&](auto&) { Bytes b = load(f.wstring() + kTempSuffix); b[b.size() / 2] ^= 1; save(f.wstring() + kTempSuffix, b); }), doctest::Contains("read back"));
    }
    SUBCASE("read-only file") {
        SetFileAttributesW(f.c_str(), FILE_ATTRIBUTE_READONLY);
        CHECK_THROWS_WITH(write_tags(f, want, {}), doctest::Contains("read-only"));
        SetFileAttributesW(f.c_str(), FILE_ATTRIBUTE_NORMAL);
    }
    SUBCASE("file in use") {
        HANDLE h = CreateFileW(f.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK_THROWS_WITH(write_tags(f, want, {}), doctest::Contains("another program"));
        CloseHandle(h);
    }
    SUBCASE("file held open without sharing deletion") {
        HANDLE h = CreateFileW(f.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK_THROWS_WITH(write_tags(f, want, {}), doctest::Contains("another program"));
        CloseHandle(h);
    }
    CHECK((load(f) == orig));
    CHECK_FALSE(fs::exists(f.wstring() + kTempSuffix));
    CHECK_FALSE(fs::exists(f.wstring() + kOldSuffix));
}

TEST_CASE("editing keeps unknown entries, loops, and the old padding style") {
    serato::Markers2 m;
    m.entries = {{"COLOR", {0, 1, 2, 3}}, {"CUE", {0, 1, 0, 0, 0, 9, 7, 1, 1, 1, 8, 6, 'a', 0}}, {"FLIP", Bytes(33, 4)}, {"CUELOOP", {0, 2, 0, 0, 0, 1, 0, 0, 0, 2, 0, 1, 1, 1, 0}}, {"BPMLOCK", {1}}};
    m.tail = {0};
    serato::MarkerTags t{std::nullopt, serato::encode_markers2(m)};
    CHECK(serato::apply_edits(t, "flac", {{1, HotCue{1, 9, 0x010101, "a", false}}}) == t);
    auto out = serato::apply_edits(t, "flac", {{1, HotCue{1, 10, 0x010101, "b", false}}, {0, HotCue{0, 5, 0xCC0000, "", false}}});
    auto p = serato::parse_markers2(*out.markers2);
    REQUIRE(p.entries.size() == 6);
    CHECK(p.entries[1].data[1] == 0);                       // the new cue goes before cue 2
    CHECK(p.entries[2].data == Bytes{0, 1, 0, 0, 0, 10, 7, 1, 1, 1, 8, 6, 'b', 0}); // unknown bytes kept
    CHECK(p.entries[3].data == Bytes(33, 4));
    CHECK(p.entries[5].data == Bytes{1});
    CHECK_THROWS(serato::apply_edits(t, "flac", {{2, {}}})); // a loop slot
    CHECK_THROWS(serato::apply_edits(t, "flac", {{8, HotCue{}}}));
    // The two tags must agree about which slots are in use.
    auto both = serato::apply_edits({}, "mp3", kTwo);
    both.markers2 = serato::apply_edits({}, "flac", {}).markers2 ? both.markers2 : serato::encode_markers2(m);
    CHECK_THROWS(serato::hot_cues(both, false));
}

namespace {
fs::path make_db(const fs::path& dir, const char* extra = "") {
    fs::create_directories(dir);
    fs::path p = dir / "master.db";
    sqlite3* d = nullptr;
    sqlite3_open(reinterpret_cast<const char*>(p.u8string().c_str()), &d);
    const char key[] = "402fd482c38817c35ffa8ffb8c7d93143b749e7d315df7a81732a1ff43608497";
    sqlite3_exec(d, "PRAGMA cipher='sqlcipher'; PRAGMA legacy=4;", nullptr, nullptr, nullptr);
    sqlite3_key(d, key, int(sizeof key - 1));
    const std::string tail = "rb_data_status INTEGER DEFAULT 0, rb_local_data_status INTEGER DEFAULT 0, rb_local_deleted TINYINT DEFAULT 0, rb_local_synced TINYINT DEFAULT 0, usn BIGINT, rb_local_usn BIGINT, created_at DATETIME, updated_at DATETIME)";
    std::string sql = "PRAGMA journal_mode=WAL; CREATE TABLE djmdCue (ID VARCHAR PRIMARY KEY, ContentID VARCHAR, InMsec INTEGER, InFrame INTEGER, InMpegFrame INTEGER, InMpegAbs INTEGER, OutMsec INTEGER, OutFrame INTEGER, "
        "OutMpegFrame INTEGER, OutMpegAbs INTEGER, Kind INTEGER, Color INTEGER, ColorTableIndex INTEGER, ActiveLoop INTEGER, Comment VARCHAR, BeatLoopSize INTEGER, CueMicrosec INTEGER, InPointSeekInfo VARCHAR, "
        "OutPointSeekInfo VARCHAR, ContentUUID VARCHAR, UUID VARCHAR, " + tail + ";"
        "CREATE TABLE contentCue (ID VARCHAR PRIMARY KEY, ContentID VARCHAR, Cues TEXT, rb_cue_count INTEGER, UUID VARCHAR, " + tail + ";"
        "CREATE TABLE djmdContent (ID VARCHAR PRIMARY KEY, FolderPath VARCHAR, Title VARCHAR, FileType INTEGER, SampleRate INTEGER, CueUpdated VARCHAR, UUID VARCHAR, " + tail + ";"
        "CREATE TABLE djmdProperty (DBID VARCHAR, DBVersion VARCHAR); INSERT INTO djmdProperty VALUES ('1','6000');"
        "CREATE TABLE agentRegistry (registry_id VARCHAR PRIMARY KEY, int_1 BIGINT); INSERT INTO agentRegistry VALUES ('localUpdateCount', 100);"
        "CREATE TABLE cloudAgentRegistry (ID VARCHAR);"
        "INSERT INTO djmdContent (ID, FolderPath, Title, FileType, UUID) VALUES ('1','C:/a.mp3','a',1,'uuid-a'),('2','C:/b.mp3','b',1,'uuid-b'),('3','C:/c.wav','c',11,'uuid-c');"
        "INSERT INTO contentCue (ID, ContentID, Cues) VALUES ('uuid-b','2','[{\"ID\":\"unexpected\"}]');" + extra;
    char* err = nullptr;
    sqlite3_exec(d, sql.c_str(), nullptr, nullptr, &err);
    REQUIRE_MESSAGE(!err, (err ? err : ""));
    sqlite3_close(d);
    return p;
}
} // namespace

TEST_CASE("rekordbox cues can be added, changed, deleted and restored") {
    REQUIRE_MESSAGE(!process_running(L"rekordbox.exe"), "close rekordbox to run this test");
    TempDir d;
    fs::path db = make_db(d.p / "rb");
    const Bytes orig = load(db);
    Snapshot one = Snapshot::create(d.p / "s");
    auto r = one.write_rekordbox(db, {{"1", {{0, RbValue{1000, {}, ""}}, {3, RbValue{96945, 62, "say \"hi\" \xC3\xA9"}}}}, {"2", {{0, RbValue{5, {}, ""}}}}, {"9", {{0, {}}}}});
    REQUIRE(r.size() == 3);
    CHECK(r[0].changed == 2);
    CHECK(r[1].error.find("do not match") != std::string::npos); // skipped, and the rest still went through
    CHECK_FALSE(r[2].error.empty());
    auto cues = [&] { fs::path c = d.p / new_uuid(); fs::create_directory(c); copy_database(db, c); return read_tracks(Db::open_rekordbox(c / "master.db"))[0].cues; };
    auto q = cues();
    REQUIRE(q.size() == 2);
    CHECK(q[0].kind == 1);
    CHECK_FALSE(q[0].color_table);
    CHECK(q[1].kind == 5); // pad D skips Kind 4
    CHECK(q[1].slot() == 3);
    CHECK(q[1].color_table == 62);
    CHECK(q[1].comment == "say \"hi\" \xC3\xA9");

    const Bytes middle = load(db);
    Snapshot same = Snapshot::create(d.p / "s");
    CHECK(same.write_rekordbox(db, {{"1", {{0, RbValue{1000, {}, ""}}}}})[0].changed == 0);
    CHECK((load(db) == middle)); // nothing to do, nothing written

    Snapshot two = Snapshot::create(d.p / "s"), undo = Snapshot::create(d.p / "s"), undo2 = Snapshot::create(d.p / "s"), undo3 = Snapshot::create(d.p / "s");
    two.write_rekordbox(db, {{"1", {{0, {}}, {3, RbValue{96945, {}, "x"}}}}});
    CHECK(cues().size() == 1);
    // The first backup no longer matches the file, so only its cues are put back.
    auto part = one.restore(undo);
    CHECK(part.problems.empty());
    CHECK(cues().empty());
    // The latest state is that restore; undoing it is exact.
    CHECK(undo.restore(undo2).database);
    CHECK(cues().size() == 1);
    save(db, middle);
    CHECK(one.restore(undo3).database);
    CHECK((load(db) == orig));
}

TEST_CASE("rekordbox databases that cannot be trusted are refused") {
    TempDir d;
    const std::vector<RbTrackEdit> e{{"1", {{0, RbValue{1000, {}, ""}}}}};
    auto refused = [&](const char* name, const char* sql, const char* why) {
        fs::path db = make_db(d.p / name, sql);
        Bytes was = load(db);
        Snapshot s = Snapshot::create(d.p / "s");
        CHECK_THROWS_WITH(s.write_rekordbox(db, e), doctest::Contains(why));
        CHECK((load(db) == was));
    };
    refused("column", "ALTER TABLE djmdCue ADD COLUMN New INTEGER;", "layout");
    refused("version", "UPDATE djmdProperty SET DBVersion='7000';", "version");
    refused("cloud", "INSERT INTO cloudAgentRegistry VALUES ('x');", "Cloud");
    refused("counter", "DELETE FROM agentRegistry;", "counter");
    SUBCASE("changed since the copy was made") {
        fs::path db = make_db(d.p / "x"), copy = make_db(d.p / "y");
        std::string state = database_state(db);
        Bytes b = load(db);
        b.back() ^= 1;
        save(db, b);
        CHECK_THROWS_WITH(swap_database(db, copy, state), doctest::Contains("changed"));
        CHECK((load(db) == b));
    }
    SUBCASE("a log was left behind") {
        fs::path db = make_db(d.p / "x"), copy = make_db(d.p / "y");
        save(db.wstring() + L"-wal", Bytes(100, 1));
        Bytes b = load(db);
        CHECK_THROWS_WITH(swap_database(db, copy, database_state(db)), doctest::Contains("close cleanly"));
        CHECK((load(db) == b));
    }
    SUBCASE("in use") {
        fs::path db = make_db(d.p / "x"), copy = make_db(d.p / "y");
        HANDLE h = CreateFileW(db.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK_THROWS_WITH(swap_database(db, copy, database_state(db)), doctest::Contains("another program"));
        CloseHandle(h);
    }
}

TEST_CASE("only the newest snapshots are kept") {
    TempDir d;
    for (int i = 0; i < 6; i++) Snapshot::create(d.p);
    auto all = list_snapshots(d.p);
    REQUIRE(all.size() == 6);
    prune_snapshots(d.p, 4);
    auto left = list_snapshots(d.p);
    REQUIRE(left.size() == 4);
    CHECK(left[0] == all[2]);
}

TEST_CASE("each program's colors map to the closest one in the other") {
    CHECK(nearest_rekordbox_color(0xCC0000) == 42);
    CHECK(nearest_rekordbox_color(0x00CC00) == 22);
    CHECK(nearest_rekordbox_color(0xCC00CC) == 49);
    CHECK(nearest_serato_color(0xE62828) == 0xCC0000);
    CHECK(nearest_serato_color(rekordbox_rgb({})) == 0x00CC00);
    for (int i : {1, 5, 9, 14, 18, 22, 26, 30, 32, 38, 42, 45, 49, 56, 60, 62}) CHECK(nearest_rekordbox_color(rekordbox_rgb(i)) == i);
}

TEST_CASE("a cue goes from one program to the other and back through the providers") {
    REQUIRE_MESSAGE(!process_running(L"rekordbox.exe"), "close rekordbox to run this test");
    TempDir d;
    fs::path song = d.p / fs::path(u8"Söng.mp3"), lost = d.p / "other.mp3";
    save(song, mp3(3, 0));
    std::string sql = "UPDATE djmdContent SET FolderPath='" + utf8(song.generic_u8string()) + "' WHERE ID='1';";
    fs::path db = make_db(d.p / "rb", sql.c_str());
    SeratoProvider s;
    RekordboxProvider r(db, d.p / "scratch");
    Snapshot snap = Snapshot::create(d.p / "s");
    CHECK(s.write(snap, {{song, kTwo}})[0].changed);
    auto w = r.write(snap, {{song, {{0, s.read({song})[0].cues[0]}, {6, s.read({song})[0].cues[1]}}}, {lost, {{0, {}}}}});
    CHECK(w[0].changed);
    CHECK(w[0].error.empty());
    CHECK_FALSE(w[1].error.empty());
    auto back = r.read({song, lost});
    REQUIRE(back[0].cues.size() == 2);
    CHECK(back[0].cues[1].slot == 6);
    CHECK(back[0].cues[1].ms == 60000);
    CHECK(back[0].cues[1].name == "Drop \xC3\xA9");
    CHECK(nearest_serato_color(back[0].cues[0].rgb) == 0xCC0000);
    CHECK_FALSE(back[1].problem.empty());
    CHECK_FALSE(s.read({lost})[0].problem.empty()); // a missing file is a problem, not an empty cue list
    CHECK(fs::is_empty(d.p / "scratch"));
}
