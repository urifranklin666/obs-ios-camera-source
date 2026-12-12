#include "Queue.hpp"
#include "AudioClock.hpp"
#include "VideoRecovery.hpp"

#include <cstdio>
#include <algorithm>

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "Check failed at line %d: %s\n", __LINE__, #condition); \
    return 1; \
} } while (0)

int main()
{
    PacketQueue queue(2, 8);
    CHECK(queue.add({'a', 'b', 'c'}, 101, 1, 100));
    CHECK(queue.add({'d', 'e', 'f'}, 101, 2, 200));
    CHECK(queue.snapshot().bytes == 6 && queue.snapshot().oldest_ns == 100);
    CHECK(queue.add({'g', 'h', 'i'}, 101, 3, 300));
    CHECK(queue.droppedPackets() == 2);
    auto packet = queue.remove();
    CHECK(packet->getTag() == 3 && packet->arrival_ns == 300);
    CHECK(packet->generation == queue.generation() && packet->generation != 0);
    CHECK(queue.snapshot().bytes == 0);
    const auto generation = packet->generation;
    queue.clear();
    CHECK(generation != queue.generation());
    CHECK(!queue.add(std::vector<char>(9), 101, 0, 400));
    CHECK(queue.droppedPackets() == 3);
    CHECK(queue.snapshot().count == 0);
    queue.stop();
    CHECK(!queue.add({'x'}, 101, 0, 500));
    CHECK(!queue.remove());
    // Byte capacity must apply even when the item limit has not been reached.
    PacketQueue byteQueue(100, 4);
    byteQueue.add({'a', 'b', 'c'}, 101, 1, 100);
    byteQueue.add({'d', 'e'}, 101, 2, 200);
    CHECK(byteQueue.snapshot().bytes == 2 && byteQueue.droppedPackets() == 1);

    AudioClock clock;
    constexpr uint64_t start = 1000000000ULL;
    CHECK(clock.timestamp(start, 480, 48000) == start);
    CHECK(clock.timestamp(start + 3000000, 480, 48000) == start + 10000000);
    CHECK(clock.timestamp(start + 100000000, 480, 48000) == start + 20000000);
    // Many frames decoded from one packet still have distinct sample times.
    CHECK(clock.timestamp(start + 100000000, 480, 48000) == start + 30000000);
    clock.reset();
    for (uint64_t i = 0; i < 10000; ++i)
        CHECK(clock.timestamp(start, 1024, 44100) == start + i * 1024 * 1000000000ULL / 44100);
    clock.reset();
    CHECK(clock.timestamp(start, 480, 48000) == start);
    CHECK(clock.timestamp(start + 2000000000ULL, 480, 48000) == start + 2000000000ULL);
    CHECK(clock.timestamp(start + 3000000000ULL, 441, 44100) == start + 3000000000ULL);

    clock.reset();
    for (int i = 0; i < 5; ++i)
        clock.timestamp(start, UINT32_MAX, 48000);
    CHECK(clock.timestamp(start, 480, 48000) == start + 447392426562500ULL);

    video::Recovery recovery;
    std::vector<char> sps{0, 0, 0, 1, 0x67, 0x64};
    std::vector<char> pps{0, 0, 1, 0x68, 1};
    std::vector<char> dependent{0, 0, 1, 0x41, 1};
    std::vector<char> key{0, 0, 0, 1, 0x65, 1};
    CHECK(!recovery.prepare(dependent, false).decode);
    CHECK(recovery.prepare(sps, false).decode);
    CHECK(recovery.prepare(pps, false).decode);
    auto restored = key;
    CHECK(recovery.prepare(restored, false).keyframe);
    int count = 0;
    video::visitNals(restored, [&](const uint8_t *, size_t) { ++count; });
    CHECK(count == 3); // Cached SPS, PPS, then IDR.
    CHECK(recovery.prepare(dependent, false).decode);
    // A parameter update during an established stream accompanies the next
    // keyframe, even when no queue discontinuity occurred.
    std::vector<char> newSps{0,0,0,1,0x67,0x42};
    CHECK(!recovery.prepare(newSps, false).hasPicture);
    auto updatedKey = key;
    CHECK(recovery.prepare(updatedKey, false).hasPicture);
    CHECK(updatedKey.size() > newSps.size());
    CHECK(std::equal(newSps.begin(), newSps.end(), updatedKey.begin()));
    CHECK(!recovery.prepare(dependent, true).decode);
    restored = key;
    CHECK(recovery.prepare(restored, false).decode);
    recovery.reset();
    restored = key;
    recovery.prepare(restored, false);
    CHECK(restored == key); // Old device's parameter sets were discarded.

    // Codec switching clears H.264 state and restores HEVC VPS/SPS/PPS.
    std::vector<char> hevcParameters{0,0,1,0x40,1,0x0c, 0,0,0,1,0x42,1,1, 0,0,1,0x44,1,1};
    const auto switched = recovery.prepare(hevcParameters, false);
    CHECK(switched.codec == video::Codec::HEVC && switched.reset);
    std::vector<char> hevcP{0,0,1,2,1,1};
    CHECK(!recovery.prepare(hevcP, false).decode);
    std::vector<char> hevcKey{0,0,1,0x26,1,1};
    const auto hevc = recovery.prepare(hevcKey, false);
    CHECK(hevc.codec == video::Codec::HEVC && hevc.keyframe && hevc.decode);
    count = 0;
    video::visitNals(hevcKey, [&](const uint8_t *, size_t) { ++count; });
    CHECK(count == 4);
    CHECK(recovery.prepare(hevcP, false).decode);
    // CRA recovery must suppress leading RASL pictures referencing lost data.
    recovery.requireKeyframe();
    std::vector<char> cra{0,0,1,0x2a,1,1};
    CHECK(recovery.prepare(cra, false).decode);
    std::vector<char> rasl{0,0,1,0x10,1,1};
    CHECK(!recovery.prepare(rasl, false).decode);
    CHECK(recovery.prepare(hevcP, false).decode);
    // Truncated and empty Annex B inputs never read past the packet.
    for (auto input : {std::vector<char>{}, std::vector<char>{0,0,1},
                       std::vector<char>{0,0,0,1}, std::vector<char>{0,0,1,0x40}})
        recovery.prepare(input, false);
    return 0;
}
