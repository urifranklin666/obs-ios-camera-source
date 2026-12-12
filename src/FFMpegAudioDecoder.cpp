/*
 obs-ios-camera-source
 Copyright (C) 2018    Will Townsend <will@townsend.io>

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

#include "FFMpegAudioDecoder.h"
#include <util/platform.h>
#include <fstream>

FFMpegAudioDecoder::FFMpegAudioDecoder()
{
    memset(&audio_frame, 0, sizeof(audio_frame));
}

FFMpegAudioDecoder::~FFMpegAudioDecoder()
{
    this->Shutdown();
    // Free the video decoder.
    ffmpeg_decode_free(audio_decoder);
}

void FFMpegAudioDecoder::Init()
{
    // Start the thread.
    this->start();
}

void FFMpegAudioDecoder::Flush()
{
    std::lock_guard<std::mutex> lock(mMutex);
    mQueue.clear();
    generation = mQueue.generation();
    clock.reset();
    ffmpeg_decode_flush(audio_decoder);
}

void FFMpegAudioDecoder::Drain()
{
    // Drain the queue
}

void FFMpegAudioDecoder::Shutdown()
{
    mQueue.stop();
    this->join();
}

void FFMpegAudioDecoder::Input(std::vector<char> packet, int type, int tag)
{
    // Create a new packet item and enqueue it.
    if (type == 102 && !packet.empty())
        mQueue.add(std::move(packet), type, tag, os_gettime_ns());
}

void FFMpegAudioDecoder::processPacketItem(PacketItem *packetItem)
{
    std::lock_guard<std::mutex> lock(mMutex);
    if (packetItem->generation != mQueue.generation()) {
        mQueue.recordDrop();
        return;
    }
    const auto now = os_gettime_ns();
    if (now > packetItem->arrival_ns && now - packetItem->arrival_ns > 500000000ULL) {
        clock.reset();
        ffmpeg_decode_flush(audio_decoder);
        mQueue.recordDrop();
        return;
    }
    if (generation != packetItem->generation) {
        generation = packetItem->generation;
        clock.reset();
        ffmpeg_decode_flush(audio_decoder);
    }

    if (!ffmpeg_decode_valid(audio_decoder))
    {
        if (ffmpeg_decode_init(audio_decoder, AV_CODEC_ID_AAC) < 0)
        {
            blog(LOG_WARNING, "Could not initialize audio decoder");
            return;
        }
    }

    const auto &packet = packetItem->getPacket();
    unsigned char *data = (unsigned char *)packet.data();

    if (packetItem->getType() == 102) {

        bool first = true;
        bool got_output = false;
        do {
            bool success = ffmpeg_decode_audio(
                audio_decoder, first ? data : nullptr,
                first ? packet.size() : 0, &audio_frame, &got_output);
            first = false;
            if (!success) {
                blog(LOG_WARNING, "Error decoding audio packet");
                clock.reset();
                ffmpeg_decode_flush(audio_decoder);
                mQueue.recordDrop();
                return;
            }
            if (got_output && source != NULL) {
                audio_frame.timestamp = clock.timestamp(packetItem->arrival_ns,
                    audio_frame.frames, audio_frame.samples_per_sec);
                obs_source_output_audio(source, &audio_frame);
                ++decodedFrames;
            }
        } while (got_output);
    }
}

void *FFMpegAudioDecoder::run() {

    while (shouldStop() == false) {

        auto item = mQueue.remove();

        if (item != NULL) {
            this->processPacketItem(item.get());
        }

    }
    return NULL;
}

DecoderStatus FFMpegAudioDecoder::status()
{
    std::lock_guard<std::mutex> lock(mMutex);
    const auto queue = mQueue.snapshot();
    return {"software", "aac", decodedFrames, mQueue.droppedPackets(),
            queue.count, queue.bytes, queue.oldest_ns, false};
}
