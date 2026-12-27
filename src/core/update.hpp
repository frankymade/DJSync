#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>

// New versions of DJSync itself, from its releases on GitHub. This is the only part that uses the network.
namespace djsync {

inline const std::string kProject = "https://github.com/frankymade/DJSync", kReleases = kProject + "/releases";
// The form for a problem, with nothing filled in but the version.
inline std::string problem_page(const std::string& version) { return kProject + "/issues/new?template=problem.yml&version=" + version; }

struct UpdateError : std::runtime_error {
    explicit UpdateError(const std::string& what, bool by_hand = false) : std::runtime_error(what), by_hand(by_hand) {}
    bool by_hand; // trying again will not help, but the user can download it
};
struct Cancelled : std::exception {};

// `from`: the page with the releases. `cancel`: a Win32 event that ends the wait at once by throwing Cancelled.
bool is_newer(const std::string& version, const std::string& than); // "0.10.0" is newer than "0.9.1"; false if one is not a version
std::string newest_version(const std::string& from, void* cancel);  // "0.2.0", or empty if nothing has been released
// Downloads that version next to `exe` and checks that it arrived whole and is what it should be. Changes nothing else.
void fetch_update(const std::string& from, const std::string& version, const std::filesystem::path& exe, void* cancel, const std::function<void(uint64_t done, uint64_t total)>& progress);
void swap_in_update(const std::filesystem::path& exe);   // the running exe is kept beside it until the new one works
void undo_update(const std::filesystem::path& exe);
bool clean_up_update(const std::filesystem::path& exe);  // false: the old exe is still running

// How many copies are in use. GitHub counts the downloads of every file of a release, so DJSync fetches one of three small ones:
// count-first.txt once ever, count-day.txt once a day, count-month.txt once in 30 days. Nothing that tells one copy from another is sent.
// `kept`: the file that remembers when, on this PC only. `today`: days since 1970. A file that cannot be fetched is tried again next time.
void count_copy(const std::string& from, const std::string& version, const std::filesystem::path& kept, int64_t today, void* cancel);

std::filesystem::path own_exe();
std::string version_of(const std::filesystem::path& exe); // empty if it is not a DJSync for 64-bit Windows

} // namespace djsync
