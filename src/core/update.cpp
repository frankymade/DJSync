#include "core/update.hpp"
#include "core/win.hpp"
#include <Windows.h>
#include <winhttp.h>
#include <array>
#include <charconv>
#include <fstream>
#include <optional>
#include <vector>

namespace djsync {
namespace fs = std::filesystem;

namespace {
constexpr uint64_t kMost = 256ull << 20; // no DJSync will ever be this large
const std::string kAsset = "DJSync.exe";

std::optional<std::array<int, 3>> parse(std::string_view s) {
    if (!s.empty() && s[0] == 'v') s.remove_prefix(1);
    std::array<int, 3> v{};
    const char *p = s.data(), *end = p + s.size();
    for (size_t i = 0; i < 3; i++) {
        if (i && (p == end || *p++ != '.')) return {};
        if (p == end || *p < '0' || *p > '9') return {};
        const auto r = std::from_chars(p, end, v[i]);
        if (r.ec != std::errc{}) return {};
        p = r.ptr;
    }
    if (p != end) return {};
    return v;
}
std::string print(const std::array<int, 3>& v) { return std::to_string(v[0]) + "." + std::to_string(v[1]) + "." + std::to_string(v[2]); }

[[noreturn]] void unreachable() { throw UpdateError("GitHub could not be reached. Check your internet connection, then try again"); }

// One request. WinHTTP answers through a callback, so a slow or dead connection can be given up at any moment.
class Request {
public:
    Request(const std::string& url, const wchar_t* verb, bool follow, void* cancel) : cancel_(cancel) {
        done_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        closed_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        try { open(url, verb, follow); } catch (...) { close(); throw; }
    }
    ~Request() { close(); }
    Request(const Request&) = delete;
    Request& operator=(const Request&) = delete;

    DWORD status() const { return number(WINHTTP_QUERY_STATUS_CODE).value_or(0); }
    std::optional<DWORD> length() const { return number(WINHTTP_QUERY_CONTENT_LENGTH); }
    std::string location() const {
        wchar_t b[2048];
        DWORD n = sizeof b;
        return WinHttpQueryHeaders(request_, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, b, &n, WINHTTP_NO_HEADER_INDEX) ? utf8(fs::path(b)) : "";
    }
    View read() { // empty at the end
        if (!WinHttpReadData(request_, buffer_.data(), DWORD(buffer_.size()), nullptr)) unreachable();
        wait();
        return View(buffer_.data(), got_);
    }

private:
    void open(const std::string& url, const wchar_t* verb, bool follow) {
        const std::wstring u(url.begin(), url.end());
        URL_COMPONENTS c{sizeof c};
        c.dwHostNameLength = c.dwUrlPathLength = c.dwExtraInfoLength = DWORD(-1);
        if (!WinHttpCrackUrl(u.c_str(), 0, 0, &c)) throw UpdateError("the address for updates is not valid");
        const std::wstring host(c.lpszHostName, c.dwHostNameLength), path(c.lpszUrlPath, c.dwUrlPathLength + c.dwExtraInfoLength);
        const bool secure = c.nScheme == INTERNET_SCHEME_HTTPS;
        if (!secure && host != L"127.0.0.1" && host != L"localhost") throw UpdateError("the address for updates is not secure"); // tests have a server on this PC
        session_ = WinHttpOpen(L"DJSync", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, WINHTTP_FLAG_ASYNC);
        if (!session_) unreachable();
        WinHttpSetTimeouts(session_, 10000, 10000, 10000, 20000);
        connection_ = WinHttpConnect(session_, host.c_str(), c.nPort, 0);
        if (!connection_) unreachable();
        request_ = WinHttpOpenRequest(connection_, verb, path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
        if (!request_) unreachable();
        DWORD_PTR self = reinterpret_cast<DWORD_PTR>(this);
        if (!WinHttpSetOption(request_, WINHTTP_OPTION_CONTEXT_VALUE, &self, sizeof self) || WinHttpSetStatusCallback(request_, answer, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK) unreachable();
        listening_ = true;
        // Followed redirects never leave https.
        DWORD policy = follow ? WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP : WINHTTP_OPTION_REDIRECT_POLICY_NEVER, no = WINHTTP_DISABLE_COOKIES;
        WinHttpSetOption(request_, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof policy);
        WinHttpSetOption(request_, WINHTTP_OPTION_DISABLE_FEATURE, &no, sizeof no);
        if (!WinHttpSendRequest(request_, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, self)) unreachable();
        wait();
        if (!WinHttpReceiveResponse(request_, nullptr)) unreachable();
        wait();
    }
    void wait() {
        HANDLE both[] = {cancel_, done_};
        const DWORD n = cancel_ ? 2 : 1, r = WaitForMultipleObjects(n, both + (2 - n), FALSE, INFINITE);
        if (cancel_ && r == WAIT_OBJECT_0) throw Cancelled();
        if (failed_) unreachable();
    }
    void close() {
        if (request_) WinHttpCloseHandle(request_);
        if (request_ && listening_) WaitForSingleObject(closed_, INFINITE); // nothing uses this object after that
        if (connection_) WinHttpCloseHandle(connection_);
        if (session_) WinHttpCloseHandle(session_);
        CloseHandle(done_);
        CloseHandle(closed_);
    }
    std::optional<DWORD> number(DWORD what) const {
        DWORD v = 0, n = sizeof v;
        if (!WinHttpQueryHeaders(request_, what | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &v, &n, WINHTTP_NO_HEADER_INDEX)) return {};
        return v;
    }
    static void CALLBACK answer(HINTERNET, DWORD_PTR self, DWORD what, void*, DWORD n) {
        auto* r = reinterpret_cast<Request*>(self);
        if (!r) return;
        if (what == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) { SetEvent(r->closed_); return; }
        if (what == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) r->failed_ = true;
        else if (what == WINHTTP_CALLBACK_STATUS_READ_COMPLETE) r->got_ = n;
        else if (what != WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE && what != WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE) return;
        SetEvent(r->done_);
    }

    HANDLE cancel_, done_ = nullptr, closed_ = nullptr;
    HINTERNET session_ = nullptr, connection_ = nullptr, request_ = nullptr;
    Bytes buffer_ = Bytes(64 << 10);
    size_t got_ = 0;
    bool failed_ = false, listening_ = false;
};
void expect_ok(const Request& r) {
    if (const DWORD s = r.status(); s != 200) throw UpdateError("GitHub answered with error " + std::to_string(s) + ". Try again later");
}

fs::path beside(const fs::path& exe, const wchar_t* suffix) { fs::path p = exe; p += suffix; return p; }
[[noreturn]] void cannot_write(const FileError& e) {
    if (e.code == ERROR_DISK_FULL || e.code == ERROR_HANDLE_DISK_FULL) throw UpdateError("the disk is full. Free some space, then try again");
    throw UpdateError("DJSync could not change the files in its own folder. Download the new version and put it there yourself", true);
}
}

bool is_newer(const std::string& version, const std::string& than) {
    const auto a = parse(version), b = parse(than);
    return a && b && *a > *b;
}

std::string newest_version(const std::string& from, void* cancel) {
    // This page only sends the browser on to the newest release, and the name of that is all there is to know.
    std::string url = from + "/latest";
    for (int i = 0; i < 4; i++) {
        Request r(url, L"HEAD", false, cancel);
        if (const DWORD s = r.status(); s < 300 || s > 399) throw UpdateError("GitHub answered with error " + std::to_string(s) + ". Try again later");
        const std::string to = r.location(), tag = "/releases/tag/";
        if (const size_t at = to.rfind(tag); at != to.npos) { const auto v = parse(std::string_view(to).substr(at + tag.size())); return v ? print(*v) : ""; }
        if (!to.ends_with("/releases/latest")) return "";
        url = to; // the project has a new name
    }
    return "";
}

void fetch_update(const std::string& from, const std::string& version, const fs::path& exe, void* cancel, const std::function<void(uint64_t, uint64_t)>& progress) {
    const std::string file = from + "/download/v" + version + "/" + kAsset;
    std::string want;
    {
        Request r(file + ".sha256", L"GET", true, cancel);
        expect_ok(r);
        for (View v = r.read(); !v.empty() && want.size() < 1024; v = r.read()) want.append(v.begin(), v.end());
        want = want.substr(0, 64);
        for (char& c : want) if (c >= 'A' && c <= 'F') c += 'a' - 'A';
        if (want.size() != 64 || want.find_first_not_of("0123456789abcdef") != want.npos) throw UpdateError("the checksum of the new version is missing. Try again later");
    }
    const fs::path to = beside(exe, kTempSuffix);
    remove_quietly(to);
    try {
        Request r(file, L"GET", true, cancel);
        expect_ok(r);
        const uint64_t total = r.length().value_or(0);
        uint64_t done = 0;
        WinFile out(to, WinFile::Mode::create);
        for (View v = r.read(); !v.empty(); v = r.read()) {
            if ((done += v.size()) > kMost) throw UpdateError("the new version is far too large to be right. Try again later");
            out.write(v);
            if (progress) progress(done, total);
        }
        out.flush();
        out.close();
        if (hex(hash_file(to)) != want) throw UpdateError("the download was damaged on the way. Nothing was changed. Try again");
        if (version_of(to) != version) throw UpdateError("the download is not DJSync " + version + ". Nothing was changed. Try again later");
    } catch (const FileError& e) { remove_quietly(to); cannot_write(e); }
    catch (...) { remove_quietly(to); throw; }
}

void swap_in_update(const fs::path& exe) {
    const fs::path fresh = beside(exe, kTempSuffix), old = beside(exe, kOldSuffix);
    remove_quietly(old);
    // A virus scanner may still be looking at the new file.
    for (int i = 0;; i++) {
        try { replace_file(exe, fresh, old); return; } catch (const FileError& e) {
            if (i < 20 && e.in_use()) { Sleep(100); continue; }
            remove_quietly(fresh);
            cannot_write(e);
        }
    }
}
void undo_update(const fs::path& exe) { put_back(exe, beside(exe, kOldSuffix)); }
bool clean_up_update(const fs::path& exe) {
    remove_quietly(beside(exe, kTempSuffix));
    const fs::path old = beside(exe, kOldSuffix);
    remove_quietly(old);
    return GetFileAttributesW(long_path(old).c_str()) == INVALID_FILE_ATTRIBUTES;
}

void count_copy(const std::string& from, const std::string& version, const fs::path& kept, int64_t today, void* cancel) {
    struct { const char* name; int64_t every, last; } all[] = {{"first", 0, -1}, {"day", 1, -1}, {"month", 30, -1}};
    {
        std::ifstream in(kept);
        std::string name;
        for (int64_t day; in >> name >> day;) for (auto& c : all) if (name == c.name) c.last = day;
    }
    for (auto& c : all) {
        const bool counted = c.last >= 0 && (!c.every || c.last <= today); // a day in the future comes from a clock that was wrong
        if (counted && (!c.every || today - c.last < c.every)) continue;
        Request r(from + "/download/v" + version + "/count-" + c.name + ".txt", L"GET", true, cancel);
        expect_ok(r);
        while (!r.read().empty()) {}
        c.last = today;
        fs::create_directories(kept.parent_path());
        std::ofstream out(kept, std::ios::trunc);
        for (const auto& k : all) if (k.last >= 0) out << k.name << ' ' << k.last << '\n';
        if (!out.flush()) return; // without this file every start would count again
    }
}

fs::path own_exe() {
    std::wstring p(32768, 0);
    p.resize(GetModuleFileNameW(nullptr, p.data(), DWORD(p.size())));
    return p;
}
std::string version_of(const fs::path& exe) {
    DWORD kind = 0;
    if (!GetBinaryTypeW(exe.c_str(), &kind) || kind != SCS_64BIT_BINARY) return "";
    Bytes b(GetFileVersionInfoSizeW(exe.c_str(), nullptr));
    if (b.empty() || !GetFileVersionInfoW(exe.c_str(), 0, DWORD(b.size()), b.data())) return "";
    const wchar_t* name = nullptr;
    VS_FIXEDFILEINFO* v = nullptr;
    UINT n = 0;
    if (!VerQueryValueW(b.data(), L"\\StringFileInfo\\040904B0\\ProductName", reinterpret_cast<void**>(const_cast<wchar_t**>(&name)), &n) || !n || std::wstring_view(name) != L"DJSync") return "";
    if (!VerQueryValueW(b.data(), L"\\", reinterpret_cast<void**>(&v), &n) || n < sizeof *v) return "";
    return print({HIWORD(v->dwProductVersionMS), LOWORD(v->dwProductVersionMS), HIWORD(v->dwProductVersionLS)});
}

} // namespace djsync
