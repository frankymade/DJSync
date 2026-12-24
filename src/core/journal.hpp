#pragma once
#include "core/rekordbox.hpp"
#include "core/tagwrite.hpp"

namespace djsync {

constexpr int kKeepSnapshots = 20;

// One folder per sync: snapshot.db with every original tag, plus the full rekordbox database.
class Snapshot {
public:
    static Snapshot create(const std::filesystem::path& root);
    static Snapshot open(const std::filesystem::path& folder);

    // Records the change, then lets the write go ahead.
    std::optional<FileChange> write_tags(const std::filesystem::path& file, const serato::MarkerTags& want);
    // Backs up, edits a copy, checks it, swaps it in. The database stays untouched if nothing changed.
    std::vector<RbResult> write_rekordbox(const std::filesystem::path& db, const std::vector<RbTrackEdit>& tracks, const Tick& tick = {});

    struct Restored { int files = 0, unchanged = 0, cues_only = 0; bool database = false; std::vector<std::string> problems; };
    // Puts everything back, recording the restore in a new snapshot so it can be undone too.
    Restored restore(Snapshot& undo) const;

    const std::filesystem::path& folder() const { return dir_; }
    const Db& db() const { return db_; }

private:
    Snapshot(std::filesystem::path dir, Db db) : dir_(std::move(dir)), db_(std::move(db)) {}
    std::filesystem::path dir_;
    Db db_;
};

// Finishes or undoes whatever an interrupted run left half done, using the snapshots. Returns what needs the user's attention.
// Every other leftover is a temporary copy made by DJSync.
std::vector<std::string> recover(const std::filesystem::path& root);

std::vector<std::filesystem::path> list_snapshots(const std::filesystem::path& root); // oldest first
void prune_snapshots(const std::filesystem::path& root, int keep = kKeepSnapshots);

} // namespace djsync
