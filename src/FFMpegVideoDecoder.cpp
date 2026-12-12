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

#include "FFMpegVideoDecoder.h"
#include <util/platform.h>

FFMpegVideoDecoder::FFMpegVideoDecoder()
{
    memset(&video_frame, 0, sizeof(video_frame));
}

FFMpegVideoDecoder::~FFMpegVideoDecoder() { Shutdown(); }
void FFMpegVideoDecoder::Init() { start(); }
void FFMpegVideoDecoder::Drain() {}
void FFMpegVideoDecoder::Shutdown() { mQueue.stop(); join(); }

void FFMpegVideoDecoder::Flush()
{
    std::lock_guard<std::mutex> lock(mMutex);
    mQueue.clear();
    generation = mQueue.generation();
    recovery.reset();
    ffmpeg_decode_flush(video_decoder);
}

void FFMpegVideoDecoder::configureHardware(const std::string &backend)
{
    std::lock_guard<std::mutex> lock(mMutex);
    if (hardwareBackend == backend) return;
    hardwareBackend = backend;
    hardwareFailed = false;
    mQueue.clear();
    generation = mQueue.generation();
    recovery.requireKeyframe();
    ffmpeg_decode_free(video_decoder);
    activeBackend = "Waiting for video";
}

bool FFMpegVideoDecoder::initializeDecoder(AVCodecID codec)
{
    int result = -1;
    if (!hardwareFailed && hardwareBackend != "software") {
        if (hardwareBackend == "auto") {
            // Try only decoder-supported backends, in FFmpeg's preference
            // order, and stop at the first device that initializes.
            const AVCodec *decoder = avcodec_find_decoder(codec);
            for (int i = 0; decoder; ++i) {
                const AVCodecHWConfig *config = avcodec_get_hw_config(decoder, i);
                if (!config) break;
                if (!(config->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) continue;
                result = ffmpeg_decode_init_hardware(video_decoder, codec, config->device_type);
                if (result == 0) break;
            }
        } else {
            const auto type = av_hwdevice_find_type_by_name(hardwareBackend.c_str());
            if (type != AV_HWDEVICE_TYPE_NONE)
                result = ffmpeg_decode_init_hardware(video_decoder, codec, type);
        }
        if (result < 0)
            blog(LOG_INFO, "FFmpeg: requested %s acceleration unavailable for %s; using software",
                 hardwareBackend.c_str(), avcodec_get_name(codec));
    }
    if (result < 0) result = ffmpeg_decode_init(video_decoder, codec);
    if (result < 0) {
        activeBackend = "Decoder initialization failed";
        return false;
    }
    activeBackend = video_decoder->hardware_active
        ? av_hwdevice_get_type_name(video_decoder->hardware_device_type) : "software";
    blog(LOG_INFO, "FFmpeg: initialized %s decoder using %s",
         avcodec_get_name(codec), activeBackend.c_str());
    return true;
}

void FFMpegVideoDecoder::Input(std::vector<char> packet, int type, int tag)
{
    if (type == 101 && !packet.empty())
        mQueue.add(std::move(packet), type, tag, os_gettime_ns());
}

DecoderStatus FFMpegVideoDecoder::status()
{
    std::lock_guard<std::mutex> lock(mMutex);
    const auto queue = mQueue.snapshot();
    return {activeBackend, ffmpeg_decode_valid(video_decoder)
        ? avcodec_get_name(video_decoder->codec->id) : "unknown",
        decodedFrames, mQueue.droppedPackets(), queue.count, queue.bytes,
        queue.oldest_ns, recovery.waitingForKeyframe()};
}

void FFMpegVideoDecoder::processPacketItem(PacketItem *item)
{
    std::lock_guard<std::mutex> lock(mMutex);
    if (item->generation != mQueue.generation()) {
        mQueue.recordDrop();
        return;
    }
    const uint64_t now = os_gettime_ns();
    if (now > item->arrival_ns && now - item->arrival_ns > maxLatency.load()) {
        recovery.requireKeyframe();
        ffmpeg_decode_flush(video_decoder);
        mQueue.recordDrop();
        return;
    }
    auto &packet = item->getMutablePacket();
    const auto info = recovery.prepare(packet, generation != item->generation);
    generation = item->generation;
    const AVCodecID codec = info.codec == video::Codec::HEVC ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264;
    if (ffmpeg_decode_valid(video_decoder) && video_decoder->codec->id != codec) {
        ffmpeg_decode_free(video_decoder);
        hardwareFailed = false;
    }
    if (info.reset) ffmpeg_decode_flush(video_decoder);
    if (!info.decode) { mQueue.recordDrop(); return; }
    // Recovery caches standalone SPS/PPS/VPS and prepends them to the
    // next keyframe. Hardware H.264 decoders reject header-only packets
    // as "no frame", which would otherwise flush that cached configuration.
    if (!info.hasPicture) return;
    // Recovery caches standalone parameter sets and restores them with the
    // next independent picture. Do not submit header-only packets to a
    // hardware decoder that expects complete pictures.
    if (!info.hasPicture) return;
    if (!ffmpeg_decode_valid(video_decoder) && !initializeDecoder(codec)) {
        recovery.requireKeyframe();
        mQueue.recordDrop();
        return;
    }

    // A hardware error can retry an independent frame immediately in software.
    // Dependent frames wait for the next keyframe, retaining parameter sets.
    for (int attempt = 0; attempt < 2; ++attempt) {
        bool first = true;
        bool gotOutput = false;
        bool retry = false;
        do {
            long long timestamp = static_cast<long long>(item->arrival_ns);
            const bool success = ffmpeg_decode_video(video_decoder,
                first ? reinterpret_cast<uint8_t *>(packet.data()) : nullptr,
                first ? packet.size() : 0, &timestamp, &video_frame, &gotOutput);
            first = false;
            if (!success) {
                const bool failedHardware = video_decoder->hardware_active;
                blog(LOG_WARNING, "FFmpeg: %s decode error%s", avcodec_get_name(codec),
                     failedHardware ? "; falling back to software" : "");
                if (failedHardware) {
                    hardwareFailed = true;
                    ffmpeg_decode_free(video_decoder);
                    retry = initializeDecoder(codec) && info.keyframe && attempt == 0;
                    if (retry) recovery.prepare(packet, true);
                } else {
                    ffmpeg_decode_flush(video_decoder);
                }
                if (!retry) { recovery.requireKeyframe(); mQueue.recordDrop(); }
                break;
            }
            if (gotOutput && source) {
                video_frame.timestamp = timestamp >= 0 ? uint64_t(timestamp) : item->arrival_ns;
                obs_source_output_video(source, &video_frame);
                ++decodedFrames;
            }
        } while (gotOutput);
        if (!retry) break;
    }
}

void *FFMpegVideoDecoder::run()
{
    while (!shouldStop()) {
        auto item = mQueue.remove();
        if (item) processPacketItem(item.get());
    }
    return nullptr;
}
