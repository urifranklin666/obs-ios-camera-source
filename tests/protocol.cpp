#include "Protocol.hpp"

#include <cstdio>
#include <limits>

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "Check failed at line %d: %s\n", __LINE__, #condition); \
    return 1; \
} } while (0)

static void word(std::vector<char> &data, uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
        data.push_back(static_cast<char>((value >> shift) & 255));
}

static std::vector<char> header(uint32_t bytes, uint32_t type = 101)
{
    std::vector<char> data;
    word(data, 1); word(data, type); word(data, 0xfedcba98); word(data, bytes);
    return data;
}

int main()
{
    portal::SimpleDataPacketProtocol parser;
    auto frame = header(3);
    frame.insert(frame.end(), {'a', 'b', 'c'});
    // Every possible split of the header and payload must preserve framing.
    for (size_t split = 0; split <= frame.size(); ++split) {
        parser.reset();
        auto first = parser.processData({frame.begin(), frame.begin() + split});
        auto last = parser.processData({frame.begin() + split, frame.end()});
        CHECK(first.size() + last.size() == 1);
        const auto &packet = first.empty() ? last.front() : first.front();
        CHECK(packet.version == 1 && packet.type == 101 && packet.tag == 0xfedcba98);
        CHECK(packet.data == std::vector<char>({'a', 'b', 'c'}));
    }
    parser.reset();
    for (size_t i = 0; i < frame.size(); ++i) {
        const auto result = parser.processData({frame[i]});
        CHECK(result.size() == (i + 1 == frame.size() ? 1 : 0));
    }
    // Coalesced packets, zero-length control frames, and future type values.
    auto control = header(0, 999);
    auto combined = frame;
    combined.insert(combined.end(), control.begin(), control.end());
    combined.insert(combined.end(), frame.begin(), frame.end());
    auto packets = parser.processData(combined);
    CHECK(packets.size() == 3);
    CHECK(packets[1].type == 999 && packets[1].data.empty());
    CHECK(parser.processData({}).empty());

    // An invalid length is rejected from the header alone and stays failed
    // until the next connection resets the parser.
    for (uint32_t size : {uint32_t(parser.MAX_PAYLOAD_SIZE + 1), UINT32_MAX}) {
        parser.reset();
        bool rejected = false;
        try { parser.processData(header(size)); }
        catch (const std::runtime_error &) { rejected = true; }
        CHECK(rejected);
        rejected = false;
        try { parser.processData(frame); }
        catch (const std::runtime_error &) { rejected = true; }
        CHECK(rejected);
    }
    parser.reset();
    CHECK(parser.processData(frame).size() == 1);
    // Reset discards the partial frame left by an unplugged device.
    parser.reset();
    CHECK(parser.processData({frame.begin(), frame.begin() + 7}).empty());
    parser.reset();
    CHECK(parser.processData(frame).size() == 1);
    // The exact limit is valid, including fragmented payload delivery.
    parser.reset();
    CHECK(parser.processData(header(parser.MAX_PAYLOAD_SIZE)).empty());
    std::vector<char> payload(parser.MAX_PAYLOAD_SIZE, 'x');
    packets = parser.processData(payload);
    CHECK(packets.size() == 1 && packets.front().data == payload);
    return 0;
}
