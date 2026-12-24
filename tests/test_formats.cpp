#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "core/mpeg.hpp"
#include "core/rekordbox.hpp"
#include "core/serato.hpp"
#include "doctest.h"

using namespace djsync;

static View bytes(const char* s) { return {reinterpret_cast<const uint8_t*>(s), strlen(s)}; }

TEST_CASE("serato32 matches the documented colors and round trips") {
    CHECK(serato::serato32_decode(Bytes{0x06, 0x30, 0x00, 0x00}) == 0xCC0000);
    CHECK(serato::serato32_decode(Bytes{0x07, 0x7F, 0x7F, 0x7F}) == 0xFFFFFF);
    for (uint32_t v = 0; v < 0x1000000; v += 9973) CHECK(serato::serato32_decode(serato::serato32_encode(v)) == v);
}

TEST_CASE("base64 accepts the invalid length Serato writes") {
    CHECK(serato::base64_encode(bytes("ab")) == "YWI");
    CHECK(serato::base64_decode("YW\nI") == Bytes{'a', 'b'});
    CHECK(serato::base64_decode("YWJjA") == Bytes{'a', 'b', 'c', 0});
    CHECK_THROWS_AS(serato::base64_decode("a*b"), FormatError);
}

TEST_CASE("Markers2 keeps unknown entries and round trips") {
    serato::Markers2 m;
    m.entries.push_back({"CUE", Bytes{0, 6, 0, 0, 0x10, 0, 0, 0xCC, 0, 0, 0, 0, 'h', 'i', 0}});
    m.entries.push_back({"FUTURE", Bytes(400, 7)});
    m.tail = {0};
    Bytes tag = serato::encode_markers2(m);
    auto back = serato::parse_markers2(tag);
    REQUIRE(back.entries.size() == 2);
    CHECK(back.entries[1].data == Bytes(400, 7));
    CHECK(back.cues()[0].index == 6);
    CHECK(back.cues()[0].ms == 4096);
    CHECK(back.cues()[0].name == "hi");
    CHECK(serato::encode_markers2(back) == tag);
}

TEST_CASE("truncated tags are errors, not empty cue lists") {
    CHECK_THROWS_AS(serato::parse_markers2(Bytes{1}), FormatError);
    CHECK_THROWS_AS(serato::parse_markers1(Bytes{2, 5, 0, 0, 0, 14, 0}), FormatError);
}

TEST_CASE("CUELOOP is a cue with a loop end, and positions are signed") {
    serato::Markers2 m;
    m.entries.push_back({"CUELOOP", Bytes{0, 2, 0, 0, 0, 10, 0, 0, 0, 90, 0, 0, 0xCC, 0xCC, 'x', 0}});
    m.entries.push_back({"CUE", Bytes{0, 0, 0xFF, 0xFF, 0xFF, 0xF1, 0, 0xCC, 0, 0, 0, 0, 0}});
    auto c = m.cues();
    REQUIRE(c.size() == 2);
    CHECK(c[0].loop_end == 90);
    CHECK(c[0].rgb == 0x00CCCC);
    CHECK(c[0].name == "x");
    CHECK(c[1].ms == -15);
}

TEST_CASE("M4A Markers_ uses 19-byte entries") {
    Bytes tag{2, 5, 0, 0, 0, 2};
    put(tag, View(Bytes{0xFF, 0xFF, 0xFF, 0xF1, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0xCC, 0, 0, 1, 0}));
    put(tag, View(Bytes{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0, 0, 0}));
    put(tag, View(Bytes{0, 0xFF, 0xFF, 0xFF}));
    auto m = serato::parse_markers1_mp4(tag);
    REQUIRE(m.markers.size() == 2);
    CHECK(m.markers[0].start == -15);
    CHECK(m.markers[0].rgb == 0xCC0000);
    CHECK(!m.markers[1].start);
}

TEST_CASE("crc16 check value") { CHECK(crc16(bytes("123456789")) == 0xBB3D); }

TEST_CASE("rekordbox pad numbers skip Kind 4") {
    auto slot = [](int kind) { RbCue c; c.kind = kind; return c.slot(); };
    CHECK_FALSE(slot(0));
    CHECK(slot(1) == 0);
    CHECK(slot(3) == 2);
    CHECK_FALSE(slot(4));
    CHECK(slot(5) == 3);
}
