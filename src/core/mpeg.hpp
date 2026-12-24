#pragma once
#include "core/bytes.hpp"
#include <filesystem>

namespace djsync {

enum class TimingCase { NoInfoTag, NoLameTag, BadLameCrc, GoodLameCrc };

struct MpegInfo {
    int version = 0;            // 10, 20 or 25
    int sample_rate = 0;
    int samples_per_frame = 0;
    int bitrate = 0;            // kbit/s of the first frame
    std::string info_tag;       // "Xing", "Info" or empty
    std::string encoder;        // the 9 characters after the Xing fields
    uint16_t crc_stored = 0, crc_calc = 0;
    int enc_delay = -1;         // samples, from the LAME tag
    uint32_t frames = 0;        // from the Xing or Info frame, 0 if unknown
    uint64_t first_frame = 0;
    TimingCase timing = TimingCase::NoInfoTag;
    bool vbr_header() const { return info_tag == "Xing"; }
};

const char* to_string(TimingCase c);
uint16_t crc16(View data);
MpegInfo read_mpeg_info(const std::filesystem::path& file, uint64_t audio_offset);

} // namespace djsync
