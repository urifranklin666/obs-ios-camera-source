#pragma once

#include <cstdint>
#include <string>

struct DecoderStatus {
    std::string backend;
    std::string codec;
    uint64_t decoded = 0;
    uint64_t dropped = 0;
    size_t queued = 0;
    size_t bytes = 0;
    uint64_t oldest_ns = 0;
    bool waitingForKeyframe = false;
};
