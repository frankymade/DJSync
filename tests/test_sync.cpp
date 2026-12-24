#define DOCTEST_CONFIG_IMPLEMENT
#include "fixtures.hpp"
#include "core/engine.hpp"
#include <cstring>
#include <map>
#include <thread>

namespace {

const wchar_t kNoRekordbox[] = L"djsync-test-no-such-program.exe";

HotCue cue(int pad, int ms, uint32_t rgb = 0xCC0000, const char* name = "") { return {pad, ms, rgb, name, false}; }
uint32_t rb(uint32_t serato_rgb) { return rekordbox_rgb(nearest_rekordbox_color(serato_rgb)); }

// A music folder, a rekordbox library that knows its tracks, and an empty DJSync data folder.
struct World {
    TempDir tmp;
    fs::path root, music, db;
    std::vector<fs::path> songs;
    explicit World(int n = 1) : root(tmp.p), music(root / "music"), db(root / "rb" / "master.db") {
        rekordbox_exe = serato_exe = kNoRekordbox;
        fs::create_directories(music / "sub");
        std::string sql = "DELETE FROM djmdContent; DELETE FROM contentCue;";
        for (int i = 0; i < n; i++) {
            songs.push_back(music / (i % 2 ? "sub" : "") / ("song " + std::to_string(i) + ".mp3"));
            save(songs[size_t(i)], mp3(3, 0));
            sql += "INSERT INTO djmdContent (ID, FolderPath, Title, FileType, UUID) VALUES ('" + std::to_string(i + 1) + "','" + songs[size_t(i)].generic_string() + "','t',1,'u" + std::to_string(i) + "');";
        }
        make_db(root / "rb", sql.c_str());
    }
    ~World() { fault_point = nullptr; rekordbox_exe = L"rekordbox.exe"; serato_exe = L"Serato DJ Pro.exe"; }
    SyncReport sync(SyncOptions o = {}) { return Engine(root / "data", db).sync(music, o); }

    std::vector<HotCue> serato(int i = 0) { return SeratoProvider().read({songs[size_t(i)]})[0].cues; }
    std::vector<HotCue> rekordbox(int i = 0) { return RekordboxProvider(db, root / "look").read({songs[size_t(i)]})[0].cues; }
    void in_serato(std::vector<CueEdit> e, int i = 0) { write_tags(songs[size_t(i)], edited(songs[size_t(i)], e), {}); }
    void in_rekordbox(std::vector<CueEdit> e, int i = 0) {
        Snapshot s = Snapshot::create(root / "user");
        auto r = RekordboxProvider(db, root / "look").write(s, {{songs[size_t(i)], e}});
        REQUIRE(r[0].error == "");
    }
    void in_rekordbox_all(std::vector<CueEdit> e) { // one write for every track, to keep the crash tests quick
        Snapshot s = Snapshot::create(root / "user");
        std::vector<LibEdit> v;
        for (auto& f : songs) v.push_back({f, e});
        for (auto& r : RekordboxProvider(db, root / "look").write(s, v)) REQUIRE(r.error == "");
    }
    // Both libraries and DJSync's own database, byte for byte.
    std::map<std::string, Bytes> everything() {
        std::map<std::string, Bytes> m;
        for (auto& e : fs::recursive_directory_iterator(root)) if (e.is_regular_file()) m[e.path().string()] = load(e.path());
        return m;
    }
    // Both sides agree, and one more sync has nothing to do.
    void settled() {
        auto before = everything();
        auto r = sync();
        CHECK(r.to_serato + r.to_rekordbox + r.conflicts + r.waiting == 0);
        CHECK(r.read == 0);
        CHECK(r.snapshot.empty());
        CHECK((everything() == before));
    }
    bool leftovers() {
        for (auto& e : fs::recursive_directory_iterator(root)) if (auto x = e.path().extension(); x == kTempSuffix || x == kOldSuffix || e.path().filename() == "work") return true;
        return false;
    }
};

// This test program, copied under another name, stands in for a DJ program that is open.
struct FakeProgram {
    std::wstring name = L"djsync-test-" + std::to_wstring(random_u32()) + L".exe";
    PROCESS_INFORMATION p{};
    explicit FakeProgram(const fs::path& dir) {
        wchar_t me[MAX_PATH];
        GetModuleFileNameW(nullptr, me, MAX_PATH);
        fs::copy_file(me, dir / name);
        STARTUPINFOW s{sizeof s};
        std::wstring cmd = L"x --sleep";
        REQUIRE(CreateProcessW((dir / name).c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &s, &p));
    }
    void close() {
        if (!p.hProcess) return;
        TerminateProcess(p.hProcess, 0);
        WaitForSingleObject(p.hProcess, 5000);
        CloseHandle(p.hThread);
        CloseHandle(p.hProcess);
        p = {};
    }
    ~FakeProgram() { close(); }
};

} // namespace

TEST_CASE("every combination of edits on one pad ends with both sides agreeing") {
    // Serato and rekordbox forms of three different cues, plus none.
    const MaybeCue s[] = {{}, cue(0, 1000), cue(0, 2000, 0x00CC00, "b"), cue(0, 0, 0x0000CC, "c")};
    for (int offset : {0, 71}) {
        MaybeCue r[4];
        for (int i = 1; i < 4; i++) r[i] = to_rekordbox(*s[i], {}, offset);
        for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) for (int base = -1; base < 4; base++) for (Side primary : {Side::serato, Side::rekordbox}) {
            CAPTURE(a); CAPTURE(b); CAPTURE(base); CAPTURE(offset);
            std::optional<Agreed> agreed;
            if (base > 0) agreed = Agreed{s[base], r[base]};
            if (base == 0) continue; // an empty pad has no stored version
            auto p = plan_slot(s[a], r[b], agreed, offset, primary);
            CHECK(same_cue(p.want.serato, p.want.rekordbox, offset));
            bool sc = agreed ? a != base : a != 0, rc = agreed ? b != base : b != 0;
            int expect = a == b ? a : sc && rc ? (primary == Side::serato ? a : b) : sc ? a : b;
            CHECK(p.want.serato == s[expect]);
            CHECK(p.want.rekordbox == r[expect]);
            CHECK(p.conflict == (a != b && sc && rc));
            if (!agreed && (a || b)) CHECK(p.want.serato.has_value()); // a first sync never deletes
            auto again = plan_slot(p.want.serato, p.want.rekordbox, Agreed{p.want.serato, p.want.rekordbox}, offset, primary);
            CHECK(again.want == p.want);
        }
    }
}

TEST_CASE("rounding, early cues and default colors never look like edits") {
    // A rekordbox cue at 10 ms on an M4A lands before Serato's zero, so it stops at zero and stays put.
    HotCue r = cue(2, 10, 0x6473FF, "x");
    HotCue s = to_serato(r, {}, 71);
    CHECK(s.ms == 0);
    auto p = plan_slot(s, r, {}, 71, Side::serato);
    CHECK_FALSE(p.conflict);
    CHECK(p.want == Agreed{s, r});
    // Renaming in Serato must not move the rekordbox cue or change its color.
    HotCue s2 = s;
    s2.name = "y";
    p = plan_slot(s2, r, Agreed{s, r}, 71, Side::serato);
    CHECK(p.want.rekordbox == cue(2, 10, 0x6473FF, "y"));
    CHECK(to_rekordbox(cue(0, -15), {}, 0).ms == 0);
    // Loops are left alone.
    s.has_loop = true;
    CHECK(plan_slot(s, r, {}, 0, Side::serato).blocked);
}

TEST_CASE("the first sync combines both sides and the second writes nothing") {
    World w(2);
    w.in_serato({{0, cue(0, 1000, 0xCC0000, "Intro")}, {7, cue(7, 9000, 0xCC00CC)}});
    w.in_rekordbox({{3, cue(3, 4000, 0x305AFF, "Drop")}});
    SyncOptions look;
    look.preview = true;
    auto before = load(w.db);
    auto p = w.sync(look);
    CHECK(p.to_serato == 1);
    CHECK(p.to_rekordbox == 2);
    CHECK((load(w.db) == before));
    CHECK(w.serato().size() == 2);

    auto r = w.sync();
    CHECK(r.to_serato == 1);
    CHECK(r.to_rekordbox == 2);
    CHECK(r.conflicts == 0);
    CHECK(r.problems.empty());
    REQUIRE(w.serato().size() == 3);
    CHECK(w.serato()[1] == cue(3, 4000, nearest_serato_color(0x305AFF), "Drop"));
    REQUIRE(w.rekordbox().size() == 3);
    CHECK(w.rekordbox()[0] == cue(0, 1000, rb(0xCC0000), "Intro"));
    CHECK(w.rekordbox()[2] == cue(7, 9000, rb(0xCC00CC)));
    CHECK_FALSE(w.leftovers());
    w.settled();
}

TEST_CASE("adding, moving, renaming, recoloring and deleting go both ways") {
    World w;
    w.in_serato({{0, cue(0, 1000, 0xCC0000, "a")}, {1, cue(1, 2000, 0x00CC00, "b")}});
    w.sync();
    auto step_from = [&](bool serato, std::vector<CueEdit> e) {
        serato ? w.in_serato(e) : w.in_rekordbox(e);
        auto r = w.sync();
        CHECK((serato ? r.to_rekordbox : r.to_serato) == 1);
        CHECK((serato ? r.to_serato : r.to_rekordbox) == 0);
        CHECK(r.conflicts == 0);
        w.settled();
    };
    step_from(true, {{4, cue(4, 5000)}});
    CHECK(w.rekordbox().size() == 3);
    step_from(true, {{0, cue(0, 1500, 0xCC0000, "a")}});
    CHECK(w.rekordbox()[0].ms == 1500);
    step_from(true, {{0, cue(0, 1500, 0x0000CC, "new")}});
    CHECK(w.rekordbox()[0] == cue(0, 1500, rb(0x0000CC), "new"));
    step_from(true, {{4, {}}});
    CHECK(w.rekordbox().size() == 2);
    step_from(false, {{5, cue(5, 6000, 0xE62828, "r")}});
    CHECK(w.serato()[2] == cue(5, 6000, 0xCC0000, "r"));
    step_from(false, {{5, cue(5, 6100, 0xE62828, "r")}});
    CHECK(w.serato()[2].ms == 6100);
    step_from(false, {{1, {}}});
    CHECK(w.serato().size() == 2);
}

TEST_CASE("a conflict goes to the primary program and can be switched") {
    for (Side primary : {Side::serato, Side::rekordbox}) {
        World w;
        w.in_serato({{0, cue(0, 1000)}});
        w.sync();
        w.in_serato({{0, cue(0, 2000)}});
        w.in_rekordbox({{0, cue(0, 3000, rb(0xCC0000))}});
        SyncOptions o;
        o.primary = primary;
        CHECK(w.sync(o).conflicts == 1);
        int won = primary == Side::serato ? 2000 : 3000;
        CHECK(w.serato()[0].ms == won);
        CHECK(w.rekordbox()[0].ms == won);
        w.settled();
        for (int back = 0; back < 2; back++) {
            {
                Engine e(w.root / "data", w.db);
                auto c = e.conflicts();
                REQUIRE(c.size() == 1);
                CHECK(c[0].serato->ms == 2000);
                CHECK(c[0].rekordbox->ms == 3000);
                e.switch_conflict(c[0].id);
            }
            w.sync(o);
            CHECK(w.serato()[0].ms == (back ? won : 5000 - won));
            CHECK(w.rekordbox()[0].ms == (back ? won : 5000 - won));
            w.settled();
        }
    }
}

TEST_CASE("large deletions ask first") {
    World w(12);
    for (int i = 0; i < 12; i++) w.in_serato({{0, cue(0, 1000)}}, i);
    w.sync();
    for (int i = 0; i < 11; i++) w.in_serato({{0, {}}}, i);
    auto before = load(w.db);
    auto r = w.sync();
    CHECK(r.ask_deletes);
    CHECK(r.deletes == 11);
    CHECK((load(w.db) == before));
    w.in_serato({{0, cue(0, 1000)}}, 0);
    r = w.sync(); // ten is fine
    CHECK_FALSE(r.ask_deletes);
    CHECK(r.to_rekordbox == 10);
    w.in_serato({{0, {}}}, 0);
    SyncOptions o;
    o.allow_deletes = true;
    CHECK(w.sync(o).to_rekordbox == 1);
    w.settled();
}

TEST_CASE("missing cues are only a deletion when the user deleted them") {
    World w;
    w.in_serato({{0, cue(0, 1000)}});
    w.sync();
    SUBCASE("the Serato tags are gone") {
        save(w.songs[0], mp3(3, 100));
        auto r = w.sync();
        CHECK(r.problems.size() == 1);
        CHECK(w.rekordbox().size() == 1);
        Engine(w.root / "data", w.db).forget(w.songs[0]);
        CHECK(w.sync().to_serato == 1);
        w.settled();
    }
    SUBCASE("the Serato tags are damaged") {
        Bytes b = load(w.songs[0]);
        const char k[] = "Serato Markers2";
        auto at = std::search(b.begin(), b.end(), k, k + 15);
        REQUIRE(at != b.end());
        for (int i = 20; i < 40; i++) at[i] = '!';
        save(w.songs[0], b);
        CHECK(w.sync().problems.size() == 1);
        CHECK(w.rekordbox().size() == 1);
        CHECK((load(w.songs[0]) == b));
    }
    SUBCASE("the track was removed from rekordbox, then added again") {
        auto sql = [&](const char* q) { Db d = Db::open_rekordbox(w.db, true); d.exec(q); d.query("PRAGMA wal_checkpoint(TRUNCATE)"); };
        sql("DELETE FROM djmdContent");
        auto r = w.sync();
        CHECK(r.not_in_rekordbox.size() == 1);
        CHECK(w.serato().size() == 1);
        sql("DELETE FROM djmdCue");
        sql("DELETE FROM contentCue");
        sql(("INSERT INTO djmdContent (ID, FolderPath, Title, FileType, UUID) VALUES ('77','" + w.songs[0].generic_string() + "','t',1,'u77')").c_str());
        r = w.sync();
        CHECK(r.to_rekordbox == 1);
        CHECK(w.serato().size() == 1);
        w.settled();
    }
    SUBCASE("the file or the folder is gone") {
        fs::rename(w.songs[0], w.root / "elsewhere.mp3");
        w.sync();
        CHECK(w.rekordbox().size() == 1);
        fs::rename(w.music, w.root / "unplugged");
        CHECK_THROWS_WITH(w.sync(), doctest::Contains("not there"));
        CHECK(w.rekordbox().size() == 1);
    }
}

TEST_CASE("changes for rekordbox wait until it is closed") {
    World w;
    w.in_serato({{0, cue(0, 1000)}, {1, cue(1, 2000)}});
    w.sync();
    w.in_serato({{0, {}}, {2, cue(2, 3000)}});
    w.in_rekordbox({{4, cue(4, 5000)}});
    FakeProgram open(w.root);
    rekordbox_exe = open.name.c_str();
    auto db = load(w.db);
    auto r = w.sync();
    CHECK(r.to_serato == 1); // this half goes ahead
    CHECK(r.waiting == 2);
    CHECK((load(w.db) == db));
    CHECK(w.sync().waiting == 2); // still waiting, and nothing is lost by syncing again
    HANDLE cancel = CreateEventW(nullptr, TRUE, TRUE, nullptr);
    CHECK_FALSE(wait_for_exit(open.name.c_str(), cancel));
    CloseHandle(cancel);
    std::jthread closer([&] { Sleep(200); open.close(); });
    CHECK(wait_for_exit(open.name.c_str(), nullptr));
    closer.join();
    r = w.sync();
    CHECK(r.waiting == 0);
    CHECK(r.to_rekordbox == 2);
    CHECK(w.rekordbox().size() == 3);
    CHECK(w.serato().size() == 3);
    w.settled();
}

TEST_CASE("Serato saving old cues over a sync is noticed") {
    World w;
    w.in_serato({{0, cue(0, 1000)}});
    w.sync();
    FakeProgram open(w.root);
    serato_exe = open.name.c_str();
    w.in_rekordbox({{3, cue(3, 4000, rb(0xCC0000))}});
    CHECK(w.sync().serato_open);
    REQUIRE(w.serato().size() == 2);
    w.in_serato({{3, {}}}); // what a deck with the old cues does
    auto r = w.sync();
    CHECK(r.put_back == 1);
    CHECK(w.serato().size() == 2);
    CHECK(w.rekordbox().size() == 2);
    w.in_serato({{3, {}}}); // again: the user means it
    r = w.sync();
    CHECK(r.put_back == 0);
    CHECK(w.rekordbox().size() == 1);
    // Once Serato is closed and the cue is still there, removing it is an ordinary deletion.
    w.in_rekordbox({{3, cue(3, 4000, rb(0xCC0000))}});
    w.sync();
    open.close();
    w.sync();
    w.in_serato({{3, {}}});
    CHECK(w.sync().to_rekordbox == 1);
    CHECK(w.rekordbox().size() == 1);
    w.settled();
}

TEST_CASE("a restored sync is not undone by the next one") {
    World w;
    w.in_serato({{0, cue(0, 1000)}, {1, cue(1, 2000)}});
    w.sync();
    w.in_serato({{0, {}}});
    w.in_rekordbox({{1, cue(1, 2500, rb(0xCC0000))}});
    Bytes song = load(w.songs[0]), db = load(w.db);
    auto r = w.sync();
    CHECK(w.rekordbox().size() == 1);
    auto x = Engine(w.root / "data", w.db).restore(r.snapshot);
    CHECK(x.problems.empty());
    CHECK((load(w.songs[0]) == song));
    CHECK((load(w.db) == db));
    r = w.sync();
    CHECK(r.conflicts == 0);
    CHECK(w.serato().size() == 2);          // the deletion that was undone is not repeated
    CHECK(w.rekordbox().size() == 2);
    CHECK(w.serato()[1].ms == 2500);        // the move is still the newer edit
    w.settled();
    // Restoring the restore.
    auto snaps = list_snapshots(w.root / "data" / "snapshots");
    CHECK(Engine(w.root / "data", w.db).history().size() == 3);
    CHECK(snaps.size() == 4);
}

TEST_CASE("one bad track does not stop the others") {
    World w(4);
    for (int i = 0; i < 4; i++) w.in_rekordbox({{0, cue(0, 1000 + i, rb(0xCC0000))}}, i);
    SetFileAttributesW(w.songs[0].c_str(), FILE_ATTRIBUTE_READONLY);
    save(w.songs[1], Bytes(5000, 0));
    HANDLE h = CreateFileW(w.songs[2].c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    save(w.music / "video.ogg", Bytes(5000, 0));
    auto r = w.sync();
    CHECK(r.to_serato == 1);
    CHECK(r.problems.size() == 4);
    CHECK(w.serato(3).size() == 1);
    CloseHandle(h);
    SetFileAttributesW(w.songs[0].c_str(), FILE_ATTRIBUTE_NORMAL);
    CHECK(w.sync().to_serato == 2);
    CHECK_FALSE(w.leftovers());
}

TEST_CASE("a file that is only briefly in use is written after all") {
    World w;
    w.in_rekordbox({{0, cue(0, 1000)}});
    HANDLE h = CreateFileW(w.songs[0].c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    std::jthread later([&] { Sleep(400); CloseHandle(h); });
    auto r = w.sync();
    CHECK(r.to_serato == 1);
    CHECK(r.problems.empty());
}

TEST_CASE("a sync can fail or be cancelled at any point and be finished later") {
    static const char* at;
    static std::atomic<bool> cancel;
    static fs::path db;
    cancel = false;
    World w(3);
    for (int i = 0; i < 3; i++) { w.in_serato({{0, cue(0, 1000)}}, i); w.in_rekordbox({{1, cue(1, 2000, rb(0xCC0000))}}, i); }
    SyncOptions o;
    SUBCASE("full disk") {
        std::vector<const char*> points;
        SUBCASE("music") { points = {"file half written", "file recorded"}; }
        SUBCASE("database") { points = {"database recorded", "database copied"}; }
        for (const char* p : points) {
            CAPTURE(std::string(p));
            at = p;
            fault_point = [](const char* where) { if (!strcmp(where, at)) throw_file_error("write", "x", ERROR_DISK_FULL); };
            auto r = w.sync();
            CHECK(r.problems.size() + r.rekordbox_problem.size() > 0);
            CHECK_FALSE(w.leftovers());
        }
    }
    SUBCASE("cancelled after the first file") {
        o.cancel = &cancel;
        fault_point = [](const char* where) { if (!strcmp(where, "file replaced")) cancel = true; };
        auto r = w.sync(o);
        CHECK(r.cancelled);
        CHECK(r.to_serato == 1);
        CHECK(r.to_rekordbox == 0);
    }
    SUBCASE("rekordbox is used in the middle of the sync") {
        db = w.db;
        fault_point = [](const char* where) {
            if (strcmp(where, "between the two programs")) return;
            Db d = Db::open_rekordbox(db, true);
            d.exec("UPDATE djmdContent SET Title='edited'");
            d.query("PRAGMA wal_checkpoint(TRUNCATE)");
        };
        auto r = w.sync();
        CHECK(r.rekordbox_problem.find("changed") != std::string::npos);
        CHECK(r.to_rekordbox == 0);
    }
    fault_point = nullptr;
    auto r = w.sync();
    CHECK(r.problems.empty());
    CHECK(r.conflicts == 0);
    for (int i = 0; i < 3; i++) { CHECK(w.serato(i).size() == 2); CHECK(w.rekordbox(i).size() == 2); }
    w.settled();
}

TEST_CASE("a rekordbox library DJSync does not know is only read") {
    World w;
    { Db d = Db::open_rekordbox(w.db, true); d.exec("UPDATE djmdProperty SET DBVersion='7000'"); d.query("PRAGMA wal_checkpoint(TRUNCATE)"); }
    w.in_serato({{0, cue(0, 1000)}});
    Bytes db = load(w.db);
    auto r = w.sync();
    CHECK(r.rekordbox_problem.find("version") != std::string::npos);
    CHECK(r.to_rekordbox == 0);
    CHECK((load(w.db) == db));
}

TEST_CASE("only one DJSync works on the same data") {
    World w;
    Engine e(w.root / "data", w.db);
    CHECK_THROWS_WITH(Engine(w.root / "data", w.db), doctest::Contains("already running"));
}

TEST_CASE("only the M4A timing that was measured is used") {
    TempDir d;
    save(d.p / "a.m4a", m4a(true, 5));
    CHECK_THROWS_WITH(m4a_offset_ms(d.p / "a.m4a"), doctest::Contains("M4A"));
    auto offset = [&](int skip, uint32_t rate, const char* codec, const char* extra = "") {
        Bytes elst{0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 9}, mdhd(12), stsd(8);
        put_be32(elst, uint32_t(skip)); put_be32(elst, 0x10000);
        put_be32(mdhd, rate); mdhd.resize(24);
        put(stsd, View(atom(codec, Bytes(28))));
        Bytes media = atom("mdia", cat({atom("mdhd", mdhd), atom("minf", atom("stbl", atom("stsd", stsd)))})), text;
        put(text, extra);
        save(d.p / "b.m4a", cat({atom("ftyp", Bytes{'M', '4', 'A', ' '}), atom("moov", cat({atom("trak", skip < 0 ? media : cat({atom("edts", atom("elst", elst)), media})), atom("free", text)})), atom("mdat", Bytes(50))}));
        return m4a_offset_ms(d.p / "b.m4a");
    };
    CHECK(offset(-1, 44100, "mp4a") == 48);
    CHECK(offset(0, 44100, "mp4a") == 48);
    CHECK(offset(1024, 44100, "mp4a") == 71);
    CHECK(offset(2112, 44100, "mp4a") == 96);
    CHECK_THROWS(offset(1600, 44100, "mp4a"));
    CHECK_THROWS(offset(0, 48000, "mp4a"));
    CHECK_THROWS(offset(0, 44100, "alac"));
    CHECK_THROWS(offset(0, 44100, "mp4a", "iTunSMPB"));
}

// Slow to set up, so it only runs when asked for: djsync-tests -ns -tc="speed*"
TEST_CASE("speed with 5,000 tracks" * doctest::skip()) {
    World w(5000);
    w.in_serato({{0, cue(0, 1000)}, {1, cue(1, 2000)}, {2, cue(2, 3000)}, {5, cue(5, 4000)}});
    for (size_t i = 1; i < w.songs.size(); i++) fs::copy_file(w.songs[0], w.songs[i], fs::copy_options::overwrite_existing);
    auto time = [&](std::string what, auto f) { auto t = GetTickCount64(); f(); MESSAGE(what << ": " << GetTickCount64() - t << " ms"); };
    time("first sync, 20,000 cues to rekordbox", [&] { CHECK(w.sync().to_rekordbox == 20000); });
    MESSAGE("rekordbox database: " << fs::file_size(w.db) / 1000000 << " MB");
    for (int i = 0; i < 3; i++) time("nothing changed", [&] { auto r = w.sync(); CHECK(r.read == 0); CHECK(r.to_serato + r.to_rekordbox == 0); });
}

// ---- crashes ----

namespace {

struct Child { PROCESS_INFORMATION p{}; };
Child start_sync(const fs::path& root, const std::string& point, int nth) {
    wchar_t me[MAX_PATH];
    GetModuleFileNameW(nullptr, me, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(me) + L"\" --crash \"" + root.wstring() + L"\" \"" + std::wstring(point.begin(), point.end()) + L"\" " + std::to_wstring(nth);
    Child c;
    STARTUPINFOW s{sizeof s};
    REQUIRE(CreateProcessW(me, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &s, &c.p));
    return c;
}
DWORD finish(Child& c) {
    REQUIRE(WaitForSingleObject(c.p.hProcess, 60000) == WAIT_OBJECT_0);
    DWORD code = 0;
    GetExitCodeProcess(c.p.hProcess, &code);
    CloseHandle(c.p.hThread);
    CloseHandle(c.p.hProcess);
    return code;
}

struct CrashWorld : World {
    std::vector<Fingerprint> prints;
    CrashWorld() : World(3) {
        for (int i = 0; i < 3; i++) in_serato({{0, cue(0, 1000, 0xCC0000, "s")}, {1, cue(1, 1500)}}, i);
        in_rekordbox_all({{4, cue(4, 2000, rb(0x00CC00), "r")}});
        sync();
        for (int i = 0; i < 3; i++) {
            in_serato({{0, {}}, {2, cue(2, 3000)}}, i);
            prints.push_back(fingerprint(songs[size_t(i)]));
        }
        in_rekordbox_all({{4, {}}, {5, cue(5, 4000, rb(0x00CC00))}});
    }
    void check_recovered() {
        // Right after the crash, a file is whole or its original is beside it.
        for (auto& s : songs) CHECK((fs::exists(s) || fs::exists(s.wstring() + kOldSuffix)));
        CHECK((fs::exists(db) || fs::exists(db.wstring() + kOldSuffix)));
        CHECK(Engine(root / "data", db).repairs().empty());
        auto r = sync();
        CHECK(r.conflicts == 0);
        CHECK(r.problems.empty());
        for (int i = 0; i < 3; i++) {
            for (auto& side : {serato(i), rekordbox(i)}) {
                REQUIRE(side.size() == 3);
                CHECK(side[0].slot == 1);
                CHECK(side[1].slot == 2);
                CHECK(side[2].slot == 5);
            }
            CHECK(fingerprint(songs[size_t(i)]) == prints[size_t(i)]);
        }
        CHECK_FALSE(leftovers());
        settled();
    }
};

} // namespace

static void kill_at(std::initializer_list<const char*> points) {
    for (const char* point : points) {
        CAPTURE(std::string(point));
        CrashWorld w;
        Child c = start_sync(w.root, point, std::string(point).rfind("file", 0) == 0 ? 2 : 1);
        CHECK(finish(c) == 9);
        w.check_recovered();
    }
}
TEST_CASE("killed at each step of writing a music file") { kill_at({"file half written", "file written", "file recorded", "file replaced", "between the two programs"}); }
TEST_CASE("killed at each step of writing the rekordbox database") { kill_at({"database recorded", "database copied", "database ready", "database replaced", "before remembering"}); }

// Two cases, so they can run side by side.
static void kill_whenever() {
    DWORD whole;
    {
        CrashWorld w;
        ULONGLONG t = GetTickCount64();
        Child c = start_sync(w.root, "none", 1);
        CHECK(finish(c) == 0);
        whole = DWORD(GetTickCount64() - t);
        w.settled();
    }
    int killed = 0;
    constexpr int kRuns = 8;
    for (int i = 0; i < kRuns; i++) {
        CrashWorld w;
        Child c = start_sync(w.root, "none", 1);
        Sleep(whole * DWORD(i) / kRuns + random_u32() % (whole / kRuns + 1)); // spread over the whole sync
        TerminateProcess(c.p.hProcess, 9);
        killed += finish(c) == 9;
        w.check_recovered();
    }
    MESSAGE("a sync takes " << whole << " ms; killed before it finished: " << killed << " of " << kRuns);
    CHECK(killed > 0);
}
TEST_CASE("killed at random moments, part 1") { kill_whenever(); }
TEST_CASE("killed at random moments, part 2") { kill_whenever(); }

int main(int argc, char** argv) {
    if (argc > 1 && !strcmp(argv[1], "--sleep")) { Sleep(60000); return 0; }
    if (argc == 5 && !strcmp(argv[1], "--crash")) {
        static std::string point = argv[3];
        static int left = atoi(argv[4]);
        fault_point = [](const char* where) { if (point == where && --left == 0) TerminateProcess(GetCurrentProcess(), 9); };
        rekordbox_exe = serato_exe = kNoRekordbox;
        fs::path root = argv[2];
        try { Engine(root / "data", root / "rb" / "master.db").sync(root / "music", {}); } catch (...) { return 1; }
        return 0;
    }
    return doctest::Context(argc, argv).run();
}
