#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <utility>

namespace video {
enum class Codec { H264, HEVC };

// The mobile stream uses Annex B. Visit complete NAL units with either start
// code length; bytes before the first start code are never treated as a header.
template<typename Visitor>
void visitNals(const std::vector<char> &data, Visitor visit)
{
    size_t begin = data.size();
    for (size_t i = 0; i + 2 < data.size();) {
        size_t prefix = 0;
        if (data[i] == 0 && data[i + 1] == 0) {
            if (data[i + 2] == 1)
                prefix = 3;
            else if (i + 3 < data.size() && data[i + 2] == 0 && data[i + 3] == 1)
                prefix = 4;
        }
        if (!prefix) { ++i; continue; }
        if (begin < i)
            visit(reinterpret_cast<const uint8_t *>(data.data() + begin), i - begin);
        begin = i + prefix;
        i = begin;
    }
    if (begin < data.size())
        visit(reinterpret_cast<const uint8_t *>(data.data() + begin), data.size() - begin);
}

class Recovery
{
    Codec codec = Codec::H264;
    std::array<std::vector<char>, 3> parameters;
    bool waiting = true;
    bool skipLeading = false;

public:
    struct Result {
        Codec codec;
        bool decode;
        bool reset;
        bool keyframe;
        bool hasPicture;
    };

    void requireKeyframe() { waiting = true; skipLeading = false; }
    bool waitingForKeyframe() const { return waiting; }
    void reset() { parameters = {}; requireKeyframe(); }

    Result prepare(std::vector<char> &data, bool discontinuity) {
        bool hevcParameters = false;
        bool h264Sps = false;
        visitNals(data, [&](const uint8_t *nal, size_t size) {
            if (nal[0] & 0x80) return;
            const int h264 = nal[0] & 31;
            const int hevc = (nal[0] >> 1) & 63;
            if (size >= 2 && !(nal[0] & 1) && !(nal[1] & 0xf8) &&
                (nal[1] & 7) && hevc >= 32 && hevc <= 34)
                hevcParameters = true;
            else if (h264 == 7)
                h264Sps = true;
        });
        // HEVC IDR_W_RADL (0x28) overlaps H.264 PPS type 8. Only an SPS
        // switches back to H.264; HEVC configuration wins across the packet.
        const Codec detected = hevcParameters ? Codec::HEVC : h264Sps ? Codec::H264 : codec;
        const bool changed = detected != codec;
        if (changed) { codec = detected; reset(); }
        if (discontinuity) requireKeyframe();
        bool picture = false, key = false, cra = false, rasl = false;
        visitNals(data, [&](const uint8_t *nal, size_t size) {
            if (nal[0] & 0x80) return;
            if (codec == Codec::HEVC && (size < 2 || !(nal[1] & 7))) return;
            const int type = codec == Codec::H264 ? (nal[0] & 31) : ((nal[0] >> 1) & 63);
            int parameter = -1;
            if (codec == Codec::H264) {
                picture |= type >= 1 && type <= 5;
                key |= type == 5;
                if (type == 7 || type == 8) parameter = type - 7;
            } else {
                picture |= type <= 31;
                key |= type >= 16 && type <= 21;
                cra |= type == 21;
                rasl |= type == 8 || type == 9;
                if (type >= 32 && type <= 34) parameter = type - 32;
            }
            // Parameter sets are small; do not retain arbitrary large NALs.
            if (parameter >= 0 && size <= 64 * 1024) {
                parameters[parameter] = {0, 0, 0, 1};
                parameters[parameter].insert(parameters[parameter].end(), nal, nal + size);
            }
        });
        Result result{codec, true, discontinuity || changed, key, picture};
        if (picture && skipLeading && rasl) {
            result.decode = false;
            return result;
        }
        if (picture && skipLeading && !rasl) skipLeading = false;
        if (picture && waiting && !key) {
            result.decode = false;
            return result;
        }
        // Header-only packets are cached rather than submitted to hardware.
        // Include the latest parameter sets with each independent picture,
        // including changes to resolution while a stream is already running.
        if (picture && key) {
            std::vector<char> restored;
            for (const auto &parameter : parameters)
                restored.insert(restored.end(), parameter.begin(), parameter.end());
            restored.insert(restored.end(), data.begin(), data.end());
            data = std::move(restored);
            if (waiting) skipLeading = cra;
            waiting = false;
        }
        return result;
    }
};
} // namespace video
