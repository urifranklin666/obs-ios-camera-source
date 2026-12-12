#include "ffmpeg-decode.h"
#include "VideoRecovery.hpp"

extern "C" {
#include <libavutil/opt.h>
}
#include <cstdio>
#include <memory>
#include <string>

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "Check failed at line %d: %s\n", __LINE__, #condition); \
    return 1; \
} } while (0)

static int testCodec(AVCodecID codec, const char *encoderName, bool separateNals, bool cuda)
{
    const AVCodec *encoder = avcodec_find_encoder_by_name(encoderName);
    if (!encoder) {
        std::fprintf(stderr, "Missing test encoder: %s\n", encoderName);
        return 77;
    }
    auto freeContext = [](AVCodecContext *context) { avcodec_free_context(&context); };
    auto freeFrame = [](AVFrame *frame) { av_frame_free(&frame); };
    auto freePacket = [](AVPacket *packet) { av_packet_free(&packet); };
    std::unique_ptr<AVCodecContext, decltype(freeContext)> context(avcodec_alloc_context3(encoder), freeContext);
    std::unique_ptr<AVFrame, decltype(freeFrame)> frame(av_frame_alloc(), freeFrame);
    std::unique_ptr<AVPacket, decltype(freePacket)> packet(av_packet_alloc(), freePacket);
    CHECK(context && frame && packet);
    context->width = 192;
    context->height = 192;
    context->pix_fmt = AV_PIX_FMT_YUV420P;
    context->time_base = {1, 30};
    context->framerate = {30, 1};
    context->gop_size = 3;
    context->max_b_frames = 0;
    context->thread_count = 1;
    av_opt_set(context->priv_data, "preset", "ultrafast", 0);
    av_opt_set(context->priv_data, "tune", "zerolatency", 0);
    if (codec == AV_CODEC_ID_HEVC)
        av_opt_set(context->priv_data, "x265-params",
            "repeat-headers=1:keyint=3:min-keyint=3:scenecut=0:bframes=0:pools=none:frame-threads=1:log-level=error", 0);
    else
        av_opt_set(context->priv_data, "x264-params",
            "repeat-headers=1:keyint=3:min-keyint=3:scenecut=0:bframes=0", 0);
    CHECK(avcodec_open2(context.get(), encoder, nullptr) == 0);
    frame->format = context->pix_fmt;
    frame->width = context->width;
    frame->height = context->height;
    CHECK(av_frame_get_buffer(frame.get(), 32) == 0);
    std::vector<std::vector<char>> packets;
    for (int i = 0; i <= 7; ++i) {
        if (i < 7) {
            CHECK(av_frame_make_writable(frame.get()) == 0);
            for (int plane = 0; plane < 3; ++plane) {
                const int size = plane == 0 ? 192 : 96;
                for (int y = 0; y < size; ++y)
                    memset(frame->data[plane] + y * frame->linesize[plane],
                           plane == 0 ? 32 + i * 10 : 128, size);
            }
            frame->pts = i;
        }
        CHECK(avcodec_send_frame(context.get(), i < 7 ? frame.get() : nullptr) == 0);
        int result;
        while ((result = avcodec_receive_packet(context.get(), packet.get())) == 0) {
            packets.emplace_back(packet->data, packet->data + packet->size);
            av_packet_unref(packet.get());
        }
        CHECK(result == AVERROR(EAGAIN) || result == AVERROR_EOF);
    }
    CHECK(packets.size() == 7);
    ffmpeg_decode decoder{};
    auto cleanup = std::unique_ptr<ffmpeg_decode, decltype(&ffmpeg_decode_free)>(&decoder, ffmpeg_decode_free);
    CHECK((cuda ? ffmpeg_decode_init_hardware(&decoder, codec, AV_HWDEVICE_TYPE_CUDA)
                : ffmpeg_decode_init(&decoder, codec)) == 0);
    CHECK(!cuda || decoder.hardware_active);
    video::Recovery recovery;
    int outputs = 0;
    for (size_t i = 0; i < packets.size(); ++i) {
        if (i == 1) continue; // Simulate a lost reference frame.
        auto data = packets[i];
        if (i >= 3) {
            // Future keyframes deliberately omit parameter sets. Recovery
            // must restore the cached configuration before resuming decoding.
            std::vector<char> stripped;
            video::visitNals(data, [&](const uint8_t *nal, size_t size) {
                const int type = codec == AV_CODEC_ID_H264 ? nal[0] & 31 : (nal[0] >> 1) & 63;
                if ((codec == AV_CODEC_ID_H264 && (type == 7 || type == 8)) ||
                    (codec == AV_CODEC_ID_HEVC && type >= 32 && type <= 34)) return;
                stripped.insert(stripped.end(), {0, 0, 0, 1});
                stripped.insert(stripped.end(), nal, nal + size);
            });
            data = std::move(stripped);
        }
        std::vector<std::vector<char>> chunks;
        if (separateNals) {
            video::visitNals(data, [&](const uint8_t *nal, size_t size) {
                std::vector<char> chunk{0, 0, 0, 1};
                chunk.insert(chunk.end(), nal, nal + size);
                chunks.push_back(std::move(chunk));
            });
        } else {
            chunks.push_back(std::move(data));
        }
        for (size_t j = 0; j < chunks.size(); ++j) {
            auto &chunk = chunks[j];
            const auto info = recovery.prepare(chunk, i == 2 && j == 0);
            if (info.reset) ffmpeg_decode_flush(&decoder);
            if (i == 2) { CHECK(!info.decode); continue; }
            CHECK(info.decode);
            // Match the live path: Recovery retains header-only packets and
            // supplies them with the keyframe instead of sending them alone.
            if (!info.hasPicture) continue;
            const long long arrival = 1000000000LL + i * 33333333LL;
            bool gotOutput = false;
            bool first = true;
            do {
                long long timestamp = arrival;
                obs_source_frame output{};
                CHECK(ffmpeg_decode_video(&decoder,
                    first ? reinterpret_cast<uint8_t *>(chunk.data()) : nullptr,
                    first ? chunk.size() : 0, &timestamp, &output, &gotOutput));
                first = false;
                if (gotOutput) {
                    CHECK(output.width == 192 && output.height == 192);
                    CHECK(output.format == (cuda ? VIDEO_FORMAT_NV12 : VIDEO_FORMAT_I420));
                    CHECK(timestamp == arrival);
                    ++outputs;
                }
            } while (gotOutput);
        }
    }
    CHECK(outputs == 5);
    return 0;
}

int main(int argc, char **argv)
{
    av_log_set_level(AV_LOG_ERROR);
    const bool hevc = argc > 1 && std::string(argv[1]) == "hevc";
    return testCodec(hevc ? AV_CODEC_ID_HEVC : AV_CODEC_ID_H264,
                     hevc ? "libx265" : "libx264",
                     argc > 2 && std::string(argv[2]).find("nal") != std::string::npos,
                     argc > 2 && std::string(argv[2]).find("cuda") != std::string::npos);
}
