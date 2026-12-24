#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;
struct sqlite3_stmt;

namespace djsync {

// One SQLite connection, to a rekordbox database (encrypted) or to one of DJSync's own files (plain).
class Db {
public:
    using Row = std::vector<std::optional<std::string>>;
    using Args = std::vector<std::optional<std::string>>;
    static Db open_rekordbox(const std::filesystem::path& copy, bool writable = false);
    static Db open_own(const std::filesystem::path& file);
    void exec(const std::string& sql, const Args& args = {}, const std::vector<std::vector<uint8_t>>& blobs = {}) const; // blobs bind after args
    int64_t changes() const;
    std::vector<Row> query(const std::string& sql, const Args& args = {}) const;
    std::vector<std::string> columns(const std::string& table) const;

private:
    std::unique_ptr<sqlite3_stmt, int (*)(sqlite3_stmt*)> prepare(const std::string& sql, const Args& args, const std::vector<std::vector<uint8_t>>& blobs) const;
    struct Close { void operator()(sqlite3* d) const; };
    std::unique_ptr<sqlite3, Close> db_;
};

struct RbCue {
    std::string id;
    int64_t in_ms = 0, out_ms = -1;
    int kind = 0;
    int color = -1;
    std::optional<int> color_table;
    std::string comment;
    // Pad number from 0, or nothing for a memory cue or active memory loop.
    std::optional<int> slot() const {
        if (kind >= 1 && kind <= 3) return kind - 1;
        if (kind >= 5) return kind - 2;
        return {};
    }
};

struct RbTrack {
    std::string id, path, title, comment;
    std::vector<RbCue> cues;
};

std::vector<RbTrack> read_tracks(const Db& db);

// Empty if DJSync knows this layout, otherwise the reason it will not write to it.
std::string why_read_only(const Db& db);

int kind_of_slot(int slot);

struct RbValue {
    int64_t ms = 0;
    std::optional<int> color_table;   // empty: rekordbox's default color
    std::string name;
    bool operator==(const RbValue&) const = default;
};
struct RbEdit {
    int slot = 0;
    std::optional<RbValue> to;        // empty means delete
};
struct RbComment { std::string was, to; }; // left alone if it no longer is `was`
struct RbTrackEdit {
    std::string content_id;
    std::vector<RbEdit> edits;
    std::optional<RbComment> comment;
};
struct RbResult {
    std::string content_id;
    int changed = 0;                  // cues
    std::string error;                // set when this track was skipped; the others still go through
    bool comment = false;             // it was written
    bool any() const { return changed > 0 || comment; }
};

using Tick = std::function<bool(size_t done)>; // called after each track; false abandons the write
// Works on a private copy. One transaction, then an integrity check. Throws if the whole write must be abandoned.
std::vector<RbResult> apply_to_copy(const std::filesystem::path& copy, const std::vector<RbTrackEdit>& tracks, const Tick& tick = {});

// Copies master.db with its -wal and -shm files. `live`: rekordbox may be running; the -shm is left out, since SQLite rebuilds it.
void copy_database(const std::filesystem::path& db, const std::filesystem::path& folder, bool live = false);
std::string database_state(const std::filesystem::path& db);  // hash of master.db and its -wal
// Swaps the finished copy in. Refuses if rekordbox is running, the file is in use, or it changed since `expected`.
void swap_database(const std::filesystem::path& db, const std::filesystem::path& copy, const std::string& expected);

// rekordbox stores where in a FLAC file a cue's block starts: "sample,byte,block size".
std::string flac_seek_info(const std::filesystem::path& file, int64_t ms);

} // namespace djsync
