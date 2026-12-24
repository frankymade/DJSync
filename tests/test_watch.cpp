#include "doctest.h"
#include "core/watch.hpp"
#include "core/win.hpp"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

using namespace djsync;
namespace fs = std::filesystem;

namespace {
struct Watched {
    fs::path root = fs::temp_directory_path() / ("djsync-watch-" + new_uuid());
    std::mutex lock;
    std::map<int64_t, int> seen;
    std::unique_ptr<Watcher> w;
    int quiet;
    explicit Watched(int quiet_ms = 200) : quiet(quiet_ms) {
        for (const char* d : {"a/deep/er", "b", "rb"}) fs::create_directories(root / d);
        w = std::make_unique<Watcher>([this](int64_t id) { std::lock_guard g(lock); seen[id]++; }, quiet);
        w->set({{1, root / "a"}, {2, root / "b"}, {9, root / "rb", false}});
        listening({{1, "a/first.mp3"}, {2, "b/first.mp3"}, {9, "rb/master.db"}});
    }
    ~Watched() { w.reset(); std::error_code e; fs::remove_all(root, e); }
    void put(const char* name, const char* what = "x") { std::ofstream(root / name, std::ios::app) << what; }
    // How often each place was reported since the last call.
    std::map<int64_t, int> after(int ms) { Sleep(DWORD(ms)); std::lock_guard g(lock); return std::exchange(seen, {}); }
    // A busy PC may take its time, so these wait for what has to come instead of guessing how long that takes.
    void settle() { while (!after(quiet + 400).empty()) {} }
    void listening(const std::map<int64_t, const char*>& files) {
        std::set<int64_t> heard;
        for (int i = 0; i < 30 && heard.size() < files.size(); i++) {
            for (auto& [id, file] : files) if (!heard.count(id)) put(file);
            for (auto& [id, n] : after(quiet * 2 + 100)) heard.insert(id);
        }
        REQUIRE(heard.size() == files.size());
        settle();
    }
    // The places that were reported: waits until all of these were, and a moment longer for any that should not be.
    std::set<int64_t> reported(std::set<int64_t> expected) {
        std::set<int64_t> all;
        for (int i = 0; i < 200 && !std::includes(all.begin(), all.end(), expected.begin(), expected.end()); i++) for (auto& [id, n] : after(50)) all.insert(id);
        for (auto& [id, n] : after(quiet + 400)) all.insert(id);
        settle();
        return all;
    }
};
using Seen = std::map<int64_t, int>;
using Places = std::set<int64_t>;
}

TEST_CASE("a watched folder reports music, however deep, and once per burst") {
    Watched t(1000); // long, so that a busy PC does not make a pause of its own
    CHECK(t.after(400) == Seen{});
    for (int i = 0; i < 24; i++) { t.put("a/deep/er/song.mp3"); Sleep(60); } // never quiet for long enough
    CHECK(t.after(0) == Seen{});
    Seen once;
    for (int i = 0; i < 100 && once.empty(); i++) once = t.after(100);
    CHECK(once == Seen{{1, 1}});
    CHECK(t.after(1600) == Seen{});
    t.put("a/one.FLAC");
    t.put("b/two.m4a");
    CHECK(t.reported({1, 2}) == Places{1, 2});
}
TEST_CASE("a watched folder ignores what is not music, and DJSync's own temporary files") {
    Watched t;
    t.put("b/cover.jpg");
    t.settle(); // a new file of any kind may be reported once
    t.put("b/cover.jpg", "more");
    t.put("b/song.mp3.djsync-tmp");
    t.put("b/song.mp3.djsync-tmp", "more");
    CHECK(t.after(600) == Seen{});
}
TEST_CASE("a watched rekordbox library reports only itself and its log") {
    Watched t;
    t.put("rb/other.db");
    t.put("rb/song.mp3");
    CHECK(t.after(600) == Seen{});
    t.put("rb/master.db-wal");
    CHECK(t.reported({9}) == Places{9});
    t.put("rb/master.db");
    CHECK(t.reported({9}) == Places{9});
}
TEST_CASE("a watched folder can be renamed, deleted and come back") {
    Watched t;
    fs::rename(t.root / "a/deep", t.root / "a/Vol. 2");
    CHECK(t.reported({1}) == Places{1});
    fs::remove_all(t.root / "b");
    CHECK(t.reported({2}) == Places{2});
    CHECK(!fs::exists(t.root / "b")); // nothing holds on to it
    fs::create_directories(t.root / "b");
    t.w->set({{1, t.root / "a"}, {2, t.root / "b"}});
    t.listening({{2, "b/first.mp3"}});
    t.put("b/back.wav");
    t.put("rb/master.db"); // no longer watched
    CHECK(t.reported({2}) == Places{2});
}
TEST_CASE("a watched folder with thousands of changes at once") {
    Watched t;
    for (int i = 0; i < 3000; i++) t.put(("a/a rather long name, so that the list of changes does not fit " + std::to_string(i) + ".mp3").c_str());
    CHECK(t.reported({1}) == Places{1});
    t.w->set({});
    Sleep(500);
    t.put("a/x.mp3");
    CHECK(t.after(500) == Seen{});
}
