#include "core/rekordbox.hpp"
#include "core/win.hpp"
#include <windows.h>
#include <algorithm>
#include <map>

namespace djsync {
namespace fs = std::filesystem;

using Text = std::optional<std::string>;

// djmdCue columns that appear in contentCue's JSON, in table order. Numbers are written bare.
struct JsonColumn { const char* name; bool text; };
static const JsonColumn kJson[] = {
    {"ID", true}, {"ContentID", true}, {"InMsec", false}, {"InFrame", false}, {"InMpegFrame", false}, {"InMpegAbs", false},
    {"OutMsec", false}, {"OutFrame", false}, {"OutMpegFrame", false}, {"OutMpegAbs", false}, {"Kind", false}, {"Color", false},
    {"ColorTableIndex", false}, {"ActiveLoop", false}, {"Comment", true}, {"BeatLoopSize", false}, {"CueMicrosec", false},
    {"InPointSeekInfo", true}, {"OutPointSeekInfo", true}, {"ContentUUID", true}, {"UUID", true}, {"created_at", true}, {"updated_at", true}};

static std::string json_string(const std::string& s) {
    std::string o = "\"";
    for (char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\b': o += "\\b"; break;
        case '\f': o += "\\f"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (uint8_t(c) < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; }
            else o.push_back(c);
        }
    }
    return o + "\"";
}

static std::string cues_json(const Db& d, const std::string& content) {
    std::string cols;
    for (auto& c : kJson) cols += (cols.empty() ? "" : ",") + std::string(c.name);
    std::string out = "[";
    for (auto& r : d.query("SELECT " + cols + " FROM djmdCue WHERE ContentID=? AND rb_local_deleted=0 ORDER BY rowid", {content})) {
        out += out.size() > 1 ? ",{" : "{";
        bool first = true;
        for (size_t i = 0; i < r.size(); i++) {
            if (!r[i]) continue;
            std::string v = *r[i];
            // "2026-12-24 04:03:07.545 +00:00" becomes "2026-12-24T04:03:07.545+00:00"
            if (std::string_view(kJson[i].name).ends_with("_at") && v.size() > 20) {
                v[10] = 'T';
                std::erase(v, ' ');
            }
            out += std::string(first ? "\"" : ",\"") + kJson[i].name + "\":" + (kJson[i].text ? json_string(v) : v);
            first = false;
        }
        out += "}";
    }
    return out + "]";
}

std::string why_read_only(const Db& d) {
    static const std::vector<std::string> cue = {
        "ID", "ContentID", "InMsec", "InFrame", "InMpegFrame", "InMpegAbs", "OutMsec", "OutFrame", "OutMpegFrame", "OutMpegAbs", "Kind", "Color",
        "ColorTableIndex", "ActiveLoop", "Comment", "BeatLoopSize", "CueMicrosec", "InPointSeekInfo", "OutPointSeekInfo", "ContentUUID", "UUID",
        "rb_data_status", "rb_local_data_status", "rb_local_deleted", "rb_local_synced", "usn", "rb_local_usn", "created_at", "updated_at"};
    static const std::vector<std::string> content_cue = {
        "ID", "ContentID", "Cues", "rb_cue_count", "UUID", "rb_data_status", "rb_local_data_status", "rb_local_deleted", "rb_local_synced", "usn",
        "rb_local_usn", "created_at", "updated_at"};
    if (d.columns("djmdCue") != cue || d.columns("contentCue") != content_cue) return "this rekordbox version stores cues in a layout DJSync does not know";
    auto have = d.columns("djmdContent");
    for (const char* c : {"ID", "FolderPath", "FileType", "SampleRate", "CueUpdated", "Commnt", "TrackInfoUpdated", "UUID", "rb_local_deleted", "rb_local_usn", "updated_at"})
        if (std::find(have.begin(), have.end(), c) == have.end()) return "this rekordbox version stores tracks in a layout DJSync does not know";
    auto v = d.query("SELECT DBVersion FROM djmdProperty");
    if (v.size() != 1 || v[0][0] != "6000") return "this rekordbox database version is not one DJSync has been tested with";
    if (d.query("SELECT int_1 FROM agentRegistry WHERE registry_id='localUpdateCount' AND int_1 IS NOT NULL").size() != 1) return "rekordbox's change counter is missing";
    if (!d.query("SELECT name FROM sqlite_master WHERE type='trigger'").empty()) return "the rekordbox database has triggers DJSync does not know";
    // Seen empty with cloud sync off. What it holds with cloud sync on is not known, so do not risk a conflict.
    if (!d.query("SELECT 1 FROM cloudAgentRegistry LIMIT 1").empty()) return "rekordbox Cloud Library Sync may be on, and DJSync has not been tested with it";
    return {};
}

int kind_of_slot(int s) { return s < 3 ? s + 1 : s + 2; }

static bool is_count(const std::string& s) { return !s.empty() && s.size() <= 9 && s.find_first_not_of("0123456789") == s.npos; }

// rekordbox 6.8.5, when a comment is typed: the text, one more change of the track's details, and the change counter up by two.
static bool edit_comment(const Db& d, const std::string& id, const RbComment& c) {
    auto rows = d.query("SELECT Commnt, TrackInfoUpdated FROM djmdContent WHERE ID=? AND rb_local_deleted=0", {id});
    if (rows.size() != 1) throw std::runtime_error("the track is no longer in the rekordbox collection");
    const std::string now = rows[0][0].value_or(""), updated = rows[0][1].value_or("0");
    if (now != c.was || now == c.to) return false;
    if (!is_count(updated)) throw std::runtime_error("the rekordbox entry has unexpected values");
    if (c.to.find('\0') != c.to.npos) throw std::runtime_error("the comment contains an invalid character");
    const std::string usn = std::to_string(std::stoll(*d.query("SELECT int_1 FROM agentRegistry WHERE registry_id='localUpdateCount'")[0][0]) + 2);
    d.exec("UPDATE djmdContent SET Commnt=?, TrackInfoUpdated=?, rb_local_usn=CAST(? AS INTEGER), updated_at=? WHERE ID=?", {c.to, std::to_string(std::stoll(updated) + 1), usn, utc_now(false), id});
    d.exec("UPDATE agentRegistry SET int_1=CAST(? AS INTEGER) WHERE registry_id='localUpdateCount'", {usn});
    if (d.query("SELECT Commnt FROM djmdContent WHERE ID=?", {id})[0][0] != c.to) throw std::runtime_error("the rekordbox comment did not read back correctly");
    return true;
}

// Edits the cues of one track inside a savepoint. Returns how many changed.
static int edit_track(const Db& d, const RbTrackEdit& t) {
    auto rows = d.query("SELECT FolderPath, FileType, UUID, CueUpdated FROM djmdContent WHERE ID=? AND rb_local_deleted=0", {t.content_id});
    if (rows.size() != 1) throw std::runtime_error("the track is no longer in the rekordbox collection");
    const std::string path = rows[0][0].value_or(""), type = rows[0][1].value_or(""), uuid = rows[0][2].value_or(""), updated = rows[0][3].value_or("0");
    if (type != "1" && type != "4" && type != "5" && type != "11" && type != "12") throw std::runtime_error("rekordbox cues for this file type have not been tested");
    if (uuid.empty() || !is_count(updated)) throw std::runtime_error("the rekordbox entry has unexpected values");

    auto old_json = d.query("SELECT ID, Cues FROM contentCue WHERE ContentID=? AND rb_local_deleted=0", {t.content_id});
    if (old_json.size() > 1) throw std::runtime_error("rekordbox holds two cue lists for this track");
    // If DJSync cannot reproduce what rekordbox wrote, it does not understand this track well enough to change it.
    std::string expect = cues_json(d, t.content_id);
    if (old_json.empty() ? expect != "[]" : (old_json[0][1] != expect || old_json[0][0] != uuid)) throw std::runtime_error("rekordbox's two cue lists for this track do not match");

    int changed = 0;
    for (auto& e : t.edits) {
        if (e.slot < 0 || e.slot > 7) throw std::runtime_error("rekordbox has 8 hot cue pads");
        const std::string kind = std::to_string(kind_of_slot(e.slot));
        auto have = d.query("SELECT ID, InMsec, OutMsec, ColorTableIndex, Comment FROM djmdCue WHERE ContentID=? AND Kind=? AND rb_local_deleted=0", {t.content_id, kind});
        if (have.size() > 1) throw std::runtime_error("two rekordbox cues share one pad");
        if (!have.empty() && have[0][2] != "-1") throw std::runtime_error("the pad holds a loop, which DJSync cannot change yet");
        if (!e.to) {
            if (have.empty()) continue;
            d.exec("DELETE FROM djmdCue WHERE ID=?", {have[0][0]});
            changed++;
            continue;
        }
        const RbValue& v = *e.to;
        if (v.ms < 0) throw std::runtime_error("a rekordbox cue cannot start before the track");
        if (v.name.find('\0') != v.name.npos) throw std::runtime_error("a cue name contains an invalid character");
        if (v.color_table && (*v.color_table < 1 || *v.color_table > 64)) throw std::runtime_error("unknown rekordbox cue color");
        Text color = v.color_table ? Text(std::to_string(*v.color_table)) : Text(), name = v.name.empty() ? Text() : Text(v.name);
        const std::string ms = std::to_string(v.ms);
        if (!have.empty() && have[0][1] == ms) {
            auto same = [](const Text& a, const Text& b, const char* none) { return a.value_or(none) == b.value_or(none); };
            if (same(have[0][3], color, "0") && same(have[0][4], name, "")) continue;
            d.exec("UPDATE djmdCue SET ColorTableIndex=CAST(? AS INTEGER), Comment=?, updated_at=? WHERE ID=?", {color, name, utc_now(false), have[0][0]});
            changed++;
            continue;
        }
        // rekordbox has no move: it removes the row and adds a new one.
        if (!have.empty()) d.exec("DELETE FROM djmdCue WHERE ID=?", {have[0][0]});
        Text seek, seek_out;
        if (type == "5") { seek = flac_seek_info(fs::path(std::u8string(path.begin(), path.end())), v.ms); seek_out = "0,0,0"; }
        std::string id;
        do id = std::to_string(random_u32()); while (id.size() < 6 || !d.query("SELECT 1 FROM djmdCue WHERE ID=?", {id}).empty());
        const std::string now = utc_now(false);
        d.exec("INSERT INTO djmdCue (ID, ContentID, InMsec, InFrame, InMpegFrame, InMpegAbs, OutMsec, OutFrame, OutMpegFrame, OutMpegAbs, Kind, Color, "
               "ColorTableIndex, ActiveLoop, Comment, BeatLoopSize, CueMicrosec, InPointSeekInfo, OutPointSeekInfo, ContentUUID, UUID, rb_data_status, "
               "rb_local_data_status, rb_local_deleted, rb_local_synced, usn, rb_local_usn, created_at, updated_at) "
               "VALUES (?,?,CAST(? AS INTEGER),CAST(? AS INTEGER),0,0,-1,0,0,0,CAST(? AS INTEGER),-1,CAST(? AS INTEGER),NULL,?,NULL,NULL,?,?,?,?,0,0,0,0,NULL,NULL,?,?)",
               {id, t.content_id, ms, std::to_string(v.ms * 15 / 100), kind, color, name, seek, seek_out, uuid, new_uuid(), now, now});
        changed++;
    }
    if (!changed) return 0;

    int64_t usn = std::stoll(*d.query("SELECT int_1 FROM agentRegistry WHERE registry_id='localUpdateCount'")[0][0]);
    const std::string now = utc_now(false), json = cues_json(d, t.content_id);
    d.exec("UPDATE djmdContent SET CueUpdated=?, rb_local_usn=CAST(? AS INTEGER), updated_at=? WHERE ID=?", {std::to_string(std::stoll(updated) + changed), std::to_string(usn + 1), now, t.content_id});
    if (old_json.empty())
        d.exec("INSERT INTO contentCue (ID, ContentID, Cues, rb_cue_count, UUID, rb_data_status, rb_local_data_status, rb_local_deleted, rb_local_synced, usn, rb_local_usn, created_at, updated_at) "
               "VALUES (?,?,?,NULL,?,0,0,0,0,NULL,CAST(? AS INTEGER),?,?)", {uuid, t.content_id, json, new_uuid(), std::to_string(usn + 2), now, now});
    else
        d.exec("UPDATE contentCue SET Cues=?, rb_local_usn=CAST(? AS INTEGER), updated_at=? WHERE ID=?", {json, std::to_string(usn + 2), now, uuid});
    d.exec("UPDATE agentRegistry SET int_1=CAST(? AS INTEGER) WHERE registry_id='localUpdateCount'", {std::to_string(usn + 2)});

    // Read back what was asked for.
    for (auto& e : t.edits) {
        auto r = d.query("SELECT InMsec, IFNULL(ColorTableIndex,0), IFNULL(Comment,'') FROM djmdCue WHERE ContentID=? AND Kind=? AND rb_local_deleted=0", {t.content_id, std::to_string(kind_of_slot(e.slot))});
        bool ok = e.to ? r.size() == 1 && r[0][0] == std::to_string(e.to->ms) && r[0][1] == std::to_string(e.to->color_table.value_or(0)) && r[0][2] == e.to->name : r.empty();
        if (!ok) throw std::runtime_error("the rekordbox cue did not read back correctly");
    }
    return changed;
}

std::vector<RbResult> apply_to_copy(const fs::path& copy, const std::vector<RbTrackEdit>& tracks, const Tick& tick) {
    std::vector<RbResult> out;
    Db d = Db::open_rekordbox(copy, true);
    if (auto why = why_read_only(d); !why.empty()) throw std::runtime_error(why);
    d.exec("BEGIN IMMEDIATE");
    for (auto& t : tracks) {
        RbResult r{t.content_id, 0, {}};
        d.exec("SAVEPOINT track");
        try {
            if (!t.edits.empty()) r.changed = edit_track(d, t);
            if (t.comment) r.comment = edit_comment(d, t.content_id, *t.comment);
        } catch (const std::exception& e) {
            d.exec("ROLLBACK TO track");
            r.changed = 0;
            r.error = e.what();
        }
        d.exec("RELEASE track");
        out.push_back(r);
        if (tick && !tick(out.size())) throw std::runtime_error("stopped");
    }
    d.exec("COMMIT");
    auto ok = d.query("PRAGMA integrity_check");
    if (ok.size() != 1 || ok[0][0] != "ok") throw std::runtime_error("the rekordbox copy failed its integrity check");
    // Fold the write-ahead log into the main file, so one file holds everything.
    auto cp = d.query("PRAGMA wal_checkpoint(TRUNCATE)");
    if (cp.size() != 1 || cp[0][0] != "0") throw std::runtime_error("the rekordbox copy could not be finished");
    return out;
}

static fs::path beside(const fs::path& db, const wchar_t* suffix) { fs::path p = db; p += suffix; return p; }

void copy_database(const fs::path& db, const fs::path& folder, bool live) {
    for (const wchar_t* s : {L"", L"-wal", L"-shm"}) {
        fs::path from = beside(db, s);
        if (live && s == std::wstring_view(L"-shm")) continue;
        if (!*s || fs::exists(from)) copy_file_flushed(from, folder / from.filename(), live);
    }
}

std::string database_state(const fs::path& db) {
    std::string s = hex(hash_file(db));
    fs::path wal = beside(db, L"-wal");
    if (fs::exists(wal) && fs::file_size(wal)) s += "+" + hex(hash_file(wal));
    return s;
}

void swap_database(const fs::path& db, const fs::path& copy, const std::string& expected) {
    if (process_running(rekordbox_exe)) throw std::runtime_error("rekordbox is open. Close it, then try again");
    fs::path wal = beside(db, L"-wal");
    if (fs::exists(beside(copy, L"-wal")) && fs::file_size(beside(copy, L"-wal"))) throw std::runtime_error("the rekordbox copy is not finished");
    // A log beside the old database would be replayed over the new one and damage it.
    if (fs::exists(wal) && fs::file_size(wal)) throw std::runtime_error("rekordbox did not close cleanly. Open and close rekordbox once, then try again");
    fs::path tmp = beside(db, kTempSuffix), old = beside(db, kOldSuffix);
    remove_quietly(tmp);
    struct Cleanup { const fs::path& t; ~Cleanup() { remove_quietly(t); } } clean{tmp};
    copy_file_flushed(copy, tmp);
    step("database copied");
    Sha want = hash_file(copy);
    if (hash_file(tmp) != want) throw std::runtime_error("the new rekordbox database did not copy correctly");
    // Nobody else may have the file open.
    HANDLE h = CreateFileW(long_path(db).c_str(), GENERIC_READ, FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw_file_error("replace", db, GetLastError());
    CloseHandle(h);
    if (database_state(db) != expected) throw std::runtime_error("the rekordbox database changed during the sync. Nothing was written; try again");
    if (process_running(rekordbox_exe)) throw std::runtime_error("rekordbox was just opened. Close it, then try again");
    remove_quietly(beside(db, L"-shm"));
    remove_quietly(wal);
    step("database ready");
    replace_file(db, tmp, old);
    step("database replaced");
    bool good = false;
    try { good = hash_file(db) == want; } catch (...) {}
    if (!good) {
        put_back(db, old);
        throw std::runtime_error("the rekordbox database did not read back correctly, so the original was put back");
    }
    remove_quietly(old);
}

// CRC-8 (poly 0x07) of a FLAC frame header and CRC-16 (poly 0x8005) of a whole frame, from the FLAC specification.
static uint8_t crc8(View v) {
    uint8_t c = 0;
    for (uint8_t b : v) { c ^= b; for (int i = 0; i < 8; i++) c = uint8_t(c & 0x80 ? c << 1 ^ 0x07 : c << 1); }
    return c;
}
static uint16_t flac_crc16(View v) {
    uint16_t c = 0;
    for (uint8_t b : v) { c ^= uint16_t(b << 8); for (int i = 0; i < 8; i++) c = uint16_t(c & 0x8000 ? c << 1 ^ 0x8005 : c << 1); }
    return c;
}
// Frame number if a valid fixed-block frame header starts here.
static std::optional<uint32_t> frame_number(View v) {
    if (v.size() < 16 || v[0] != 0xFF || v[1] != 0xF8) return {};
    size_t n = 4;
    uint32_t x = v[n++];
    int more = x < 0x80 ? 0 : (x & 0xE0) == 0xC0 ? 1 : (x & 0xF0) == 0xE0 ? 2 : (x & 0xF8) == 0xF0 ? 3 : (x & 0xFC) == 0xF8 ? 4 : (x & 0xFE) == 0xFC ? 5 : -1;
    if (more < 0) return {};
    if (more) x &= 0x3Fu >> more;
    for (; more; more--) { if ((v[n] & 0xC0) != 0x80) return {}; x = x << 6 | (v[n++] & 0x3F); }
    int bs = v[2] >> 4, sr = v[2] & 15;
    n += bs == 6 ? 1 : bs == 7 ? 2 : 0;
    n += sr == 12 ? 1 : sr == 13 || sr == 14 ? 2 : 0;
    if (n >= v.size() || crc8(v.first(n)) != v[n]) return {};
    return x;
}

std::string flac_seek_info(const fs::path& p, int64_t ms) {
    WinFile f(p, WinFile::Mode::read);
    Bytes h = f.read(0, 4);
    if (std::string(h.begin(), h.end()) != "fLaC") throw FormatError("this FLAC file has an unusual start");
    uint64_t at = 4, rate = 0, total = 0;
    uint32_t block = 0;
    for (bool last = false; !last;) {
        Bytes b = f.read(at, 4);
        last = b[0] & 0x80;
        uint32_t n = uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
        if ((b[0] & 127) == 0) {
            Bytes s = f.read(at + 4, 18);
            block = uint32_t(s[0]) << 8 | s[1];
            if (block != (uint32_t(s[2]) << 8 | s[3])) throw FormatError("FLAC files with changing block sizes are not supported");
            rate = uint32_t(s[10]) << 12 | uint32_t(s[11]) << 4 | s[12] >> 4;
            total = uint64_t(s[13] & 15) << 32 | uint64_t(s[14]) << 24 | uint64_t(s[15]) << 16 | uint64_t(s[16]) << 8 | s[17];
        }
        at += 4 + n;
    }
    if (!rate || !block) throw FormatError("the FLAC header is damaged");
    uint64_t sample = uint64_t(ms) * rate / 1000;
    if (total && sample >= total) throw FormatError("the cue is after the end of the track");
    const uint64_t target = sample / block, audio = at, size = f.size();
    // Follow the frames in order: each must carry the next number.
    uint64_t next = 0, start = 0;
    bool found = false;
    constexpr uint64_t kStep = 1 << 20;
    for (uint64_t base = audio; base < size; base += kStep) {
        Bytes b = f.read(base, std::min(kStep + 16, size - base));
        for (size_t i = 0; i < std::min<size_t>(b.size(), size_t(kStep)); i++) {
            if (b[i] != 0xFF) continue;
            auto n = frame_number(View(b).subspan(i, std::min<size_t>(16, b.size() - i)));
            if (!n || *n != next) continue;
            if (found) {
                Bytes frame = f.read(start, base + i - start);
                uint16_t crc = uint16_t(frame[frame.size() - 2] << 8 | frame.back());
                if (flac_crc16(View(frame).first(frame.size() - 2)) != crc) throw FormatError("the FLAC audio around the cue could not be verified");
                return std::to_string(target * block) + "," + std::to_string(start - audio) + "," + std::to_string(block);
            }
            if (next == 0 && base + i != audio) throw FormatError("the FLAC audio does not start where expected");
            if (*n == target) { found = true; start = base + i; }
            next++;
        }
    }
    throw FormatError("the cue's place in the FLAC file could not be found");
}

} // namespace djsync
