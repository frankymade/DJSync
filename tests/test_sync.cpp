#define DOCTEST_CONFIG_IMPLEMENT
#include "fixtures.hpp"
#include "core/rbxml.hpp"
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
    // Serato saves a comment: the same music and cues, with another comment in the tag. An empty one is no comment.
    void say(const std::string& text, int i = 0) {
        std::vector<CueEdit> keep;
        for (auto& c : serato(i)) keep.push_back({c.slot, c});
        Bytes b = mp3(3, 0), f;
        if (!text.empty()) { put(f, "COMM"); put_be32(f, uint32_t(text.size() + 5)); f.insert(f.end(), {0, 0, 3, 'e', 'n', 'g', 0}); put(f, text); }
        const size_t n = (size_t(b[8]) << 7 | b[9]) + f.size();
        b[8] = uint8_t(n >> 7); b[9] = uint8_t(n & 127);
        b.insert(b.begin() + 10, f.begin(), f.end());
        save(songs[size_t(i)], b);
        if (!keep.empty()) in_serato(keep, i);
    }
    std::string comment(int i = 0) { return RekordboxProvider(db, root / "look").read({songs[size_t(i)]})[0].comment; }
    void type(const std::string& text, int i = 0) { rb_sql("UPDATE djmdContent SET Commnt='" + text + "' WHERE ID='" + std::to_string(i + 1) + "'"); } // the user, in rekordbox
    void rb_sql(const std::string& q) { Db d = Db::open_rekordbox(db, true); d.exec(q); d.query("PRAGMA wal_checkpoint(TRUNCATE)"); }
    std::vector<Db::Row> rb_query(const std::string& q) {
        fs::create_directories(root / "look");
        fs::path copy = root / "look" / "q.db";
        fs::copy_file(db, copy, fs::copy_options::overwrite_existing);
        auto v = Db::open_rekordbox(copy).query(q);
        std::error_code e;
        for (const char* x : {"", "-wal", "-shm"}) fs::remove(copy.string() + x, e);
        return v;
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
        CHECK(r.to_serato + r.to_rekordbox + r.conflicts + r.waiting + r.comments + r.waiting_comments == 0);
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

TEST_CASE("the end of a program is noticed at once") {
    TempDir tmp;
    for (int i = 0; i < 25; i++) {
        FakeProgram p(tmp.p);
        CHECK(process_running(p.name.c_str()));
        p.close();
        CHECK_FALSE(process_running(p.name.c_str()));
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
    CHECK(Engine(w.root / "data", w.db).history().size() == 4); // the restore has a line of its own
    CHECK(snaps.size() == 4);
}

TEST_CASE("comments go from Serato to rekordbox and never replace the user's own") {
    World w(4);
    w.say("into song 1", 0);
    w.say("from Serato", 1);
    w.type("my own", 1);
    w.say("the same", 2);
    w.type("the same ", 2); // rekordbox read it from the file, with a space after it
    w.in_serato({{0, cue(0, 1000)}}, 0);
    const Bytes songs[] = {load(w.songs[0]), load(w.songs[1])};
    SyncOptions look;
    look.preview = true;
    auto r = w.sync(look);
    CHECK((r.comments == 1 && r.to_rekordbox == 1 && r.waiting_comments == 0));
    CHECK(w.comment(0) == "");
    r = w.sync();
    CHECK(r.problems.empty());
    CHECK((r.comments == 1 && r.to_rekordbox == 1));
    CHECK(w.comment(0) == "into song 1");
    CHECK(w.comment(1) == "my own");
    CHECK(w.comment(2) == "the same ");
    CHECK((load(w.songs[0]) == songs[0]));
    CHECK((load(w.songs[1]) == songs[1]));
    CHECK(Engine(w.root / "data", w.db).history()[0].comments == 1);
    // As rekordbox saves a typed comment. The cue took two numbers of the change counter first.
    CHECK((w.rb_query("SELECT TrackInfoUpdated, CueUpdated, rb_local_usn FROM djmdContent WHERE ID='1'")[0] == Db::Row{"3", "1", "104"}));
    CHECK((w.rb_query("SELECT int_1 FROM agentRegistry")[0] == Db::Row{"104"}));
    CHECK((w.rb_query("SELECT TrackInfoUpdated, CueUpdated, rb_local_usn, updated_at FROM djmdContent WHERE ID='2'")[0] == Db::Row{"2", {}, {}, {}}));
    w.settled();

    // A later change in Serato follows, also where rekordbox had the comment already.
    w.say("into song 2 (it's \xC3\xA9)", 0);
    w.say("changed", 2);
    CHECK(w.sync().comments == 2);
    CHECK(w.comment(0) == "into song 2 (it's \xC3\xA9)");
    CHECK(w.comment(2) == "changed");
    w.settled();

    // What the user types in rekordbox stays, whatever Serato does afterwards.
    w.type("typed", 0);
    w.settled();
    w.say("into song 3", 0);
    CHECK(w.sync().comments == 0);
    CHECK(w.comment(0) == "typed");
    // Clearing it lets the next one in, but one that was cleared is not brought back.
    w.type("", 0);
    CHECK(w.sync().comments == 1);
    CHECK(w.comment(0) == "into song 3");
    w.type("", 0);
    CHECK(w.sync().comments == 0);
    CHECK(w.comment(0) == "");
    w.settled();
    // Removed in Serato: rekordbox keeps it.
    w.say("", 2);
    CHECK(w.sync().comments == 0);
    CHECK(w.comment(2) == "changed");
    // Removed from rekordbox and added again: a new, empty entry.
    for (const char* t : {"djmdCue", "contentCue"}) w.rb_sql(std::string("DELETE FROM ") + t);
    w.rb_sql("UPDATE djmdContent SET ID='9', UUID='u9' WHERE ID='1'");
    CHECK(w.sync().comments == 1);
    CHECK(w.comment(0) == "into song 3");
    w.settled();
}

TEST_CASE("comments wait for rekordbox and can be taken back") {
    World w(2);
    w.say("one", 0);
    w.say("two", 1);
    {
        FakeProgram open(w.root);
        rekordbox_exe = open.name.c_str();
        auto r = w.sync();
        CHECK((r.waiting_comments == 2 && r.waiting_tracks == 2 && r.waiting == 0 && r.comments == 0));
        CHECK((r.views[0].waiting && r.views[0].copy_comment && r.views[0].comment == (r.views[0].file == w.songs[0] ? "one" : "two")));
        CHECK(r.snapshot.empty());
        rekordbox_exe = kNoRekordbox;
    }
    const Bytes db = load(w.db);
    auto r = w.sync();
    CHECK((r.comments == 2 && !r.views[0].copy_comment && r.views[0].rekordbox_comment == r.views[0].comment));
    SUBCASE("exactly") {
        CHECK(Engine(w.root / "data", w.db).restore(r.snapshot).problems.empty());
        CHECK((load(w.db) == db));
        // And the restore too.
        auto h = Engine(w.root / "data", w.db).history();
        CHECK(Engine(w.root / "data", w.db).restore(h[0].snapshot).problems.empty());
        CHECK(w.comment(0) == "one");
        w.settled();
    }
    SUBCASE("after rekordbox was used, but not over what the user typed since") {
        w.type("typed since", 1);
        auto x = Engine(w.root / "data", w.db).restore(r.snapshot);
        CHECK((x.problems.empty() && x.database));
        CHECK(w.comment(0) == "");
        CHECK(w.comment(1) == "typed since");
        CHECK((w.rb_query("SELECT Title FROM djmdContent WHERE ID='1'")[0] == Db::Row{"t"}));
        CHECK(w.sync().comments == 1); // like a cue that was taken back
        CHECK(w.comment(1) == "typed since");
        w.settled();
    }
    SUBCASE("with a backup from before there were comments") {
        { Db d = Db::open_own(r.snapshot / "snapshot.db"); d.exec("DROP TABLE comments"); d.exec("DROP TABLE old_comments"); }
        w.rb_sql("UPDATE djmdContent SET Title='used'");
        CHECK(Engine(w.root / "data", w.db).restore(r.snapshot).problems.empty());
        CHECK(w.comment(0) == "one");
        w.settled();
    }
}

TEST_CASE("comments are found after updating from a version that did not read them") {
    World w(2);
    w.say("hello", 1);
    for (int i = 0; i < 2; i++) w.in_serato({{0, cue(0, 1000)}}, i);
    w.sync();
    w.type("", 1);
    {
        Db d = Db::open_own(w.root / "data" / "djsync.db");
        d.exec("DROP TABLE comments");
        d.exec("ALTER TABLE files DROP COLUMN comment");
        d.exec("ALTER TABLE history DROP COLUMN comments");
        d.exec("PRAGMA user_version=2");
    }
    CHECK(Engine(w.root / "data", w.db).history().size() == 1);
    auto r = w.sync();
    CHECK((r.read == 2 && r.comments == 1 && r.to_serato + r.to_rekordbox + r.conflicts == 0));
    CHECK(w.comment(1) == "hello");
    w.settled();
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

TEST_CASE("a rekordbox database that is only briefly in use is written after all") {
    World w;
    w.in_serato({{0, cue(0, 1000)}});
    HANDLE h = CreateFileW(w.db.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); // can be read, but not replaced
    std::jthread later([&] { Sleep(1500); CloseHandle(h); });
    auto r = w.sync();
    CHECK(r.rekordbox_problem == "");
    CHECK(r.to_rekordbox == 1);
    CHECK_FALSE(w.leftovers());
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
    SUBCASE("cancelled before anything is written") { // it must not claim what it only planned
        o.cancel = &cancel;
        o.progress = [](const SyncProgress& p) { if (!strcmp(p.stage, "Reading rekordbox cues")) cancel = true; };
        auto r = w.sync(o);
        CHECK(r.cancelled);
        CHECK(r.to_serato + r.to_rekordbox + r.conflicts == 0);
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

TEST_CASE("the music folder disappearing during a sync loses nothing") {
    static fs::path music, away;
    static const char* at;
    World w(4);
    for (int i = 0; i < 4; i++) { w.in_serato({{0, cue(0, 1000)}}, i); w.in_rekordbox({{1, cue(1, 2000, rb(0xCC0000))}}, i); }
    music = w.music; away = w.root / "unplugged";
    SUBCASE("while music files are written") { at = "file replaced"; }
    SUBCASE("between the two programs") { at = "between the two programs"; }
    SUBCASE("while the backup is made") { at = "backup half made"; }
    fault_point = [](const char* where) { if (!strcmp(where, at) && !fs::exists(away)) fs::rename(music, away); };
    SyncReport r;
    try { r = w.sync(); } catch (const std::exception& e) { r.problems.push_back({w.music, e.what()}); }
    fault_point = nullptr;
    REQUIRE(fs::exists(away));
    CHECK(r.problems.size() + r.rekordbox_problem.size() > 0);
    // Still unplugged: DJSync says so and must not take it for deleted cues.
    const Bytes lib = load(w.db);
    try { r = w.sync(); CHECK(r.to_serato + r.to_rekordbox == 0); } catch (const std::exception& e) { CHECK(std::string(e.what()) != ""); }
    CHECK((load(w.db) == lib));
    fs::rename(away, music);
    r = w.sync();
    CHECK(r.problems.empty());
    CHECK(r.conflicts == 0);
    for (int i = 0; i < 4; i++) { CHECK(w.serato(i).size() == 2); CHECK(w.rekordbox(i).size() == 2); }
    CHECK_FALSE(w.leftovers());
    w.settled();
}

TEST_CASE("a disk that fills up while the backup is made changes nothing") {
    World w(2);
    for (int i = 0; i < 2; i++) { w.in_serato({{0, cue(0, 1000)}}, i); w.in_rekordbox({{1, cue(1, 2000, rb(0xCC0000))}}, i); }
    const Bytes lib = load(w.db), song = load(w.songs[0]);
    fault_point = [](const char* where) { if (!strcmp(where, "backup half made")) throw_file_error("write", "x", ERROR_DISK_FULL); };
    std::string says;
    try { auto r = w.sync(); says = r.rekordbox_problem + (r.problems.empty() ? "" : r.problems[0].text); } catch (const std::exception& e) { says = e.what(); }
    fault_point = nullptr;
    CAPTURE(says);
    CHECK(says != "");
    CHECK((load(w.db) == lib));
    CHECK((load(w.songs[0]) == song));
    CHECK(w.sync().problems.empty());
    w.settled();
}

TEST_CASE("an empty folder and a missing rekordbox library are no crash") {
    World w(0);
    auto r = w.sync();
    CHECK(r.tracks == 0);
    CHECK(r.problems.empty());
    CHECK(r.snapshot.empty());
    World x;
    x.in_serato({{0, cue(0, 1000)}});
    const Bytes song = load(x.songs[0]);
    fs::remove_all(x.root / "rb");
    std::string says;
    try { says = x.sync().rekordbox_problem; } catch (const std::exception& e) { says = e.what(); }
    CAPTURE(says);
    CHECK(says != "");
    CHECK((load(x.songs[0]) == song));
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
TEST_CASE("titles, artists and lengths are read from every kind of file") {
    TempDir d;
    auto frame = [](const char* id, uint8_t enc, const Bytes& text) { Bytes b; put(b, id); put_be32(b, uint32_t(text.size() + 1)); b.insert(b.end(), {0, 0, enc}); put(b, View(text)); return b; };
    auto tag = [](const Bytes& f) { Bytes t{'I', 'D', '3', 3, 0, 0, 0, 0, uint8_t(f.size() >> 7), uint8_t(f.size() & 127)}; put(t, View(f)); return t; };
    auto text = [](const char* s) { Bytes b; put(b, s); return b; };
    auto look = [&](const char* name, const Bytes& b) { save(d.p / name, b); return SeratoProvider().read({d.p / name})[0]; };
    // UTF-16 with a pair of surrogates, and Latin-1.
    auto m = look("a.mp3", cat({tag(cat({frame("TIT2", 1, {0xFF, 0xFE, 0x1C, 0x59, 0x3D, 0xD8, 0x00, 0xDE}), frame("TPE1", 0, {'J', 'o', 's', 0xE9})})), mpeg_audio()}));
    CHECK(m.title == "\xE5\xA4\x9C\xF0\x9F\x98\x80");
    CHECK(m.artist == "Jos\xC3\xA9");
    CHECK(m.seconds == doctest::Approx(20 * 417 * 8 / 128000.0));
    auto w = look("a.wav", [] { Bytes f, c, b; put(c, "WAVE"); put(c, "fmt "); le32(c, 16); Bytes v; v.insert(v.end(), {1, 0, 2, 0}); le32(v, 44100); le32(v, 1000); v.insert(v.end(), {4, 0, 16, 0}); put(c, View(v));
        put(c, "data"); le32(c, 2500); c.resize(c.size() + 2500); put(f, "INFOINAM"); le32(f, 3); put(f, "abc"); f.push_back(0); put(c, "LIST"); le32(c, uint32_t(f.size())); put(c, View(f)); put(b, "RIFF"); le32(b, uint32_t(c.size())); put(b, View(c)); return b; }());
    CHECK(w.title == "abc");
    CHECK(w.seconds == doctest::Approx(2.5));
    CHECK(read_serato_tags((save(d.p / "a.flac", flac(100, true)), d.p / "a.flac")).title == "abc");
    CHECK(read_serato_tags((save(d.p / "a.m4a", m4a(true, 50)), d.p / "a.m4a")).title == "hi");
    // Comments: only the one without a label, which is the one Serato shows. Notes that iTunes and converters add have one.
    auto comm = [&](uint8_t enc, const Bytes& label_and_text) { return frame("COMM", enc, cat({text("eng"), label_and_text})); };
    auto said = [&](const Bytes& frames) { return look("c.mp3", cat({tag(frames), mpeg_audio()})); };
    CHECK(said(cat({comm(0, {'n', 0, 'b', 'a', 'd'}), comm(0, {0, 'J', 'o', 's', 0xE9})})).comment == "Jos\xC3\xA9");
    CHECK(said(comm(1, {0xFF, 0xFE, 0, 0, 0xFF, 0xFE, 0x1C, 0x59, 'a', 0})).comment == "\xE5\xA4\x9C" "a");
    CHECK(said(comm(3, {0, 'a', '\r', '\n', 'b', ' '})).comment == "a  b");
    CHECK(said(comm(0, {'i', 'T', 'u', 'n', 'N', 'O', 'R', 'M', 0, '1'})).comment == "");
    for (const Bytes& broken : {frame("COMM", 0, {}), frame("COMM", 1, {'e', 'n', 'g', 0xFF}), comm(0, {'n', 'o'})}) {
        auto x = said(cat({broken, frame("TIT2", 0, text("still"))}));
        CHECK((x.problem.empty() && x.comment.empty() && x.title == "still"));
    }
    CHECK(read_serato_tags((save(d.p / "c.aif", riff(false, tag(comm(0, {0, 'h', 'i'})))), d.p / "c.aif")).comment == "hi");
    // In a FLAC file Serato shows DESCRIPTION, and COMMENT only without one.
    auto vorbis = [&](std::initializer_list<const char*> fields) {
        Bytes c, b;
        le32(c, 0); le32(c, uint32_t(fields.size()));
        for (auto* f : fields) { le32(c, uint32_t(strlen(f))); put(c, f); }
        put(b, "fLaC"); b.insert(b.end(), {0, 0, 0, 34}); put(b, View(noise(34, 3))); b.insert(b.end(), {0x84, 0, 0, uint8_t(c.size())}); put(b, View(c)); put(b, View(noise(500, 4)));
        save(d.p / "c.flac", b);
        return read_serato_tags(d.p / "c.flac").comment;
    };
    CHECK(vorbis({"TITLE=t", "comment=x"}) == "x");
    CHECK(vorbis({"COMMENT=x", "Description=y"}) == "y");
    CHECK(vorbis({"DESCRIPTION=y", "COMMENT= "}) == "y");
    CHECK(vorbis({"COMMENT= "}) == "");
    CHECK(vorbis({"TITLE=t"}) == "");
    Bytes mp = m4a(true, 50);
    const Bytes nam = text("\xA9nam"), cmt = text("\xA9" "cmt");
    std::copy(cmt.begin(), cmt.end(), std::search(mp.begin(), mp.end(), nam.begin(), nam.end()));
    CHECK(read_serato_tags((save(d.p / "c.m4a", mp), d.p / "c.m4a")).comment == "hi");
    // Damaged text never reaches the screen as it is.
    CHECK(look("b.mp3", cat({tag(frame("TIT2", 3, {'a', '\n', 0xC3})), mpeg_audio()})).title == "a \xC3\x83");
    CHECK(look("c.mp3", cat({tag(frame("TIT2", 1, {})), mpeg_audio()})).title == "");
    CHECK(text("x").size() == 1);
}

TEST_CASE("the view of each track follows a sync") {
    World w(3);
    w.in_serato({{0, cue(0, 1000)}, {1, cue(1, 2000)}});
    w.in_rekordbox({{1, cue(1, 5000, rb(0xCC0000))}});
    w.in_rekordbox({{2, cue(2, 7000, rb(0xCC0000))}}, 1);
    w.in_serato({{3, cue(3, 9000)}}, 2);
    auto find = [&](const SyncReport& r, int i) { for (auto& v : r.views) if (v.file == w.songs[size_t(i)]) return v; FAIL("track missing"); return TrackView{}; };
    SyncOptions p;
    p.preview = true;
    auto r = w.sync(p);
    REQUIRE(r.views.size() == 3);
    CHECK((find(r, 0).to_rekordbox == 0b11 && find(r, 0).to_serato == 0 && find(r, 0).conflict == 0b10));
    CHECK((find(r, 1).to_serato == 0b100 && find(r, 1).in_rekordbox));
    // The user picks rekordbox for the conflict, changes their mind twice, and syncs.
    {
        Engine e(w.root / "data", w.db);
        auto v = find(r, 0);
        e.choose(v.file, 1, v.serato[1], v.rekordbox[1], Side::rekordbox);
        REQUIRE(e.conflicts().size() == 1);
        CHECK((e.conflicts()[0].pending && e.conflicts()[0].winner == Side::rekordbox && e.conflicts()[0].title == "Title"));
        e.clear_conflicts();
        REQUIRE(e.conflicts().size() == 1); // not settled yet
        int64_t id = e.conflicts()[0].id;
        e.switch_conflict(id);
        auto again = e.sync(w.music, p);
        CHECK((find(again, 0).to_rekordbox == 0b11 && find(again, 0).conflict == 0));
        e.switch_conflict(id);
        again = e.sync(w.music, p);
        CHECK((find(again, 0).to_serato == 0b10 && find(again, 0).to_rekordbox == 0b01 && find(again, 0).conflict == 0));
    }
    std::vector<TrackView> told;
    SyncOptions o;
    o.written = [&](const TrackView& v) { told.push_back(v); };
    r = w.sync(o);
    CHECK(told.size() == 4); // two files, then two tracks in rekordbox
    for (auto& v : r.views) CHECK((v.to_serato | v.to_rekordbox | v.conflict) == 0);
    for (auto& t : told) if (auto v = std::find_if(r.views.begin(), r.views.end(), [&](auto& x) { return x.file == t.file; }); t.to_rekordbox == 0) CHECK((v->serato == t.serato && v->rekordbox == t.rekordbox));
    CHECK(w.serato()[1].ms == 5000);
    CHECK(w.rekordbox()[1].ms == 5000);
    { Engine e(w.root / "data", w.db); CHECK(!e.conflicts()[0].pending); e.clear_conflicts(); CHECK(e.conflicts().empty()); }
    w.settled();
    // One track alone.
    w.in_serato({{5, cue(5, 1234)}}, 1);
    w.in_serato({{5, cue(5, 1234)}}, 2);
    SyncOptions one;
    one.only = w.songs[1];
    r = w.sync(one);
    CHECK((r.views.size() == 1 && r.to_rekordbox == 1 && w.rekordbox(2).size() == 1));
    // Stopped while the copy of the rekordbox library is edited: nothing is swapped in.
    std::atomic<bool> stop = false;
    SyncOptions s;
    float part = 0;
    s.cancel = &stop;
    s.progress = [&](const SyncProgress& x) { CHECK(x.part >= part); part = x.part; if (std::string(x.stage) == "Writing to rekordbox" && x.done) stop = true; };
    r = w.sync(s);
    CHECK((r.cancelled && r.rekordbox_problem.empty() && r.to_rekordbox == 0 && w.rekordbox(2).size() == 1));
    CHECK(w.sync().to_rekordbox == 1);
    w.settled();
    // Without rekordbox the tracks can still be shown.
    fs::remove(w.db);
    r = w.sync(p);
    CHECK((!r.rekordbox_problem.empty() && r.views.size() == 3 && r.views[0].serato == find(r, 0).serato));
}

TEST_CASE("synced folders are remembered, and a restore is listed and can be undone") {
    World w(2);
    w.in_serato({{0, cue(0, 1000)}});
    Engine e(w.root / "data", w.db);
    int64_t id = e.add_folder(w.music);
    CHECK_THROWS_WITH(e.add_folder(w.music), doctest::Contains("already added"));
    CHECK_THROWS_WITH(e.add_folder(w.music / "sub"), doctest::Contains("already part of"));
    CHECK_THROWS_WITH(e.add_folder(w.root), doctest::Contains("inside this folder"));
    CHECK_THROWS(e.add_folder(w.root / "nope"));
    CHECK((e.folders().size() == 1 && e.folders()[0].synced.empty() && e.folders()[0].there));
    auto r = e.sync(w.music, {});
    e.mark_synced(id, true);
    CHECK((!e.folders()[0].synced.empty() && e.folders()[0].waiting));
    REQUIRE(e.history().size() == 1);
    CHECK(e.history()[0].can_restore);
    e.restore(e.history()[0].snapshot);
    CHECK(w.rekordbox().empty());
    REQUIRE(e.history().size() == 2);
    CHECK((e.history()[0].was_restore && e.history()[0].can_restore));
    e.restore(e.history()[0].snapshot);
    CHECK(w.rekordbox().size() == 1);
    fs::remove_all(e.history()[2].snapshot);
    CHECK(!e.history()[2].can_restore);

    // The folder moves. What both programs agreed on moves with it.
    fs::rename(w.music, w.root / "Mus\xC3\xAF" "c");
    CHECK(!e.folders()[0].there);
    e.move_folder(id, w.root / "Mus\xC3\xAF" "c");
    CHECK(e.folders()[0].there);
    SyncOptions p;
    p.preview = true;
    r = e.sync(e.folders()[0].folder, p);
    CHECK((r.tracks == 2 && r.read == 0 && r.not_in_rekordbox.size() == 2 && r.deletes == 0));
    e.remove_folder(id);
    CHECK(e.folders().empty());
}

TEST_CASE("tracks rekordbox does not know can be exported for it") {
    TempDir d;
    TrackView t{};
    t.file = fs::path(u8"C:/M & M/caf\u00e9 #1.mp3");
    t.title = "A <b> & \"c\"";
    t.seconds = 60.4;
    t.serato[2] = cue(2, 61005, 0xCC0000, "Dr\"op");
    t.offset = 48;
    export_rekordbox_xml(d.p / "x.xml", {t});
    export_rekordbox_xml(d.p / "x.xml", {t}); // over an earlier one
    Bytes b = load(d.p / "x.xml");
    std::string s(b.begin(), b.end());
    CHECK(s.find("Location=\"file://localhost/C:/M%20%26%20M/caf%C3%A9%20%231.mp3\"") != s.npos);
    CHECK(s.find("Name=\"A &lt;b&gt; &amp; &quot;c&quot;\"") != s.npos);
    CHECK(s.find("<POSITION_MARK Name=\"Dr&quot;op\" Type=\"0\" Start=\"61.053\" Num=\"2\" Red=\"230\" Green=\"40\" Blue=\"40\"/>") != s.npos);
}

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
        for (int i = 0; i < 3; i++) { say("old", i); in_serato({{0, cue(0, 1000, 0xCC0000, "s")}, {1, cue(1, 1500)}}, i); }
        in_rekordbox_all({{4, cue(4, 2000, rb(0x00CC00), "r")}});
        sync();
        for (int i = 0; i < 3; i++) {
            say("new", i);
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
            CHECK(comment(i) == "new");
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
TEST_CASE("killed at each step of writing a music file") { kill_at({"backup half made", "file half written", "file written", "file recorded", "file replaced", "between the two programs"}); }
TEST_CASE("killed at each step of writing the rekordbox database") { kill_at({"database recorded", "database copied", "database ready", "database replaced", "before remembering"}); }

TEST_CASE("killed while a backup is being made") {
    CrashWorld w;
    for (int tables = 0; tables < 3; tables++) { // what a kill between two steps leaves behind
        const fs::path dir = w.root / "data" / "snapshots" / ("2020-01-01T00-00-00.00" + std::to_string(tables));
        fs::create_directories(dir);
        Db d = Db::open_own(dir / "snapshot.db");
        if (tables > 0) d.exec("CREATE TABLE files (id INTEGER PRIMARY KEY, path TEXT, done INTEGER, before TEXT, after TEXT)");
        if (tables > 1) d.exec("CREATE TABLE rekordbox (path TEXT, done INTEGER, before TEXT, after TEXT)");
    }
    w.check_recovered();
    for (auto& e : fs::directory_iterator(w.root / "data" / "snapshots")) CHECK(e.path().filename().wstring().rfind(L"2020", 0) != 0); // never held anything
}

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

// Not a test: builds a library to try the app on. DJSYNC_TRY=<folder> DJSYNC_TRACKS=<n> djsync-tests -ns "-tc=make a library*"
TEST_CASE("make a library to try" * doctest::skip()) {
    char to[MAX_PATH] = "", count[16] = "300";
    GetEnvironmentVariableA("DJSYNC_TRY", to, MAX_PATH);
    GetEnvironmentVariableA("DJSYNC_TRACKS", count, 16);
    REQUIRE(to[0]);
    const fs::path root = to;
    REQUIRE(!fs::exists(root));
    rekordbox_exe = kNoRekordbox;
    fs::create_directories(root / "Music" / "House");
    static const char* a[] = {"Amber", "Signal", "Hollow", "Drift", "Copper", "Night", "Ribbon", "Parallel", "Ember", "Velvet", "Northern", "Echo"};
    static const char* b[] = {"Avenue", "Motion", "Garden", "Circuit", "Weather", "Rooms", "Season", "Mirror", "Pressure", "Return", "Company"};
    static const char* who[] = {"Marlo Venn", "Ines Okoro", "Halden & Rue", "Cassia Bloom", "Dario Menn", "Ode Marsh", "Pell"};
    static const char* names[] = {"Intro", "Vocal", "Break", "Drop", "Break 2", "Drop 2", "Outro", "End"};
    static const uint32_t serato_rgb[] = {0xCC0000, 0xCC8800, 0x0000CC, 0xCCCC00, 0x00CC00, 0xCC00CC, 0x00CCCC, 0x8800CC};
    std::string sql = "DELETE FROM djmdContent; DELETE FROM contentCue;";
    std::vector<LibEdit> edits;
    for (int i = 0, n = atoi(count); i < n; i++) {
        const std::string title = std::string(a[i % 12]) + " " + b[i % 11] + (i % 3 ? "" : " (Extended Mix)") + (i >= 132 ? " " + std::to_string(i / 132 + 1) : "");
        const fs::path f = root / "Music" / "House" / (std::to_string(i) + " " + title + ".mp3");
        const int seconds = 200 + i * 37 % 260;
        auto frame = [](Bytes& t, const char* id, const std::string& s) { put(t, id); put_be32(t, uint32_t(s.size() + 1)); t.insert(t.end(), {0, 0, 0}); put(t, s.c_str()); };
        Bytes tags, song, head = {0xFF, 0xFB, 0x90, 0x64};
        frame(tags, "TIT2", title);
        frame(tags, "TPE1", who[i % 7]);
        put(song, "ID3"); song.insert(song.end(), {3, 0, 0, 0, 0, uint8_t(tags.size() >> 7), uint8_t(tags.size() & 127)});
        put(song, View(tags));
        head.resize(36); put(head, "Info"); put_be32(head, 1); put_be32(head, uint32_t(seconds * 44100 / 1152)); head.resize(417);
        put(song, View(head));
        Bytes quiet = {0xFF, 0xFB, 0x90, 0x64}; quiet.resize(417);
        for (int k = 0; k < 8; k++) put(song, View(quiet));
        save(f, song);
        std::vector<CueEdit> cues, moved;
        for (int p = 0; p < 3 + i % 6; p++) cues.push_back({p, cue(p, 400 + p * (seconds * 1000 / 9), serato_rgb[p], names[p])});
        if (i % 40 != 9) sql += "INSERT INTO djmdContent (ID, FolderPath, Title, FileType, UUID) VALUES ('" + std::to_string(i + 1) + "','" + f.generic_string() + "','t',1,'u" + std::to_string(i) + "');";
        if (i % 3 != 1) write_tags(f, edited(f, cues), {});                 // two of three have Serato cues
        moved = cues;
        if (i % 60 == 2) { auto& [pad, q] = moved[1]; q->ms += 9000; }                           // some differ
        if ((i % 3 == 1 || i % 60 == 2) && i % 40 != 9) edits.push_back({f, moved});
        if (i % 50 == 7) { Bytes x = load(f); x.resize(x.size() / 9); save(f, x); } // and some are damaged
    }
    make_db(root / "rekordbox", sql.c_str());
    Snapshot s = Snapshot::create(root / "made");
    for (auto& r : RekordboxProvider(root / "rekordbox" / "master.db", root / "look").write(s, edits)) CHECK(r.error == "");
}
