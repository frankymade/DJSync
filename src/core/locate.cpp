#include "core/locate.hpp"
#include "core/library.hpp"
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <functional>
#include <map>
#include <set>

namespace fs = std::filesystem;
namespace djsync {

static fs::path known(const KNOWNFOLDERID& id) {
    PWSTR s = nullptr;
    fs::path p;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &s))) p = s;
    CoTaskMemFree(s);
    return p;
}

fs::path find_serato_library() {
    std::error_code e;
    wchar_t local[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    // Version 4 and later, then the older ones.
    if (n && n < MAX_PATH) if (fs::path p = fs::path(local) / "Serato" / "Library" / "master.sqlite"; fs::exists(p, e)) return p;
    if (fs::path p = known(FOLDERID_Music) / "_Serato_" / "database V2"; fs::exists(p, e)) return p;
    return {};
}

// `database V2`: tagged blocks, each a name of 4 letters, a length and the data. A track is an `otrk` block; its `pfil` holds the path without the drive.
static std::vector<std::string> old_tracks(const fs::path& library) {
    WinFile f(library, WinFile::Mode::read);
    const Bytes all = f.read(0, f.size());
    auto blocks = [](View v, const std::function<void(std::string_view, View)>& each) {
        while (!v.empty()) {
            if (v.size() < 8) throw std::runtime_error("this Serato library is damaged");
            const size_t len = size_t(v[4]) << 24 | size_t(v[5]) << 16 | size_t(v[6]) << 8 | v[7];
            if (len > v.size() - 8) throw std::runtime_error("this Serato library is damaged");
            each({reinterpret_cast<const char*>(v.data()), 4}, v.subspan(8, len));
            v = v.subspan(8 + len);
        }
    };
    const std::string drive = utf8(fs::absolute(library).root_name()) + "/";
    std::vector<std::string> out;
    blocks(all, [&](std::string_view name, View track) {
        if (name != "otrk") return;
        blocks(track, [&](std::string_view field, View v) {
            if (field != "pfil") return;
            std::wstring w;
            for (size_t i = 0; i + 1 < v.size(); i += 2) w.push_back(wchar_t(v[i] << 8 | v[i + 1]));
            out.push_back(drive + utf8(fs::path(w)));
        });
    });
    return out;
}

std::vector<std::string> serato_track_paths(const fs::path& library, const fs::path& scratch) {
    std::string start;
    {
        WinFile f(library, WinFile::Mode::read);
        for (uint8_t b : f.read(0, std::min<uint64_t>(f.size(), 16))) start.push_back(char(b));
    }
    if (start.starts_with("vrsn")) return old_tracks(library);
    if (!start.starts_with("SQLite format 3")) throw std::runtime_error("this is not a Serato library that DJSync knows");
    PrivateCopy copy(library, scratch, "Serato");
    Db d = Db::open_own(copy.file);
    auto has = [&](const char* table, std::initializer_list<const char*> names) {
        const auto c = d.columns(table);
        return std::all_of(names.begin(), names.end(), [&](const char* n) { return std::find(c.begin(), c.end(), n) != c.end(); });
    };
    if (!has("asset", {"location_id", "portable_id", "is_missing"}) || !has("connection", {"location_id", "database_uri"})) throw std::runtime_error("this is not a Serato library that DJSync knows");
    // Paths leave out the drive. Each location has a database of its own, and that one is on the drive.
    // NOT INDEXED: Serato's indexes need a text order that only Serato has.
    std::map<std::string, std::string> drives;
    for (auto& r : d.query("SELECT location_id, database_uri FROM connection NOT INDEXED")) {
        const std::string uri = r[1].value_or("");
        std::string low = uri;
        for (char& c : low) c = c == '\\' ? '/' : c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        if (low.size() > 2 && low[1] == ':' && (low.ends_with("/root.sqlite") || low.substr(2) == "/_serato_/library/location.sqlite")) drives[r[0].value_or("")] = uri.substr(0, 2) + "/";
    }
    std::vector<std::string> out;
    for (auto& r : d.query("SELECT location_id, portable_id FROM asset NOT INDEXED WHERE is_missing=0"))
        if (auto it = drives.find(r[0].value_or("")); it != drives.end() && r[1] && !r[1]->empty()) out.push_back(it->second + *r[1]);
    return out;
}

std::vector<FolderHint> suggest_folders(const std::vector<std::string>& serato, const std::vector<std::string>& rekordbox, size_t most) {
    struct Node { FolderHint hint; bool direct = false, wide = false; std::set<std::string> inside; int all() const { return hint.serato + hint.rekordbox; } };
    // Nobody keeps only music here, so these are never suggested for what is further down in them.
    std::set<std::string> wide;
    for (auto* id : {&FOLDERID_Profile, &FOLDERID_UserProfiles, &FOLDERID_Public, &FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads, &FOLDERID_LocalAppData, &FOLDERID_RoamingAppData})
        if (const fs::path p = known(*id); !p.empty()) wide.insert(path_key(p));
    if (const fs::path p = known(FOLDERID_LocalAppData); !p.empty()) wide.insert(path_key(p.parent_path()));
    std::map<std::string, Node> nodes;
    for (int which : {0, 1}) {
        std::map<std::string, std::set<std::string>> by; // folder, and the names in it: a library can list a file twice
        for (auto& t : which ? rekordbox : serato) if (const size_t cut = t.find_last_of("/\\"); cut != t.npos) by[t.substr(0, cut + 1)].insert(t.substr(cut + 1));
        for (auto& [name, files] : by) {
            fs::path dir;
            std::error_code e;
            try { dir = from_utf8(name).lexically_normal(); } catch (const std::exception&) { continue; }
            if (!dir.is_absolute() || !fs::is_directory(long_path(dir), e)) continue;
            if (!dir.has_filename() && dir != dir.root_path()) dir = dir.parent_path();
            std::string below;
            for (bool first = true;; first = false) {
                const std::string key = path_key(dir);
                Node& n = nodes[key];
                if (n.hint.folder.empty()) { n.hint.folder = dir; n.wide = dir == dir.root_path() || wide.contains(key); }
                (which ? n.hint.rekordbox : n.hint.serato) += int(files.size());
                if (first) n.direct = true; else n.inside.insert(below);
                if (dir == dir.root_path()) break;
                below = key;
                dir = dir.parent_path();
            }
        }
    }
    // From a folder that holds nothing but one other folder, go to that one.
    auto settle = [&](std::string k) { while (!nodes[k].direct && nodes[k].inside.size() == 1) k = *nodes[k].inside.begin(); return k; };
    auto usable = [&](const std::string& k) { return !nodes[k].wide || nodes[k].direct; };
    auto by_size = [&](std::vector<std::string>& v) { std::stable_sort(v.begin(), v.end(), [&](auto& a, auto& b) { return nodes[a].all() > nodes[b].all(); }); };
    std::vector<std::string> tops, more, out;
    for (auto& [k, n] : nodes) {
        const std::string up = path_key(n.hint.folder.parent_path());
        if (!n.wide && (up == k || nodes[up].wide)) tops.push_back(settle(k));
        else if (n.wide && n.direct) tops.push_back(k);
    }
    by_size(tops);
    for (auto& t : tops) if (!nodes[t].wide) for (auto& k : nodes[t].inside) if (usable(k)) more.push_back(settle(k));
    by_size(more);
    for (auto* v : {&tops, &more}) for (auto& k : *v) if (out.size() < most && std::find(out.begin(), out.end(), k) == out.end()) out.push_back(k);
    std::vector<FolderHint> hints;
    for (auto& k : out) hints.push_back(nodes[k].hint);
    return hints;
}

} // namespace djsync
