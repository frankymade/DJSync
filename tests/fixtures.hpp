#pragma once
// Synthetic files and databases shared by the tests.
#include "core/library.hpp"
#include "doctest.h"
#include "sqlite3mc_amalgamation.h"
#include <windows.h>
#include <fstream>


using namespace djsync;
namespace fs = std::filesystem;
using serato::CueEdit;
using serato::HotCue;

namespace {

struct TempDir {
    fs::path p = fs::temp_directory_path() / ("djsync-test-" + new_uuid());
    TempDir() { fs::create_directories(p); }
    ~TempDir() { std::error_code e; fs::remove_all(p, e); }
};
void save(const fs::path& p, const Bytes& b) { std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(b.data()), std::streamsize(b.size())); }
Bytes load(const fs::path& p) { std::ifstream f(p, std::ios::binary); return Bytes(std::istreambuf_iterator<char>(f), {}); }
void le32(Bytes& b, uint32_t v) { for (int s = 0; s < 32; s += 8) b.push_back(uint8_t(v >> s)); }

Bytes noise(size_t n, uint32_t seed) {
    Bytes b(n);
    for (auto& x : b) { seed = seed * 1103515245 + 12345; x = uint8_t(seed >> 16) & 0x7F; }
    return b;
}
Bytes id3(int ver, size_t padding, bool flags = false) {
    Bytes f;
    put(f, "TIT2"); put_be32(f, 6); f.insert(f.end(), {0, 0, 0}); put(f, "Title");
    put(f, "APIC"); if (ver == 4) f.insert(f.end(), {0, 0, 2, 0x2C}); else put_be32(f, 300); // both mean 300
    f.insert(f.end(), {0, 0}); put(f, View(noise(300, 5)));
    f.resize(f.size() + padding);
    Bytes t{'I', 'D', '3', uint8_t(ver), 0, uint8_t(flags ? 0x80 : 0), 0, 0, uint8_t(f.size() >> 7), uint8_t(f.size() & 127)};
    put(t, View(f));
    return t;
}
Bytes mpeg_audio() {
    Bytes b;
    for (int i = 0; i < 20; i++) { // 128 kbit/s, 44.1 kHz, 417 bytes
        Bytes f = noise(417, uint32_t(i));
        f[0] = 0xFF; f[1] = 0xFB; f[2] = 0x90; f[3] = 0x00;
        put(b, View(f));
    }
    return b;
}
Bytes mp3(int ver, size_t padding) { Bytes b = ver ? id3(ver, padding) : Bytes{}; put(b, View(mpeg_audio())); return b; }
Bytes riff(bool wav, const Bytes& tag) {
    auto n = [&](Bytes& b, uint32_t v) { if (wav) le32(b, v); else put_be32(b, v); };
    Bytes c;
    put(c, wav ? "WAVE" : "AIFF");
    put(c, wav ? "fmt " : "COMM"); n(c, 16); put(c, View(noise(16, 1)));
    put(c, wav ? "data" : "SSND"); n(c, 1001); put(c, View(noise(1001, 2))); c.push_back(0);
    if (!tag.empty()) { put(c, wav ? "id3 " : "ID3 "); n(c, uint32_t(tag.size())); put(c, View(tag)); if (tag.size() & 1) c.push_back(0); }
    put(c, "LAST"); n(c, 2); put(c, "xy");
    Bytes b;
    put(b, wav ? "RIFF" : "FORM"); n(b, uint32_t(c.size())); put(b, View(c));
    return b;
}
Bytes flac(int padding, bool comments) {
    Bytes b;
    put(b, "fLaC");
    Bytes info = noise(34, 3);
    b.push_back(!comments && padding < 0 ? 0x80 : 0); b.insert(b.end(), {0, 0, 34}); put(b, View(info));
    if (comments) {
        Bytes c;
        le32(c, 4); put(c, "test"); le32(c, 1); le32(c, 9); put(c, "TITLE=abc");
        b.push_back(padding < 0 ? 0x84 : 4); b.insert(b.end(), {0, 0, uint8_t(c.size())}); put(b, View(c));
    }
    if (padding >= 0) { b.push_back(0x81); b.insert(b.end(), {0, uint8_t(padding >> 8), uint8_t(padding)}); b.resize(b.size() + size_t(padding)); }
    b.push_back(0xFF); b.push_back(0xF8);
    put(b, View(noise(5000, 4)));
    return b;
}
Bytes atom(const char* id, const Bytes& d) { Bytes b; put_be32(b, uint32_t(d.size() + 8)); put(b, id); put(b, View(d)); return b; }
Bytes cat(std::initializer_list<Bytes> v) { Bytes b; for (auto& x : v) put(b, View(x)); return b; }
Bytes m4a(bool moov_first, int free_space) {
    Bytes audio = noise(4000, 9), ftyp = atom("ftyp", Bytes{'M', '4', 'A', ' ', 0, 0, 0, 0});
    auto moov = [&](uint32_t first) {
        Bytes stco{0, 0, 0, 0, 0, 0, 0, 2};
        put_be32(stco, first); put_be32(stco, first + 1000);
        Bytes title = atom("\xA9nam", atom("data", Bytes{0, 0, 0, 1, 0, 0, 0, 0, 'h', 'i'}));
        Bytes meta = cat({Bytes(4), atom("hdlr", noise(25, 1)), atom("ilst", title)});
        if (free_space >= 0) put(meta, View(atom("free", Bytes(size_t(free_space)))));
        return atom("moov", cat({atom("mvhd", noise(100, 2)), atom("trak", atom("mdia", atom("minf", atom("stbl", atom("stco", stco))))), atom("udta", atom("meta", meta))}));
    };
    uint32_t start = uint32_t(ftyp.size() + (moov_first ? moov(0).size() : 0) + 8);
    return moov_first ? cat({ftyp, moov(start), atom("mdat", audio)}) : cat({ftyp, atom("mdat", audio), moov(start)});
}

serato::MarkerTags edited(const fs::path& p, const std::vector<CueEdit>& e) {
    auto t = read_serato_tags(p);
    return serato::apply_edits(marker_tags(t), t.container, e);
}
const std::vector<CueEdit> kTwo = {{0, HotCue{0, 1234, 0xCC0000, "Intro", false}}, {6, HotCue{6, 60000, 0x00CC00, "Drop \xC3\xA9", false}}};

fs::path make_db(const fs::path& dir, const char* extra = "") {
    fs::create_directories(dir);
    fs::path p = dir / "master.db";
    sqlite3* d = nullptr;
    sqlite3_open(reinterpret_cast<const char*>(p.u8string().c_str()), &d);
    const char key[] = "402fd482c38817c35ffa8ffb8c7d93143b749e7d315df7a81732a1ff43608497";
    sqlite3_exec(d, "PRAGMA cipher='sqlcipher'; PRAGMA legacy=4;", nullptr, nullptr, nullptr);
    sqlite3_key(d, key, int(sizeof key - 1));
    const std::string tail = "rb_data_status INTEGER DEFAULT 0, rb_local_data_status INTEGER DEFAULT 0, rb_local_deleted TINYINT DEFAULT 0, rb_local_synced TINYINT DEFAULT 0, usn BIGINT, rb_local_usn BIGINT, created_at DATETIME, updated_at DATETIME)";
    std::string sql = "PRAGMA journal_mode=WAL; CREATE TABLE djmdCue (ID VARCHAR PRIMARY KEY, ContentID VARCHAR, InMsec INTEGER, InFrame INTEGER, InMpegFrame INTEGER, InMpegAbs INTEGER, OutMsec INTEGER, OutFrame INTEGER, "
        "OutMpegFrame INTEGER, OutMpegAbs INTEGER, Kind INTEGER, Color INTEGER, ColorTableIndex INTEGER, ActiveLoop INTEGER, Comment VARCHAR, BeatLoopSize INTEGER, CueMicrosec INTEGER, InPointSeekInfo VARCHAR, "
        "OutPointSeekInfo VARCHAR, ContentUUID VARCHAR, UUID VARCHAR, " + tail + ";"
        "CREATE TABLE contentCue (ID VARCHAR PRIMARY KEY, ContentID VARCHAR, Cues TEXT, rb_cue_count INTEGER, UUID VARCHAR, " + tail + ";"
        "CREATE TABLE djmdContent (ID VARCHAR PRIMARY KEY, FolderPath VARCHAR, Title VARCHAR, FileType INTEGER, SampleRate INTEGER, CueUpdated VARCHAR, UUID VARCHAR, Commnt TEXT DEFAULT '', TrackInfoUpdated VARCHAR DEFAULT '2', " + tail + ";"
        "CREATE INDEX i1 ON djmdCue (ContentID, rb_local_deleted); CREATE INDEX i2 ON contentCue (ContentID);" // as in the real one
        "CREATE TABLE djmdProperty (DBID VARCHAR, DBVersion VARCHAR); INSERT INTO djmdProperty VALUES ('1','6000');"
        "CREATE TABLE agentRegistry (registry_id VARCHAR PRIMARY KEY, int_1 BIGINT); INSERT INTO agentRegistry VALUES ('localUpdateCount', 100);"
        "CREATE TABLE cloudAgentRegistry (ID VARCHAR);"
        "INSERT INTO djmdContent (ID, FolderPath, Title, FileType, UUID) VALUES ('1','C:/a.mp3','a',1,'uuid-a'),('2','C:/b.mp3','b',1,'uuid-b'),('3','C:/c.wav','c',11,'uuid-c');"
        "INSERT INTO contentCue (ID, ContentID, Cues) VALUES ('uuid-b','2','[{\"ID\":\"unexpected\"}]');" + extra;
    char* err = nullptr;
    sqlite3_exec(d, sql.c_str(), nullptr, nullptr, &err);
    REQUIRE_MESSAGE(!err, (err ? err : ""));
    sqlite3_close(d);
    return p;
}

} // namespace
