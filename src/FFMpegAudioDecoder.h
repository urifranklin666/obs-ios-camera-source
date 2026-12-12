/*
 obs-ios-camera-source
 Copyright (C) 2018 Will Townsend <will@townsend.io>
 
 This program is free software; you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation; either version 2 of the License, or
 (at your option) any later version.
 
 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.
 
 You should have received a copy of the GNU General Public License along
 with this program. If not, see <https://www.gnu.org/licenses/>
 */

#pragma once

#include <chrono>
#include "VideoDecoder.h"
#include "ffmpeg-decode.h"
#include "Queue.hpp"
#include "AudioClock.hpp"
#include "DecoderStatus.hpp"
#include "Thread.hpp"

class AudioDecoder
{
    struct ffmpeg_decode decode;
    
public:
    inline AudioDecoder() { memset(&decode, 0, sizeof(decode)); }
    inline ~AudioDecoder() { ffmpeg_decode_free(&decode); }
    
    inline operator ffmpeg_decode *() { return &decode; }
    inline ffmpeg_decode *operator->() { return &decode; }
};

class FFMpegAudioDecoderCallback {
public:
    virtual ~FFMpegAudioDecoderCallback() {}
};

class FFMpegAudioDecoder: public VideoDecoder, private Thread
{
public:
    FFMpegAudioDecoder();
    ~FFMpegAudioDecoder();
    
    void Init() override;
    DecoderStatus status();
    
    void Input(std::vector<char> packet, int type, int tag) override;
    
    void Flush() override;
    void Drain() override;
    void Shutdown() override;
    
    obs_source_t *source;
    
private:
    
    void *run() override;
    
    void processPacketItem(PacketItem *packetItem);
    
    PacketQueue mQueue{512, 4 * 1024 * 1024};
    AudioClock clock;
    uint64_t generation = 0;
    uint64_t decodedFrames = 0;
    
    obs_source_audio audio_frame;
    
    AudioDecoder audio_decoder;

    std::mutex mMutex;
    
};
