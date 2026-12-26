#pragma once
#include "core/bytes.hpp"
#include <array>
#include <filesystem>
#include <memory>

namespace djsync {

using Sha = std::array<uint8_t, 32>;
std::string hex(const Sha& s);

class Sha256 {
public:
    Sha256();
    ~Sha256();
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    void add(View v);
    void add(std::string_view s) { add(View(reinterpret_cast<const uint8_t*>(s.data()), s.size())); }
    Sha done();

private:
    void* h_ = nullptr;
};

// A Win32 file. `hold` opens for reading while refusing other writers.
class WinFile {
public:
    enum class Mode { read, hold, create };
    WinFile(const std::filesystem::path& p, Mode m);
    ~WinFile();
    WinFile(const WinFile&) = delete;
    WinFile& operator=(const WinFile&) = delete;
    uint64_t size() const;
    uint64_t modified() const;
    Bytes read(uint64_t at, uint64_t n);
    void write(View v);
    void flush();
    void close();

private:
    void* h_;
    std::filesystem::path p_;
};

// Errors carry text a user can act on.
struct FileError : std::runtime_error {
    FileError(const std::string& what, unsigned long code) : std::runtime_error(what), code(code) {}
    bool in_use() const { return code == 32 || code == 33 || code == 1224; } // sharing, lock, mapped
    unsigned long code;
};
[[noreturn]] void throw_file_error(const std::string& doing, const std::filesystem::path& p, unsigned long code);

std::filesystem::path long_path(const std::filesystem::path& p); // adds \\?\ so long paths work
std::string utf8(const std::filesystem::path& p);
std::filesystem::path from_utf8(const std::string& s);
Sha hash_file(const std::filesystem::path& p);
// Atomic on NTFS. The old file is kept as `old` until the caller has checked the new one.
void replace_file(const std::filesystem::path& target, const std::filesystem::path& with, const std::filesystem::path& old);
void put_back(const std::filesystem::path& target, const std::filesystem::path& old);
void remove_quietly(const std::filesystem::path& p);
constexpr wchar_t kTempSuffix[] = L".djsync-tmp", kOldSuffix[] = L".djsync-old";
// `live`: another program may be writing to `from`, and must not be blocked.
void copy_file_flushed(const std::filesystem::path& from, const std::filesystem::path& to, bool live = false);
bool process_running(const wchar_t* exe);
inline const wchar_t* rekordbox_exe = L"rekordbox.exe"; // tests use a stand-in
inline const wchar_t* serato_exe = L"Serato DJ Pro.exe";
// Sleeps until no process of this name is left. Returns false if `cancel` (a Win32 event, may be null) was signalled first.
bool wait_for_exit(const wchar_t* exe, void* cancel);

// Tests set this to stop or fail at a named point in a write.
inline void (*fault_point)(const char* where) = nullptr;
inline void step(const char* where) { if (fault_point) fault_point(where); }
// DJSync in the list of programs Windows starts, in the tray. Off if the user switched it off in Task Manager.
bool starts_with_windows();
void set_start_with_windows(bool on);
// A shortcut to this exe on the desktop.
bool on_desktop();                                // it is there already, or the exe itself is
void add_to_desktop();                            // replaces an older one of DJSync
void remove_from_desktop();
inline std::filesystem::path desktop_folder;      // empty: the real one; tests use another place
inline std::wstring startup_root = L"Software\\Microsoft\\Windows\\CurrentVersion"; // under HKEY_CURRENT_USER; tests use another place
std::string new_uuid();
uint32_t random_u32();
std::string utc_now(bool iso);                    // "2026-12-24 04:03:07.545 +00:00", or with a T

} // namespace djsync
