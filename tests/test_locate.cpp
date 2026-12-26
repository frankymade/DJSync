#include "doctest.h"
#include "core/locate.hpp"
#include "core/library.hpp"
#include <fstream>
#include <Windows.h>
#include <shlobj.h>
#include <wrl/client.h>

using namespace djsync;
namespace fs = std::filesystem;

namespace {
struct Place {
    fs::path root = fs::temp_directory_path() / ("djsync-find-" + new_uuid());
    Place() { fs::create_directories(root); }
    ~Place() { std::error_code e; fs::remove_all(root, e); }
    // Paths of `n` tracks in a folder, which exists if `make`.
    void add(std::vector<std::string>& to, const char* folder, int n, bool make = true) const {
        if (make) fs::create_directories(root / folder);
        for (int i = 0; i < n; i++) to.push_back((root / folder / (std::to_string(i) + ".mp3")).generic_string());
    }
    std::vector<std::string> names(const std::vector<FolderHint>& v) const {
        std::vector<std::string> s;
        for (auto& h : v) s.push_back(h.folder.lexically_relative(root).generic_string() + " " + std::to_string(h.serato) + " " + std::to_string(h.rekordbox));
        return s;
    }
    // The start of a path without the drive, as Serato stores it.
    std::string no_drive() const { return root.generic_string().substr(3); }
};
using Names = std::vector<std::string>;
void be32(std::string& s, size_t n) { for (int i = 24; i >= 0; i -= 8) s.push_back(char(n >> i)); }
std::string block(const char* name, const std::string& data) { std::string s = name; be32(s, data.size()); return s + data; }
std::string wide(const std::string& ascii) { std::string s; for (char c : ascii) { s.push_back(0); s.push_back(c); } return s; }
}

TEST_CASE("the folder with all the music is suggested first, then the largest ones in it") {
    Place p;
    std::vector<std::string> s, r;
    p.add(s, "Music/House", 30);
    p.add(s, "Music/Techno/Old", 50);
    p.add(s, "Music/Rap", 5);
    p.add(r, "Music/House", 10);
    p.add(r, "Music/Gone", 90, false);
    CHECK(p.names(suggest_folders(s, r, 4)) == Names{"Music 85 10", "Music/Techno/Old 50 0", "Music/House 30 10", "Music/Rap 5 0"});
    CHECK(p.names(suggest_folders(s, r, 2)) == Names{"Music 85 10", "Music/Techno/Old 50 0"});
}

TEST_CASE("one folder of music is suggested itself, not the folders around it") {
    Place p;
    std::vector<std::string> s;
    p.add(s, "Drop/DJ/Sets", 3);
    CHECK(p.names(suggest_folders(s, s, 4)) == Names{"Drop/DJ/Sets 3 3"});
    s.push_back(s[0]); // listed twice
    CHECK(p.names(suggest_folders(s, {}, 4)) == Names{"Drop/DJ/Sets 3 0"});
    p.add(s, "Drop/DJ", 1); // music in it and below it
    CHECK(p.names(suggest_folders(s, {}, 4)) == Names{"Drop/DJ 4 0", "Drop/DJ/Sets 3 0"});
}

TEST_CASE("nothing is suggested for music that is not here") {
    Place p;
    std::vector<std::string> s = {"", "song.mp3", "Q:/nowhere/song.mp3", "http://stream/1", "\xFF\xFE/x.mp3"};
    p.add(s, "gone", 4, false);
    CHECK(suggest_folders(s, s, 4).empty());
    CHECK(suggest_folders({}, {}, 4).empty());
}

TEST_CASE("tracks are read from a Serato library of version 4 and later") {
    Place p;
    const fs::path file = p.root / "master.sqlite";
    const std::string drive = p.root.generic_string().substr(0, 2);
    {
        Db d = Db::open_own(file);
        d.exec("PRAGMA journal_mode=WAL");
        d.exec("CREATE TABLE asset (id INTEGER PRIMARY KEY, location_id INTEGER, portable_id TEXT, is_missing INTEGER)");
        d.exec("CREATE TABLE connection (location_id INTEGER, database_uri TEXT)");
        d.exec("INSERT INTO connection VALUES (5, ?), (6, 'Q:/_Serato_/Library/location.sqlite'), (9, 'C:\\x\\readonly-drives\\1\\Library\\location.sqlite')", {drive + "\\Users\\me\\AppData\\Local\\Serato\\Library\\root.sqlite"});
        d.exec("INSERT INTO asset VALUES (1,5,'Music/a.mp3',0), (2,5,'Music/gone.mp3',1), (3,6,'Sets/\xC3\xA9.mp3',0), (4,9,'x.mp3',0), (5,77,'y.mp3',0)");
        const std::string before = quick_state(file);
        CHECK(serato_track_paths(file, p.root / "scratch") == Names{drive + "/Music/a.mp3", "Q:/Sets/\xC3\xA9.mp3"});
        CHECK(quick_state(file) == before);
    }
    CHECK(fs::is_empty(p.root / "scratch"));
}

TEST_CASE("tracks are read from an older Serato library") {
    Place p;
    const fs::path file = p.root / "database V2";
    const std::string head = block("vrsn", wide("2.0/Serato Scratch LIVE Database"));
    const std::string all = head + block("otrk", block("ttyp", wide("mp3")) + block("pfil", wide("Music/a.mp3"))) + block("osrt", "x") + block("otrk", block("pfil", wide("Music/b.mp3")));
    auto put = [&](const std::string& s) { std::ofstream(file, std::ios::binary) << s; };
    const std::string drive = p.root.generic_string().substr(0, 2);
    put(all);
    CHECK(serato_track_paths(file, p.root) == Names{drive + "/Music/a.mp3", drive + "/Music/b.mp3"});
    put(all.substr(0, all.size() - 3));
    CHECK_THROWS_WITH(serato_track_paths(file, p.root), "this Serato library is damaged");
    for (const std::string& other : {std::string("hello, this is a text file"), std::string(), std::string("SQLite format 3\0", 16)}) { put(other); CHECK_THROWS(serato_track_paths(file, p.root)); }
}

static std::wstring leads_to(const fs::path& shortcut) {
    using Microsoft::WRL::ComPtr;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::wstring to(MAX_PATH, 0);
    {
        ComPtr<IShellLinkW> link;
        ComPtr<IPersistFile> file;
        REQUIRE(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))));
        REQUIRE(SUCCEEDED(link.As(&file)));
        REQUIRE(SUCCEEDED(file->Load(shortcut.c_str(), STGM_READ)));
        link->GetPath(to.data(), MAX_PATH, nullptr, 0);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    to.resize(wcslen(to.c_str()));
    return to;
}
TEST_CASE("the shortcut on the desktop leads to this exe, and an old one that leads nowhere is replaced") {
    Place p;
    struct Back { ~Back() { desktop_folder.clear(); } } back;
    desktop_folder = p.root;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const fs::path link = p.root / "DJSync.lnk";
    CHECK_FALSE(on_desktop());
    add_to_desktop();
    CHECK(fs::equivalent(leads_to(link), exe));
    CHECK(on_desktop());
    remove_from_desktop();
    CHECK_FALSE(fs::exists(link));
    CHECK_FALSE(on_desktop());
    std::ofstream(link) << "not a shortcut";
    CHECK_FALSE(on_desktop());
    add_to_desktop();
    CHECK(fs::equivalent(leads_to(link), exe));
    desktop_folder = fs::path(exe).parent_path();
    CHECK(on_desktop()); // the exe itself is there
    desktop_folder = p.root / "gone";
    CHECK_THROWS_WITH(add_to_desktop(), "Windows did not allow adding DJSync to your desktop. You can go on without it");
}
