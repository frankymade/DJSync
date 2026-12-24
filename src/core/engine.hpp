#pragma once
#include "core/library.hpp"
#include "core/sync.hpp"
#include <atomic>

namespace djsync {

constexpr int kAskBeforeDeleting = 10; // a sync that would remove cues from more tracks than this asks first

struct SyncProgress { const char* stage; size_t done, total; };
struct SyncOptions {
    Side primary = Side::serato;
    bool preview = false;           // work everything out, write nothing
    bool allow_deletes = false;     // the user has agreed to a large deletion
    const std::atomic<bool>* cancel = nullptr;
    std::function<void(const SyncProgress&)> progress;
};

struct SyncReport {
    struct Item { std::filesystem::path file; std::string text; };
    size_t tracks = 0;                    // music files in the folder
    size_t read = 0;                      // files that had to be opened, because they changed
    int to_serato = 0, to_rekordbox = 0;  // cues written, or that a preview would write
    int waiting = 0, waiting_tracks = 0;  // cues for rekordbox that wait until it is closed
    int deletes = 0;                      // tracks that lose a cue
    bool ask_deletes = false;             // nothing was written; run again with allow_deletes
    int conflicts = 0;
    int put_back = 0;                     // cues written again after Serato saved over them
    bool serato_open = false;             // tracks on a deck have to be loaded again
    bool cancelled = false;
    std::string rekordbox_problem;        // why nothing can be written to rekordbox, or read from it
    std::vector<Item> problems;           // tracks that were not synced
    std::vector<Item> not_in_rekordbox;
    std::vector<Item> notes;              // pads left alone: loops, and pads Serato does not have
    std::filesystem::path snapshot;       // empty if nothing was written
};

struct Conflict {
    int64_t id = 0;
    std::string time;
    std::filesystem::path file;
    int slot = 0;
    MaybeCue serato, rekordbox;           // what each side held
    Side winner = Side::serato;
};
struct HistoryItem {
    std::string time;
    std::filesystem::path folder, snapshot;
    int to_serato = 0, to_rekordbox = 0, conflicts = 0, problems = 0;
};

// Owns DJSync's data folder. Only one may exist per folder; the constructor also repairs an interrupted run.
class Engine {
public:
    Engine(std::filesystem::path data, std::filesystem::path rekordbox_db);
    ~Engine();
    SyncReport sync(const std::filesystem::path& folder, const SyncOptions& options);
    // Undoes one sync. The next sync will not mistake restored cues for deletions.
    Snapshot::Restored restore(const std::filesystem::path& snapshot);
    std::vector<Conflict> conflicts() const;
    // Gives the pad to the other side. Takes effect at the next sync.
    void switch_conflict(int64_t id);
    std::vector<HistoryItem> history() const;
    // Treats the track as new: cues are combined and none are deleted.
    void forget(const std::filesystem::path& file);
    // What the repair at startup could not finish.
    const std::vector<std::string>& repairs() const { return repairs_; }

private:
    std::filesystem::path data_, rb_;
    void* lock_;
    Db db_;
    std::vector<std::string> repairs_;
};

} // namespace djsync
