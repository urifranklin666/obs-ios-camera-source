#include "ffmpeg-decode.h"
#include "AudioClock.hpp"

#include <cstdio>
#include <memory>
#include <vector>

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "Check failed at line %d: %s\n", __LINE__, #condition); \
    return 1; \
} } while (0)

int main()
{
    av_log_set_level(AV_LOG_ERROR);
    const AVCodec *encoder = avcodec_find_encoder(AV_CODEC_ID_AAC);
    if (!encoder) return 77;
    auto freeContext = [](AVCodecContext *value) { avcodec_free_context(&value); };
    auto freeFrame = [](AVFrame *value) { av_frame_free(&value); };
    auto freePacket = [](AVPacket *value) { av_packet_free(&value); };
    std::unique_ptr<AVCodecContext, decltype(freeContext)> context(avcodec_alloc_context3(encoder), freeContext);
    std::unique_ptr<AVFrame, decltype(freeFrame)> frame(av_frame_alloc(), freeFrame);
    std::unique_ptr<AVPacket, decltype(freePacket)> packet(av_packet_alloc(), freePacket);
    CHECK(context && frame && packet);
    context->sample_rate = 48000;
    context->sample_fmt = AV_SAMPLE_FMT_FLTP;
    context->bit_rate = 64000;
    context->time_base = {1, 48000};
#if LIBAVUTIL_VERSION_MAJOR >= 57
    av_channel_layout_default(&context->ch_layout, 1);
    av_channel_layout_default(&frame->ch_layout, 1);
#else
    context->channels = frame->channels = 1;
    context->channel_layout = frame->channel_layout = AV_CH_LAYOUT_MONO;
#endif
    CHECK(avcodec_open2(context.get(), encoder, nullptr) == 0);
    frame->sample_rate = context->sample_rate;
    frame->format = context->sample_fmt;
    frame->nb_samples = context->frame_size;
    CHECK(av_frame_get_buffer(frame.get(), 0) == 0);
    std::vector<std::vector<uint8_t>> packets;
    for (int i = 0; i <= 4; ++i) {
        if (i < 4) {
            CHECK(av_frame_make_writable(frame.get()) == 0);
            memset(frame->data[0], 0, frame->nb_samples * sizeof(float));
            frame->pts = i * frame->nb_samples;
        }
        CHECK(avcodec_send_frame(context.get(), i < 4 ? frame.get() : nullptr) == 0);
        int result;
        while ((result = avcodec_receive_packet(context.get(), packet.get())) == 0) {
            // Wrap raw AAC-LC in ADTS: 48 kHz, mono, one raw data block.
            const size_t length = packet->size + 7;
            CHECK(length < 8192);
            std::vector<uint8_t> adts{0xff, 0xf1, 0x4c,
                uint8_t(0x40 | (length >> 11)), uint8_t(length >> 3),
                uint8_t(((length & 7) << 5) | 0x1f), 0xfc};
            adts.insert(adts.end(), packet->data, packet->data + packet->size);
            packets.push_back(std::move(adts));
            av_packet_unref(packet.get());
        }
        CHECK(result == AVERROR(EAGAIN) || result == AVERROR_EOF);
    }
    CHECK(packets.size() >= 4);
    ffmpeg_decode decoder{};
    auto cleanup = std::unique_ptr<ffmpeg_decode, decltype(&ffmpeg_decode_free)>(&decoder, ffmpeg_decode_free);
    CHECK(ffmpeg_decode_init(&decoder, AV_CODEC_ID_AAC) == 0);
    AudioClock clock;
    uint64_t totalSamples = 0;
    unsigned outputs = 0;
    // Combine pairs of AAC frames to exercise receive-loop draining.
    for (size_t i = 0; i < packets.size(); i += 2) {
        auto data = packets[i];
        if (i + 1 < packets.size())
            data.insert(data.end(), packets[i + 1].begin(), packets[i + 1].end());
        bool gotOutput = false;
        bool first = true;
        do {
            obs_source_audio audio{};
            CHECK(ffmpeg_decode_audio(&decoder, first ? data.data() : nullptr,
                first ? data.size() : 0, &audio, &gotOutput));
            first = false;
            if (gotOutput) {
                CHECK(audio.samples_per_sec == 48000 && audio.frames == 1024);
                CHECK(audio.speakers == SPEAKERS_MONO);
                CHECK(audio.format == AUDIO_FORMAT_FLOAT_PLANAR);
                CHECK(clock.timestamp(1000000000ULL, audio.frames, audio.samples_per_sec)
                      == 1000000000ULL + totalSamples * 1000000000ULL / 48000);
                totalSamples += audio.frames;
                ++outputs;
            }
        } while (gotOutput);
    }
    CHECK(outputs == packets.size());
    return 0;
}
