#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace djsync {

// A read-only connection. Works on encrypted rekordbox databases and on plain SQLite files.
class Db {
public:
    using Row = std::vector<std::optional<std::string>>;
    static Db open_rekordbox(const std::filesystem::path& copy);
    std::vector<Row> query(const std::string& sql, const std::vector<std::string>& args = {}) const;
    std::vector<std::string> columns(const std::string& table) const;

private:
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
    std::string id, path, title;
    std::vector<RbCue> cues;
};

std::vector<RbTrack> read_tracks(const Db& db);

} // namespace djsync
