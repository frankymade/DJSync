#include "core/mpeg.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>

namespace djsync {

const char* to_string(TimingCase c) {
    switch (c) {
    case TimingCase::NoInfoTag: return "A no Xing/Info";
    case TimingCase::NoLameTag: return "B no LAME tag or Lavc";
    case TimingCase::BadLameCrc: return "C LAME, bad CRC";
    default: return "D LAME, good CRC";
    }
}

// CRC-16 with the reflected 0x8005 polynomial and a zero start value, as LAME uses.
uint16_t crc16(View d) {
    uint16_t c = 0;
    for (uint8_t b : d) {
        c ^= b;
        for (int i = 0; i < 8; i++) c = uint16_t(c & 1 ? c >> 1 ^ 0xA001 : c >> 1);
    }
    return c;
}

static bool header(View h, MpegInfo& m, int& frame_len) {
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return false;
    int v = h[1] >> 3 & 3, layer = h[1] >> 1 & 3, br = h[2] >> 4, sr = h[2] >> 2 & 3;
    if (v == 1 || layer != 1 || br == 0 || br == 15 || sr == 3) return false;
    static const int rates[] = {44100, 48000, 32000};
    static const int b1[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
    static const int b2[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    m.version = v == 3 ? 10 : v == 2 ? 20 : 25;
    m.sample_rate = rates[sr] / (v == 3 ? 1 : v == 2 ? 2 : 4);
    m.samples_per_frame = v == 3 ? 1152 : 576;
    m.bitrate = v == 3 ? b1[br] : b2[br];
    frame_len = m.samples_per_frame / 8 * m.bitrate * 1000 / m.sample_rate + (h[2] >> 1 & 1);
    return true;
}

MpegInfo read_mpeg_info(const std::filesystem::path& p, uint64_t at) {
    std::ifstream f(p, std::ios::binary);
    if (!f) throw std::runtime_error("cannot open file");
    f.seekg(std::streamoff(at));
    Bytes b(256 * 1024);
    f.read(reinterpret_cast<char*>(b.data()), std::streamsize(b.size()));
    b.resize(size_t(f.gcount()));
    for (size_t i = 0; i + 4 < b.size(); i++) {
        MpegInfo m, n;
        int len = 0, len2 = 0;
        if (!header(View(b).subspan(i, 4), m, len)) continue;
        if (i + len + 4 > b.size() || !header(View(b).subspan(i + len, 4), n, len2) || n.sample_rate != m.sample_rate) continue;
        m.first_frame = at + i;
        bool mono = (b[i + 3] >> 6) == 3;
        size_t x = i + 4 + (m.version == 10 ? (mono ? 17 : 32) : (mono ? 9 : 17));
        View all(b);
        if (x + 156 > b.size()) return m;
        std::string id(b.begin() + x, b.begin() + x + 4);
        if (id != "Xing" && id != "Info") return m;
        m.info_tag = id;
        uint32_t flags = Reader(all.subspan(x + 4, 4)).be32();
        if (flags & 1) m.frames = Reader(all.subspan(x + 8, 4)).be32();
        size_t l = x + 8 + ((flags & 1) ? 4 : 0) + ((flags & 2) ? 4 : 0) + ((flags & 4) ? 100 : 0) + ((flags & 8) ? 4 : 0);
        m.encoder.assign(b.begin() + l, b.begin() + l + 9);
        m.enc_delay = b[l + 21] << 4 | b[l + 22] >> 4;
        m.crc_stored = uint16_t(b[l + 34] << 8 | b[l + 35]);
        m.crc_calc = crc16(all.subspan(i, l + 34 - i));
        std::string low = m.encoder;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        if (low.rfind("lame", 0) != 0) m.timing = TimingCase::NoLameTag;
        else m.timing = m.crc_stored == m.crc_calc ? TimingCase::GoodLameCrc : TimingCase::BadLameCrc;
        return m;
    }
    throw FormatError("no MPEG audio frame found");
}

} // namespace djsync
