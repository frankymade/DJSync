#include "core/win.hpp"
#include <windows.h>
#include <bcrypt.h>
#include <tlhelp32.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <algorithm>

namespace djsync {
namespace fs = std::filesystem;

std::string hex(const Sha& s) {
    std::string o;
    for (uint8_t b : s) { o.push_back("0123456789abcdef"[b >> 4]); o.push_back("0123456789abcdef"[b & 15]); }
    return o;
}

Sha256::Sha256() {
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &h_, nullptr, 0, nullptr, 0, 0) != 0) throw std::runtime_error("cannot start SHA-256");
}
Sha256::~Sha256() { if (h_) BCryptDestroyHash(h_); }
void Sha256::add(View v) {
    if (BCryptHashData(h_, const_cast<PUCHAR>(v.data()), ULONG(v.size()), 0) != 0) throw std::runtime_error("SHA-256 failed");
}
Sha Sha256::done() {
    Sha s{};
    if (BCryptFinishHash(h_, s.data(), ULONG(s.size()), 0) != 0) throw std::runtime_error("SHA-256 failed");
    return s;
}

fs::path from_utf8(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string utf8(const fs::path& p) { auto s = p.u8string(); return {s.begin(), s.end()}; }

fs::path long_path(const fs::path& p) {
    std::wstring s = fs::absolute(p).make_preferred().wstring();
    if (s.rfind(L"\\\\?\\", 0) == 0) return s;
    if (s.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + s.substr(2);
    return L"\\\\?\\" + s;
}

void throw_file_error(const std::string& doing, const fs::path& p, unsigned long code) {
    std::string why;
    switch (code) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_NOT_READY: why = "the file or drive is missing"; break;
    case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: case ERROR_USER_MAPPED_FILE: why = "another program is using the file"; break;
    case ERROR_ACCESS_DENIED: case ERROR_WRITE_PROTECT: why = "the file or folder is read-only"; break;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: why = "the disk is full"; break;
    default: why = "Windows error " + std::to_string(code);
    }
    throw FileError("cannot " + doing + " " + utf8(p.filename()) + ": " + why, code);
}

WinFile::WinFile(const fs::path& p, Mode m) : p_(p) {
    DWORD access = m == Mode::create ? GENERIC_WRITE : GENERIC_READ;
    DWORD share = m == Mode::read ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE : m == Mode::hold ? FILE_SHARE_READ | FILE_SHARE_DELETE : 0;
    h_ = CreateFileW(long_path(p).c_str(), access, share, nullptr, m == Mode::create ? CREATE_NEW : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h_ == INVALID_HANDLE_VALUE) throw_file_error(m == Mode::create ? "create" : "open", p, GetLastError());
}
WinFile::~WinFile() { close(); }
void WinFile::close() { if (h_ != INVALID_HANDLE_VALUE) CloseHandle(h_); h_ = INVALID_HANDLE_VALUE; }
uint64_t WinFile::size() const {
    LARGE_INTEGER n;
    if (!GetFileSizeEx(h_, &n)) throw_file_error("read", p_, GetLastError());
    return uint64_t(n.QuadPart);
}
uint64_t WinFile::modified() const {
    FILETIME t;
    if (!GetFileTime(h_, nullptr, nullptr, &t)) throw_file_error("read", p_, GetLastError());
    return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime;
}
Bytes WinFile::read(uint64_t at, uint64_t n) {
    if (uint64_t s = size(); at > s || n > s - at) throw FormatError("data ends too early");
    Bytes b(size_t(n), 0);
    for (size_t got = 0; got < b.size();) {
        OVERLAPPED o{};
        o.Offset = DWORD(at + got);
        o.OffsetHigh = DWORD((at + got) >> 32);
        DWORD k = 0;
        if (!ReadFile(h_, b.data() + got, DWORD(std::min<size_t>(b.size() - got, 1 << 24)), &k, &o) || !k) throw_file_error("read", p_, GetLastError());
        got += k;
    }
    return b;
}
void WinFile::write(View v) {
    while (!v.empty()) {
        DWORD k = 0;
        if (!WriteFile(h_, v.data(), DWORD(std::min<size_t>(v.size(), 1 << 24)), &k, nullptr)) throw_file_error("write", p_, GetLastError());
        v = v.subspan(k);
    }
}
void WinFile::flush() { if (!FlushFileBuffers(h_)) throw_file_error("write", p_, GetLastError()); }

Sha hash_file(const fs::path& p) {
    WinFile f(p, WinFile::Mode::read);
    Sha256 h;
    for (uint64_t at = 0, n = f.size(); at < n;) {
        Bytes b = f.read(at, std::min<uint64_t>(n - at, 1 << 20));
        h.add(b);
        at += b.size();
    }
    return h.done();
}

void remove_quietly(const fs::path& p) { DeleteFileW(long_path(p).c_str()); }

void put_back(const fs::path& target, const fs::path& old) {
    if (!MoveFileExW(long_path(old).c_str(), long_path(target).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) throw_file_error("put back", target, GetLastError());
}

void replace_file(const fs::path& target, const fs::path& with, const fs::path& old) {
    fs::path t = long_path(target), w = long_path(with), o = long_path(old);
    auto exists = [](const fs::path& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; };
    DWORD a = GetFileAttributesW(t.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) throw_file_error("replace", target, GetLastError());
    if (a & FILE_ATTRIBUTE_READONLY) throw_file_error("replace", target, ERROR_ACCESS_DENIED);
    // An old copy beside an existing file is from an interrupted run that needs looking at, not overwriting.
    if (exists(o)) throw FileError("cannot replace " + utf8(target.filename()) + ": " + utf8(old.filename()) + " from an interrupted sync is still there", ERROR_ALREADY_EXISTS);
    if (ReplaceFileW(t.c_str(), w.c_str(), o.c_str(), REPLACEFILE_IGNORE_MERGE_ERRORS | REPLACEFILE_IGNORE_ACL_ERRORS, nullptr, nullptr)) return;
    DWORD e = GetLastError();
    // Some file systems have no ReplaceFile. Two renames in the same folder do the same job.
    if (exists(t) && (e == ERROR_INVALID_FUNCTION || e == ERROR_NOT_SUPPORTED || e == ERROR_INVALID_PARAMETER) && !MoveFileExW(t.c_str(), o.c_str(), MOVEFILE_WRITE_THROUGH))
        throw_file_error("replace", target, GetLastError());
    if (!exists(t) && exists(o)) {
        if (MoveFileExW(w.c_str(), t.c_str(), MOVEFILE_WRITE_THROUGH)) return;
        e = GetLastError();
        put_back(target, old);
    }
    throw_file_error("replace", target, e);
}

void copy_file_flushed(const fs::path& from, const fs::path& to, bool live) {
    WinFile in(from, live ? WinFile::Mode::read : WinFile::Mode::hold), out(to, WinFile::Mode::create);
    for (uint64_t at = 0, n = in.size(); at < n;) {
        Bytes b = in.read(at, std::min<uint64_t>(n - at, 1 << 20));
        out.write(b);
        at += b.size();
    }
    out.flush();
}

bool process_running(const wchar_t* exe) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    // If Windows will not say, assume it is running: the caller only uses this to decide whether writing is safe.
    if (s == INVALID_HANDLE_VALUE) return true;
    PROCESSENTRY32W e{sizeof e};
    bool found = false;
    for (BOOL ok = Process32FirstW(s, &e); ok && !found; ok = Process32NextW(s, &e)) {
        if (_wcsicmp(e.szExeFile, exe) != 0) continue;
        // A busy PC lists a program for a moment after it has ended. One that may not be asked counts as running.
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, e.th32ProcessID);
        found = p ? WaitForSingleObject(p, 0) != WAIT_OBJECT_0 : GetLastError() != ERROR_INVALID_PARAMETER;
        if (p) CloseHandle(p);
    }
    CloseHandle(s);
    return found;
}

bool wait_for_exit(const wchar_t* exe, void* cancel) {
    for (;;) {
        HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (s == INVALID_HANDLE_VALUE) throw std::runtime_error("Windows would not list the running programs");
        PROCESSENTRY32W e{sizeof e};
        DWORD id = 0;
        for (BOOL ok = Process32FirstW(s, &e); ok && !id; ok = Process32NextW(s, &e)) if (_wcsicmp(e.szExeFile, exe) == 0) id = e.th32ProcessID;
        CloseHandle(s);
        if (!id) return true;
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, id);
        if (!p) {
            // Gone already, or not ours to wait on. Only the second case would repeat, so do not spin.
            if (GetLastError() != ERROR_INVALID_PARAMETER) throw std::runtime_error("Windows does not allow waiting for " + utf8(exe) + ". Sync again after closing it");
            continue;
        }
        HANDLE both[] = {p, cancel};
        DWORD r = WaitForMultipleObjects(cancel ? 2 : 1, both, FALSE, INFINITE);
        CloseHandle(p);
        if (r == WAIT_OBJECT_0 + 1) return false;
        if (r != WAIT_OBJECT_0) throw std::runtime_error("waiting for " + utf8(exe) + " failed");
    }
}

static std::wstring startup_command() {
    std::wstring p(32768, 0);
    p.resize(GetModuleFileNameW(nullptr, p.data(), DWORD(p.size())));
    return L"\"" + p + L"\" --tray";
}
static std::wstring run_key() { return startup_root + L"\\Run"; }
static std::wstring approved_key() { return startup_root + L"\\Explorer\\StartupApproved\\Run"; }
bool starts_with_windows() {
    wchar_t v[4096];
    DWORD n = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, run_key().c_str(), L"DJSync", RRF_RT_REG_SZ, nullptr, v, &n) != ERROR_SUCCESS) return false;
    // Task Manager keeps its own switch: an odd first byte is off.
    BYTE off[12]{};
    n = sizeof off;
    if (RegGetValueW(HKEY_CURRENT_USER, approved_key().c_str(), L"DJSync", RRF_RT_REG_BINARY, nullptr, off, &n) == ERROR_SUCCESS && off[0] & 1) return false;
    // The exe was moved: Windows would look for it in the old place.
    if (const std::wstring now = startup_command(); now != v) {
        const std::wstring old(v), file = old.size() > 1 && old[0] == L'"' ? old.substr(1, old.find(L'"', 1) - 1) : old;
        if (GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) RegSetKeyValueW(HKEY_CURRENT_USER, run_key().c_str(), L"DJSync", REG_SZ, now.c_str(), DWORD((now.size() + 1) * sizeof(wchar_t)));
    }
    return true;
}
void set_start_with_windows(bool on) {
    LSTATUS r;
    if (on) {
        const std::wstring c = startup_command();
        r = RegSetKeyValueW(HKEY_CURRENT_USER, run_key().c_str(), L"DJSync", REG_SZ, c.c_str(), DWORD((c.size() + 1) * sizeof(wchar_t)));
    } else r = RegDeleteKeyValueW(HKEY_CURRENT_USER, run_key().c_str(), L"DJSync");
    if (r != ERROR_SUCCESS && !(r == ERROR_FILE_NOT_FOUND && !on)) throw std::runtime_error("Windows did not allow changing which programs start with it");
    RegDeleteKeyValueW(HKEY_CURRENT_USER, approved_key().c_str(), L"DJSync");
}

namespace {
struct Com { // on whichever thread this runs
    HRESULT r = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~Com() { if (SUCCEEDED(r)) CoUninitialize(); }
};
fs::path desktop() {
    if (!desktop_folder.empty()) return desktop_folder;
    PWSTR p = nullptr;
    const HRESULT r = SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &p);
    const fs::path d = SUCCEEDED(r) ? p : L"";
    CoTaskMemFree(p);
    return d;
}
fs::path this_exe() {
    std::wstring p(32768, 0);
    p.resize(GetModuleFileNameW(nullptr, p.data(), DWORD(p.size())));
    return p;
}
constexpr wchar_t kShortcut[] = L"DJSync.lnk";
}
bool on_desktop() {
    const fs::path d = desktop();
    if (d.empty()) return false;
    std::error_code e;
    if (fs::equivalent(this_exe().parent_path(), d, e)) return true;
    if (!fs::exists(d / kShortcut, e)) return false;
    // One that leads nowhere, because that DJSync was deleted, does not count.
    Com com;
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    wchar_t to[MAX_PATH] = L"";
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link.As(&file)) || FAILED(file->Load((d / kShortcut).c_str(), STGM_READ))) return false;
    return link->GetPath(to, MAX_PATH, nullptr, 0) == S_OK && fs::exists(to, e);
}
void add_to_desktop() {
    const fs::path d = desktop(), exe = this_exe();
    Com com;
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    if (d.empty() || FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) || FAILED(link->SetPath(exe.c_str())) || FAILED(link->SetWorkingDirectory(exe.parent_path().c_str())) ||
        FAILED(link->SetDescription(L"Keeps hot cues the same in Serato and rekordbox")) || FAILED(link.As(&file)) || FAILED(file->Save((d / kShortcut).c_str(), TRUE)))
        throw std::runtime_error("Windows did not allow adding DJSync to your desktop. You can go on without it");
    SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, (d / kShortcut).c_str(), nullptr);
}
void remove_from_desktop() {
    const fs::path p = desktop() / kShortcut;
    if (DeleteFileW(p.c_str())) SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, p.c_str(), nullptr);
}

static void random_bytes(uint8_t* p, size_t n) {
    if (BCryptGenRandom(nullptr, p, ULONG(n), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) throw std::runtime_error("no random numbers available");
}
uint32_t random_u32() { uint32_t v; random_bytes(reinterpret_cast<uint8_t*>(&v), 4); return v; }
std::string new_uuid() {
    uint8_t b[16];
    random_bytes(b, 16);
    b[6] = uint8_t((b[6] & 15) | 0x40);
    b[8] = uint8_t((b[8] & 63) | 0x80);
    std::string o;
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10) o.push_back('-');
        o.push_back("0123456789abcdef"[b[i] >> 4]);
        o.push_back("0123456789abcdef"[b[i] & 15]);
    }
    return o;
}
std::string utc_now(bool iso) {
    SYSTEMTIME t;
    GetSystemTime(&t);
    char b[48];
    snprintf(b, sizeof b, "%04d-%02d-%02d%c%02d:%02d:%02d.%03d%s+00:00", t.wYear, t.wMonth, t.wDay, iso ? 'T' : ' ', t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, iso ? "" : " ");
    return b;
}

} // namespace djsync
