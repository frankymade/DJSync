#pragma once
#include <cstdint>
#include <string>

// Numbers, times and sentences for the screen.
namespace app {

std::string clock(float seconds, bool tenths);
std::string number(int n);
std::string megabytes(uint64_t bytes);               // "5.1"
std::string plural(int n, const char* one, const char* many);
struct Work {                                        // what a sync writes
    int cues = 0, comments = 0;
    int all() const { return cues + comments; }
};
std::string named(Work w);                           // "3 cues", "2 comments", or "5 changes" for both
std::string sentence(std::string s);                 // a capital first, a full stop last
std::string explain(const std::string& cause);         // why a track was left out, and what to do about it
struct When { std::string day, time; };              // "Today" and "14:02", in the user's own clock style
When when(const std::string& utc);                   // "2026-12-24 04:03:07.545 +00:00"
std::string moment(const std::string& utc);          // "today at 14:02"
std::string joined(const std::string& a, const std::string& b); // with a dot between, if both are there

} // namespace app
