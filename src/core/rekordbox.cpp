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

static sqlite3* open_file(const std::filesystem::path& p, int flags) {
    sqlite3* d = nullptr;
    auto u8 = p.u8string();
    int rc = sqlite3_open_v2(reinterpret_cast<const char*>(u8.c_str()), &d, flags, nullptr);
    if (rc != SQLITE_OK) {
        std::string m = d ? sqlite3_errmsg(d) : "out of memory";
        sqlite3_close_v2(d);
        throw std::runtime_error("database: " + m);
    }
    sqlite3_busy_timeout(d, 2000);
    return d;
}

Db Db::open_rekordbox(const std::filesystem::path& p, bool writable) {
    Db r;
    sqlite3* d = open_file(p, writable ? SQLITE_OPEN_READWRITE : SQLITE_OPEN_READONLY);
    r.db_.reset(d);
    check(d, sqlite3_exec(d, "PRAGMA cipher='sqlcipher'; PRAGMA legacy=4;", nullptr, nullptr, nullptr));
    check(d, sqlite3_key(d, kKey, int(sizeof kKey - 1)));
    check(d, sqlite3_exec(d, "SELECT count(*) FROM sqlite_master", nullptr, nullptr, nullptr));
    return r;
}

Db Db::open_own(const std::filesystem::path& p) {
    Db r;
    r.db_.reset(open_file(p, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE));
    r.exec("PRAGMA synchronous=FULL");
    return r;
}

std::unique_ptr<sqlite3_stmt, int (*)(sqlite3_stmt*)> Db::prepare(const std::string& sql, const Args& args, const std::vector<std::vector<uint8_t>>& blobs) const {
    sqlite3_stmt* raw = nullptr;
    check(db_.get(), sqlite3_prepare_v2(db_.get(), sql.c_str(), -1, &raw, nullptr));
    std::unique_ptr<sqlite3_stmt, int (*)(sqlite3_stmt*)> st(raw, sqlite3_finalize);
    int n = 0;
    for (auto& a : args)
        check(db_.get(), a ? sqlite3_bind_text(raw, ++n, a->c_str(), int(a->size()), SQLITE_TRANSIENT) : sqlite3_bind_null(raw, ++n));
    for (auto& b : blobs)
        check(db_.get(), sqlite3_bind_blob64(raw, ++n, b.empty() ? static_cast<const void*>("") : b.data(), b.size(), SQLITE_TRANSIENT));
    return st;
}

void Db::exec(const std::string& sql, const Args& args, const std::vector<std::vector<uint8_t>>& blobs) const {
    auto st = prepare(sql, args, blobs);
    int rc;
    while ((rc = sqlite3_step(st.get())) == SQLITE_ROW) {}
    if (rc != SQLITE_DONE) check(db_.get(), rc);
}

int64_t Db::changes() const { return sqlite3_changes64(db_.get()); }

std::vector<Db::Row> Db::query(const std::string& sql, const Args& args) const {
    auto st = prepare(sql, args, {});
    sqlite3_stmt* raw = st.get();
    std::vector<Row> out;
    int rc;
    while ((rc = sqlite3_step(raw)) == SQLITE_ROW) {
        Row r;
        for (int i = 0; i < sqlite3_column_count(raw); i++) {
            if (sqlite3_column_type(raw, i) == SQLITE_NULL) { r.emplace_back(); continue; }
            auto t = reinterpret_cast<const char*>(sqlite3_column_blob(raw, i));
            int n = sqlite3_column_bytes(raw, i);
            r.emplace_back(n ? std::string(t, size_t(n)) : std::string());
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
    const auto have = db.columns("djmdContent");
    const std::string comment = std::find(have.begin(), have.end(), "Commnt") != have.end() ? "Commnt" : "NULL";
    for (auto& r : db.query("SELECT ID, FolderPath, Title, " + comment + " FROM djmdContent WHERE rb_local_deleted = 0")) {
        at[r[0].value_or("")] = out.size();
        out.push_back({r[0].value_or(""), r[1].value_or(""), r[2].value_or(""), r[3].value_or(""), {}});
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
