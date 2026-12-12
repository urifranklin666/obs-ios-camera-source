#pragma once

#include <cstdint>

// Anchor to packet receipt on the OBS monotonic clock, then advance by exact
// sample counts. Decode scheduling and multi-frame packets do not add jitter.
class AudioClock
{
    uint64_t anchor = 0;
    uint64_t samples = 0;
    uint32_t rate = 0;
public:
    void reset() { rate = 0; samples = 0; }
    uint64_t timestamp(uint64_t arrival, uint32_t frames, uint32_t sampleRate) {
        if (!sampleRate) return arrival;
        // Divide before multiplying so multi-day sessions do not overflow.
        uint64_t next = rate ? anchor + (samples / rate) * 1000000000ULL
            + (samples % rate) * 1000000000ULL / rate : arrival;
        // Re-anchor after a stall or sample-rate change. Ordinary arrival
        // jitter is ignored; a queue discontinuity explicitly calls reset().
        if (rate != sampleRate || (arrival > next && arrival - next > 500000000ULL)) {
            anchor = arrival;
            samples = 0;
            rate = sampleRate;
            next = arrival;
        }
        samples += frames;
        return next;
    }
};
