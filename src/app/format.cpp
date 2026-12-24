#include "app/format.hpp"
#include <Windows.h>
#include <cctype>
#include <cstdio>

namespace app {

std::string number(int n) {
    std::string s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > (n < 0 ? 1 : 0); i -= 3) s.insert(size_t(i), ",");
    return s;
}
std::string megabytes(uint64_t bytes) { char b[32]; snprintf(b, sizeof b, "%.1f", double(bytes) / (1 << 20)); return b; }
std::string clock(float t, bool tenths) {
    char b[32];
    const int n = int(t * 10 + 0.5f), s = int(t + 0.5f);
    if (tenths) snprintf(b, sizeof b, "%d:%02d.%d", n / 600, n / 10 % 60, n % 10);
    else snprintf(b, sizeof b, "%d:%02d", s / 60, s % 60);
    return b;
}
std::string plural(int n, const char* one, const char* many) { return number(n) + " " + (n == 1 ? one : many); }
std::string named(Work w) { return w.cues && w.comments ? plural(w.all(), "change", "changes") : w.comments ? plural(w.comments, "comment", "comments") : plural(w.cues, "cue", "cues"); }
std::string sentence(std::string s) {
    if (s.empty()) return s;
    if (s.rfind("rekordbox", 0) != 0) s[0] = char(std::toupper(static_cast<unsigned char>(s[0]))); // a name that is written small
    if (s.back() != '.' && s.back() != '?' && s.back() != '!') s += '.';
    return s;
}
// The core names the exact cause, for a bug report. Here it becomes what happened and what to do next, short enough for two lines.
std::string explain(const std::string& cause) {
    static const struct { const char* says; std::initializer_list<const char*> causes; } known[] = {
        // These name the file, so they go before words that could be part of its name.
        {"Another program is using this file. Close it, then try again.", {"another program is using"}},
        {"The file or its drive is missing. Connect the drive, then try again.", {"file or drive is missing"}},
        {"This file is read-only. Allow changes to it in Windows, then try again.", {"file or folder is read-only"}},
        {"The disk is full. Free some space, then try again.", {"disk is full"}},
        {"Windows could not open this file. Try again.", {"cannot open", "cannot replace"}},
        {"Serato and rekordbox time this M4A differently. Set its cues by hand.", {"time this kind of M4A"}},
        {"A pad holds a loop, which DJSync cannot change. Use another pad, then try again.", {"holds a loop"}},
        {"This track is in rekordbox twice. Remove one of them, then try again.", {"collection twice"}},
        {"Its Serato tags are gone. If you replaced the file, choose Start fresh.", {"tags are gone"}},
        {"A cue lies outside the track. Move it, then try again.", {"cannot start before", "after the end of the track", "too far into the track"}},
        {"The new cues did not save correctly, so the old ones were kept. Try again.", {"read back correctly", "other than the cues", "could not be rebuilt"}},
        {"Another program changed this file at the same moment. Try again.", {"changed while it was"}},
        {"Serato\xE2\x80\x99s cues in this file cannot be read. Save a cue in Serato, then try again.", {"base64", "Markers", "two Serato cue tags", "older Serato cue tag", "share one slot", "same Serato tag twice", "stored in an unusual way"}},
        {"DJSync does not know how rekordbox stored these cues. Set them by hand.", {"two cue lists", "share one pad", "unexpected values", "unknown rekordbox cue color", "invalid character"}},
        {"DJSync cannot change this kind of file safely. Set its cues by hand.", {"ID3v2.", "not supported", "read-only for now", "unusual", "too large", "two comment blocks", "two ID3 tags", "unknown data after", "no single audio chunk", "have not been tested", "around the cue", "place in the FLAC", "no tag area"}},
        {"This track was removed from rekordbox. Import it again, then try again.", {"no longer in the rekordbox"}},
        {"This file looks damaged. Replace it with a good copy, then try again.", {"too early", "damaged", "bad atom", "too small", "no audio", "audio frame", "no ID3 header", "ends in the middle", "wrong size", "unreadable frame", "does not match", "size is wrong", "start where expected", "read failed"}},
    };
    for (auto& k : known) for (auto* c : k.causes) if (cause.find(c) != std::string::npos) return k.says;
    if (cause.find("wrong extension") != std::string::npos) return sentence(cause) + " Fix its name, then try again.";
    return sentence(cause);
}
std::string joined(const std::string& a, const std::string& b) { return a.empty() ? b : b.empty() ? a : a + "   \xC2\xB7   " + b; }

When when(const std::string& utc) {
    SYSTEMTIME u{}, t{}, now{};
    int y, mo, d, h, mi, s;
    if (sscanf_s(utc.c_str(), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) != 6) return {};
    u.wYear = WORD(y); u.wMonth = WORD(mo); u.wDay = WORD(d); u.wHour = WORD(h); u.wMinute = WORD(mi); u.wSecond = WORD(s);
    if (!SystemTimeToTzSpecificLocalTime(nullptr, &u, &t)) return {};
    GetLocalTime(&now);
    auto day = [](SYSTEMTIME x) { x.wHour = x.wMinute = x.wSecond = x.wMilliseconds = 0; FILETIME f; SystemTimeToFileTime(&x, &f); return (int64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 864000000000; };
    const int64_t ago = day(now) - day(t);
    static const char* months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    When w;
    if (ago == 0) w.day = "Today";
    else if (ago == 1) w.day = "Yesterday";
    else w.day = std::to_string(t.wDay) + " " + months[t.wMonth - 1] + (t.wYear == now.wYear ? "" : " " + std::to_string(t.wYear));
    wchar_t b[32];
    char o[96];
    if (GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &t, nullptr, b, 32) && WideCharToMultiByte(CP_UTF8, 0, b, -1, o, sizeof o, nullptr, nullptr)) w.time = o;
    return w;
}
std::string moment(const std::string& utc) {
    When w = when(utc);
    if (w.day.empty()) return {};
    if (w.day == "Today") w.day = "today"; else if (w.day == "Yesterday") w.day = "yesterday"; else w.day = "on " + w.day;
    return w.day + " at " + w.time;
}

} // namespace app
