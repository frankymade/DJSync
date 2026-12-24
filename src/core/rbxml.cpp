#include "core/rbxml.hpp"
#include <cstdio>

namespace djsync {

static std::string xml(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else if (uint8_t(c) >= 0x20) o += c;
    }
    return o;
}
static std::string location(const std::filesystem::path& p) {
    std::string o = "file://localhost/";
    auto u = p.generic_u8string();
    for (char8_t ch : u) {
        const uint8_t c = uint8_t(ch);
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (c && std::string_view("/-_.~:").find(char(c)) != std::string_view::npos);
        char b[4];
        snprintf(b, sizeof b, "%%%02X", c);
        if (plain) o += char(c); else o += b;
    }
    return o;
}

void export_rekordbox_xml(const std::filesystem::path& to, const std::vector<TrackView>& tracks) {
    const std::string n = std::to_string(tracks.size());
    std::string s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<DJ_PLAYLISTS Version=\"1.0.0\">\r\n  <PRODUCT Name=\"DJSync\" Version=\"1.0.0\" Company=\"\"/>\r\n  <COLLECTION Entries=\"" + n + "\">\r\n";
    int id = 0;
    for (auto& t : tracks) {
        s += "    <TRACK TrackID=\"" + std::to_string(++id) + "\" Name=\"" + xml(t.title) + "\" Artist=\"" + xml(t.artist) + "\" TotalTime=\"" + std::to_string(int(t.seconds + 0.5)) + "\" Location=\"" + location(t.file) + "\">\r\n";
        for (auto& c : t.serato) {
            if (!c || c->has_loop) continue;
            const HotCue r = to_rekordbox(*c, std::nullopt, t.offset);
            char b[160];
            snprintf(b, sizeof b, "\" Type=\"0\" Start=\"%d.%03d\" Num=\"%d\" Red=\"%d\" Green=\"%d\" Blue=\"%d\"/>\r\n", r.ms / 1000, r.ms % 1000, r.slot, int(r.rgb >> 16 & 255), int(r.rgb >> 8 & 255), int(r.rgb & 255));
            s += "      <POSITION_MARK Name=\"" + xml(r.name) + b;
        }
        s += "    </TRACK>\r\n";
    }
    s += "  </COLLECTION>\r\n  <PLAYLISTS>\r\n    <NODE Type=\"0\" Name=\"ROOT\" Count=\"1\">\r\n      <NODE Name=\"DJSync\" Type=\"1\" KeyType=\"0\" Entries=\"" + n + "\">\r\n";
    for (int i = 1; i <= id; i++) s += "        <TRACK Key=\"" + std::to_string(i) + "\"/>\r\n";
    s += "      </NODE>\r\n    </NODE>\r\n  </PLAYLISTS>\r\n</DJ_PLAYLISTS>\r\n";
    std::filesystem::path tmp = to;
    tmp += kTempSuffix;
    remove_quietly(tmp);
    try {
        WinFile f(tmp, WinFile::Mode::create);
        f.write(View(reinterpret_cast<const uint8_t*>(s.data()), s.size()));
        f.flush();
        f.close();
        std::filesystem::rename(long_path(tmp), long_path(to)); // replaces an earlier export
    } catch (...) { remove_quietly(tmp); throw; }
}

} // namespace djsync
