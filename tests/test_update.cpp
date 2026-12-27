// Updates, against a small web server on this PC that can also misbehave.
#include <winsock2.h>
#include "doctest.h"
#include "core/update.hpp"
#include "core/win.hpp"
#include <Windows.h>
#include <atomic>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>
#pragma comment(lib, "ws2_32")

using namespace djsync;
namespace fs = std::filesystem;

namespace {
struct Answer { int status = 200; std::string body, location; size_t claims = 0; bool hangs = false; }; // `claims`: a length other than the real one; `hangs`: sends the body and then nothing more
class Server {
public:
    std::map<std::string, Answer> pages; // set before the first request
    std::atomic<int> requests = 0;
    std::vector<std::string> asked;       // read it only while nothing is being asked
    std::string address;
    Server() {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
        s_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int n = sizeof a;
        bind(s_, reinterpret_cast<sockaddr*>(&a), sizeof a);
        listen(s_, 8);
        getsockname(s_, reinterpret_cast<sockaddr*>(&a), &n);
        address = "http://127.0.0.1:" + std::to_string(ntohs(a.sin_port)) + "/releases";
        t_ = std::thread([this] { run(); });
    }
    ~Server() {
        quit_ = true;
        closesocket(s_);
        t_.join();
        for (SOCKET c : held_) closesocket(c);
        WSACleanup();
    }

private:
    void run() {
        for (;;) {
            const SOCKET c = accept(s_, nullptr, nullptr);
            if (c == INVALID_SOCKET || quit_) return;
            std::string q;
            for (char b[2048]; q.find("\r\n\r\n") == q.npos;) { const int n = recv(c, b, sizeof b, 0); if (n <= 0) break; q.append(b, size_t(n)); }
            requests++;
            const size_t from = q.find(' ') + 1;
            asked.push_back(q.substr(from, q.find(' ', from) - from));
            const auto it = pages.find(asked.back());
            const Answer a = it == pages.end() ? Answer{404} : it->second;
            std::string h = "HTTP/1.1 " + std::to_string(a.status) + " x\r\nConnection: close\r\n" + (a.location.empty() ? "" : "Location: " + a.location + "\r\n") + "Content-Length: " + std::to_string(a.claims ? a.claims : a.body.size()) + "\r\n\r\n";
            if (q.rfind("HEAD", 0) != 0) h += a.body;
            for (size_t at = 0; at < h.size();) { const int n = send(c, h.data() + at, int(std::min<size_t>(h.size() - at, 1 << 20)), 0); if (n <= 0) break; at += size_t(n); }
            if (a.hangs) { held_.push_back(c); continue; }
            shutdown(c, SD_SEND);
            closesocket(c);
        }
    }
    SOCKET s_;
    std::vector<SOCKET> held_;
    std::atomic<bool> quit_ = false;
    std::thread t_;
};

std::string load(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
void save(const fs::path& p, const std::string& s) { std::ofstream(p, std::ios::binary) << s; }
fs::path ping() { wchar_t b[MAX_PATH]; GetSystemDirectoryW(b, MAX_PATH); return fs::path(b) / "ping.exe"; }
std::string sha(const std::string& s) { Sha256 h; h.add(s); return hex(h.done()); }

// An installed DJSync, and a release with a real program in it: this test, which carries the same version information.
struct Installed {
    fs::path root = fs::temp_directory_path() / ("djsync-update-" + new_uuid()), exe = root / "My DJSync.exe";
    Server server;
    std::string fresh = load(own_exe()), version = version_of(own_exe());
    Installed() {
        fs::create_directories(root);
        save(exe, "the old one");
        server.pages["/releases/latest"] = {302, "", server.address + "/tag/v" + version};
        release(fresh, sha(fresh) + "  DJSync.exe\n");
    }
    ~Installed() { std::error_code e; fs::remove_all(root, e); }
    void release(const std::string& body, const std::string& sum) {
        // Like GitHub, which keeps the files elsewhere.
        const std::string at = "/releases/download/v" + version + "/DJSync.exe";
        server.pages[at] = {302, "", "/files/1"};
        server.pages["/files/1"] = {200, body};
        server.pages[at + ".sha256"] = {200, sum};
    }
    void fetch(void* cancel = nullptr, std::function<void(uint64_t, uint64_t)> progress = {}) { fetch_update(server.address, version, exe, cancel, progress); }
    bool untouched() const { return load(exe) == "the old one" && std::distance(fs::directory_iterator(root), {}) == 1; }
};
}

TEST_CASE("the form for a problem gets the version and nothing else") {
    CHECK(problem_page("0.1.5") == "https://github.com/frankymade/DJSync/issues/new?template=problem.yml&version=0.1.5");
}

TEST_CASE("versions are compared as numbers, and anything else is never newer") {
    CHECK(is_newer("0.10.0", "0.9.9"));
    CHECK(is_newer("1.0.0", "0.99.99"));
    CHECK(is_newer("0.1.1", "0.1.0"));
    CHECK_FALSE(is_newer("0.1.0", "0.1.0"));
    CHECK_FALSE(is_newer("0.1.0", "0.2.0"));
    for (const char* bad : {"", "1", "1.2", "1.2.x", "1.2.3.4", "1.2.3-beta", "..", "-1.2.3", "99999999999.0.0"}) { CHECK_FALSE(is_newer(bad, "0.0.1")); CHECK_FALSE(is_newer("0.2.0", bad)); }
}

TEST_CASE("the newest release is found") {
    Server s;
    auto latest = [&](Answer a) { s.pages["/releases/latest"] = a; return newest_version(s.address, nullptr); };
    CHECK(latest({302, "", s.address + "/tag/v0.12.3"}) == "0.12.3");
    CHECK(latest({302, "", s.address}) == "");                         // nothing released yet
    CHECK(latest({302, "", s.address + "/tag/nightly"}) == "");
    s.pages["/new/releases/latest"] = {302, "", s.address + "/tag/v2.0.0"};
    CHECK(latest({301, "", s.address.substr(0, s.address.size() - 9) + "/new/releases/latest"}) == "2.0.0"); // the project was renamed
    CHECK_THROWS_WITH(latest({404}), doctest::Contains("error 404"));
    CHECK_THROWS_WITH(latest({500}), doctest::Contains("error 500"));
}
TEST_CASE("without a connection the answer says so") {
    std::string gone;
    { Server s; gone = s.address; }
    CHECK_THROWS_WITH(newest_version(gone, nullptr), doctest::Contains("internet connection"));
}
TEST_CASE("an address that is not https is refused") { CHECK_THROWS_WITH(newest_version("http://example.com/releases", nullptr), doctest::Contains("not secure")); }

TEST_CASE("an update is downloaded, put in place, and can be undone") {
    Installed i;
    REQUIRE(!i.version.empty());
    uint64_t last = 0, total = 0;
    i.fetch(nullptr, [&](uint64_t d, uint64_t t) { CHECK(d > last); last = d; total = t; });
    CHECK(last == i.fresh.size());
    CHECK(total == i.fresh.size());
    CHECK(load(i.exe) == "the old one");
    swap_in_update(i.exe);
    CHECK(load(i.exe) == i.fresh);
    CHECK(version_of(i.exe) == i.version);
    SUBCASE("kept") { CHECK(clean_up_update(i.exe)); CHECK(std::distance(fs::directory_iterator(i.root), {}) == 1); CHECK(load(i.exe) == i.fresh); }
    SUBCASE("undone") { undo_update(i.exe); CHECK(i.untouched()); }
}
TEST_CASE("a program that is running can be replaced") {
    Installed i;
    fs::copy_file(ping(), i.exe, fs::copy_options::overwrite_existing);
    STARTUPINFOW s{sizeof s};
    PROCESS_INFORMATION p{};
    std::wstring line = L"ping -n 60 127.0.0.1";
    REQUIRE(CreateProcessW(i.exe.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &s, &p));
    i.fetch();
    swap_in_update(i.exe);
    CHECK(load(i.exe) == i.fresh);
    CHECK_FALSE(clean_up_update(i.exe)); // still in use
    TerminateProcess(p.hProcess, 0);
    WaitForSingleObject(p.hProcess, 5000);
    CloseHandle(p.hProcess);
    CloseHandle(p.hThread);
    bool gone = false;
    for (int n = 0; n < 50 && !gone; n++) if (!(gone = clean_up_update(i.exe))) Sleep(50);
    CHECK(gone);
}
TEST_CASE("a bad download changes nothing") {
    Installed i;
    std::string says;
    SUBCASE("damaged") { std::string b = i.fresh; b[b.size() / 2] ^= 1; i.release(b, sha(i.fresh)); says = "damaged"; }
    SUBCASE("cut short") { i.server.pages["/files/1"] = {200, i.fresh.substr(0, i.fresh.size() / 2), "", i.fresh.size()}; says = ""; }
    SUBCASE("not a program") { i.release("<html>", sha("<html>")); says = "is not DJSync"; }
    SUBCASE("another program") { const std::string b = load(ping()); i.release(b, sha(b)); says = "is not DJSync"; }
    SUBCASE("without a checksum") { i.release(i.fresh, "Not found"); says = "checksum"; }
    SUBCASE("missing") { i.server.pages.erase("/files/1"); says = "error 404"; }
    CHECK_THROWS_WITH_AS(i.fetch(), doctest::Contains(says.c_str()), UpdateError);
    CHECK(i.untouched());
}
TEST_CASE("another version than the one offered is refused") {
    Installed i;
    i.version = "99.0.0";
    i.release(i.fresh, sha(i.fresh));
    CHECK_THROWS_WITH(i.fetch(), doctest::Contains("not DJSync 99.0.0"));
    CHECK(i.untouched());
}
TEST_CASE("a download can be given up at any moment") {
    Installed i;
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    i.server.pages["/files/1"] = {200, i.fresh.substr(0, i.fresh.size() / 2), "", i.fresh.size(), true};
    std::thread t([&] { Sleep(500); SetEvent(stop); });
    const uint64_t from = GetTickCount64();
    CHECK_THROWS_AS(i.fetch(stop), Cancelled);
    CHECK(GetTickCount64() - from < 2000);
    t.join();
    CloseHandle(stop);
    CHECK(i.untouched());
}
TEST_CASE("a folder DJSync may not write to sends the user to the download page") {
    Installed i;
    fs::path in_the_way = i.exe;
    in_the_way += kTempSuffix;
    fs::create_directory(in_the_way); // Windows refuses the file with the same error as in a protected folder
    try { i.fetch(); FAIL("it worked"); } catch (const UpdateError& e) { CHECK(e.by_hand); }
    CHECK(load(i.exe) == "the old one");
}

TEST_CASE("a copy is counted once, once a day and once in 30 days") {
    Server s;
    const fs::path root = fs::temp_directory_path() / ("djsync-count-" + new_uuid()), kept = root / "data" / "counted.txt";
    const std::string at = "/releases/download/v1.2.3/count-";
    for (const char* n : {"first", "day", "month"}) s.pages[at + n + ".txt"] = {302, "", "/files/" + std::string(n)}, s.pages["/files/" + std::string(n)] = {200, "x"};
    auto on = [&](int64_t day) {
        s.asked.clear();
        std::string got;
        try { count_copy(s.address, "1.2.3", kept, day, nullptr); } catch (const UpdateError&) { got = "failed "; }
        for (auto& a : s.asked) if (a.starts_with("/files/")) got += a.substr(7) + " ";
        return got;
    };
    CHECK(on(20000) == "first day month ");
    CHECK(on(20000) == "");
    CHECK(on(20001) == "day ");
    CHECK(on(20029) == "day ");
    CHECK(on(20030) == "day month ");
    CHECK(on(20059) == "day ");
    CHECK(on(20060) == "day month ");
    SUBCASE("what could not be fetched is counted the next time") {
        s.pages.erase("/files/day");
        CHECK(on(20061) == "failed day ");
        s.pages["/files/day"] = {200, "x"};
        CHECK(on(20061) == "day ");
        CHECK(on(20061) == "");
    }
    SUBCASE("a clock that was wrong does not stop the count") {
        CHECK(on(30000) == "day month ");
        CHECK(on(20062) == "day month "); // but never as a new copy
        CHECK(on(20062) == "");
    }
    SUBCASE("a version that is not released counts nothing") {
        s.asked.clear();
        CHECK_THROWS_AS(count_copy(s.address, "9.9.9", root / "other.txt", 20000, nullptr), UpdateError);
        CHECK_FALSE(fs::exists(root / "other.txt"));
    }
    std::error_code e;
    fs::remove_all(root, e);
}
