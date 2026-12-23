#include "core/rekordbox.hpp"
#include "sqlite3mc_amalgamation.h"
#include <map>
#include <stdexcept>

namespace djsync {

// Every rekordbox 6 and 7 install uses this one published key; it is not tied to a user or machine.
static const char kKey[] = "402fd482c38817c35ffa8ffb8c7d93143b749e7d315df7a81732a1ff43608497";

void Db::Close::operator()(sqlite3* d) const { sqlite3_close_v2(d); }

static void check(sqlite3* d, int rc) {
    if (rc != SQLITE_OK) throw std::runtime_error(std::string("database: ") + (d ? sqlite3_errmsg(d) : "out of memory"));
}

Db Db::open_rekordbox(const std::filesystem::path& p) {
    Db r;
    sqlite3* d = nullptr;
    auto u8 = p.u8string();
    int rc = sqlite3_open_v2(reinterpret_cast<const char*>(u8.c_str()), &d, SQLITE_OPEN_READONLY, nullptr);
    r.db_.reset(d);
    check(d, rc);
    check(d, sqlite3_exec(d, "PRAGMA cipher='sqlcipher'; PRAGMA legacy=4;", nullptr, nullptr, nullptr));
    check(d, sqlite3_key(d, kKey, int(sizeof kKey - 1)));
    check(d, sqlite3_exec(d, "SELECT count(*) FROM sqlite_master", nullptr, nullptr, nullptr));
    return r;
}

std::vector<Db::Row> Db::query(const std::string& sql, const std::vector<std::string>& args) const {
    sqlite3_stmt* raw = nullptr;
    check(db_.get(), sqlite3_prepare_v2(db_.get(), sql.c_str(), -1, &raw, nullptr));
    std::unique_ptr<sqlite3_stmt, int (*)(sqlite3_stmt*)> st(raw, sqlite3_finalize);
    for (size_t i = 0; i < args.size(); i++)
        check(db_.get(), sqlite3_bind_text(raw, int(i + 1), args[i].c_str(), -1, SQLITE_TRANSIENT));
    std::vector<Row> out;
    int rc;
    while ((rc = sqlite3_step(raw)) == SQLITE_ROW) {
        Row r;
        for (int i = 0; i < sqlite3_column_count(raw); i++) {
            if (sqlite3_column_type(raw, i) == SQLITE_NULL) { r.emplace_back(); continue; }
            auto t = reinterpret_cast<const char*>(sqlite3_column_text(raw, i));
            r.emplace_back(std::string(t, size_t(sqlite3_column_bytes(raw, i))));
        }
        out.push_back(std::move(r));
    }
    if (rc != SQLITE_DONE) check(db_.get(), rc);
    return out;
}

std::vector<std::string> Db::columns(const std::string& table) const {
    std::vector<std::string> out;
    for (auto& r : query("SELECT name FROM pragma_table_info(?)", {table})) out.push_back(*r[0]);
    return out;
}

std::vector<RbTrack> read_tracks(const Db& db) {
    std::vector<RbTrack> out;
    std::map<std::string, size_t> at;
    for (auto& r : db.query("SELECT ID, FolderPath, Title FROM djmdContent WHERE rb_local_deleted = 0")) {
        at[r[0].value_or("")] = out.size();
        out.push_back({r[0].value_or(""), r[1].value_or(""), r[2].value_or(""), {}});
    }
    auto num = [](const std::optional<std::string>& s, int64_t d) { return s && !s->empty() ? std::stoll(*s) : d; };
    for (auto& r : db.query("SELECT ID, ContentID, InMsec, OutMsec, Kind, Color, ColorTableIndex, Comment FROM djmdCue "
                            "WHERE rb_local_deleted = 0 ORDER BY InMsec")) {
        auto it = at.find(r[1].value_or(""));
        if (it == at.end()) continue;
        RbCue c;
        c.id = r[0].value_or("");
        c.in_ms = num(r[2], 0);
        c.out_ms = num(r[3], -1);
        c.kind = int(num(r[4], 0));
        c.color = int(num(r[5], -1));
        if (r[6]) c.color_table = int(num(r[6], 0));
        c.comment = r[7].value_or("");
        out[it->second].cues.push_back(std::move(c));
    }
    return out;
}

} // namespace djsync
