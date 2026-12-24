#include "fixtures.hpp"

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
