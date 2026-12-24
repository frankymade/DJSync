#pragma once
#include "core/library.hpp"
#include "core/sync.hpp"
#include <atomic>

namespace djsync {

constexpr int kAskBeforeDeleting = 10; // a sync that would remove cues from more tracks than this asks first

bool is_music(const std::filesystem::path& file); // by its name

// One track as the screens show it.
struct TrackView {
    std::filesystem::path file;
    std::string title, artist;
    double seconds = 0;
    std::array<MaybeCue, serato::kSlots> serato, rekordbox;
    // One bit per pad. A conflict is a pad both programs changed; the primary program wins unless the user chooses.
    uint8_t to_serato = 0, to_rekordbox = 0, conflict = 0;
    std::string comment, rekordbox_comment;
    bool copy_comment = false;                  // Serato's goes to rekordbox
    bool in_rekordbox = false, waiting = false; // waiting: for rekordbox to close
    bool can_start_fresh = false;
    int offset = 0;                             // how many ms later rekordbox counts
    std::string problem;                        // why it is left out, or why it failed
};

struct SyncProgress { const char* stage; size_t done, total; float part; }; // `part`: of the whole check, or of everything to write
struct SyncOptions {
    Side primary = Side::serato;
    bool preview = false;           // work everything out, write nothing
    bool allow_deletes = false;     // the user has agreed to a large deletion
    std::filesystem::path only;     // sync just this file of the folder
    const std::atomic<bool>* cancel = nullptr;
    std::function<void(const SyncProgress&)> progress;
    std::function<void(const TrackView&)> written; // one program now holds this track's cues
};

struct SyncReport {
    struct Item { std::filesystem::path file; std::string text; };
    size_t tracks = 0;                    // music files in the folder
    size_t read = 0;                      // files that had to be opened, because they changed
    int to_serato = 0, to_rekordbox = 0;  // cues written, or that a preview would write
    int comments = 0;                     // written to rekordbox, or that a preview would write
    int waiting = 0, waiting_tracks = 0;  // cues for rekordbox that wait until it is closed
    int waiting_comments = 0;
    int deletes = 0;                      // tracks that lose a cue
    bool ask_deletes = false;             // nothing was written; run again with allow_deletes
    int conflicts = 0;
    int put_back = 0;                     // cues written again after Serato saved over them
    bool serato_open = false;             // tracks on a deck have to be loaded again
    bool cancelled = false;
    std::string rekordbox_problem;        // why nothing can be written to rekordbox, or read from it
    std::vector<TrackView> views;         // every track, in a fixed order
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
    std::string title, artist;
    bool pending = false;                 // the choice takes effect at the next sync
};
struct SyncedFolder {
    int64_t id = 0;
    std::filesystem::path folder;
    std::string synced;                   // when, or empty
    bool waiting = false;                 // a sync the user started still has cues for rekordbox
    bool there = false;
    std::filesystem::path moved_to;       // the same drive under another letter
};
struct HistoryItem {
    std::string time;
    std::filesystem::path folder, snapshot;
    int to_serato = 0, to_rekordbox = 0, conflicts = 0, problems = 0;
    bool was_restore = false;             // then to_serato counts files
    bool can_restore = false;             // its backup is still kept
    int comments = 0;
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
    // The same, before a sync has decided: the pad as both programs hold it now.
    void choose(const std::filesystem::path& file, int slot, const MaybeCue& serato, const MaybeCue& rekordbox, Side winner);
    void clear_conflicts();               // the settled ones
    std::vector<HistoryItem> history() const;
    // Treats the track as new: cues are combined and none are deleted.
    void forget(const std::filesystem::path& file);
    std::vector<SyncedFolder> folders() const;
    void check_new_folder(const std::filesystem::path& folder) const; // throws if it cannot be added
    int64_t add_folder(const std::filesystem::path& folder);
    void remove_folder(int64_t id);       // cues, files and history stay
    void move_folder(int64_t id, const std::filesystem::path& to);
    void mark_synced(int64_t id, bool waiting);
    void set_rekordbox(std::filesystem::path db) { rb_ = std::move(db); }
    const std::filesystem::path& rekordbox_db() const { return rb_; }
    const std::filesystem::path& data() const { return data_; }
    // What the repair at startup could not finish.
    const std::vector<std::string>& repairs() const { return repairs_; }

private:
    void set_choice(const std::string& key, int slot, MaybeCue s, MaybeCue r, int offset, Side winner, const std::optional<std::string>& seen_s, const std::optional<std::string>& seen_r);
    std::filesystem::path data_, rb_;
    void* lock_;
    Db db_;
    std::vector<std::string> repairs_;
};

} // namespace djsync
