#include "ffmpeg-decode.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Check failed: %s:%d: %s\n", __FILE__, __LINE__, #condition); \
    return 1; \
} } while (0)

int main(void)
{
	const uint8_t h264_sps[] = {0x00, 0x00, 0x00, 0x01, 0x67, 0x64,
				    0x00, 0x28};
	const uint8_t hevc_vps[] = {0x00, 0x00, 0x01, 0x40, 0x01, 0x0c,
				    0x01};
	const uint8_t unknown[] = {0x00, 0x00, 0x01, 0x06, 0x05, 0xff};

	CHECK(ffmpeg_detect_video_codec(h264_sps, sizeof(h264_sps)) ==
	       AV_CODEC_ID_H264);
	CHECK(ffmpeg_detect_video_codec(hevc_vps, sizeof(hevc_vps)) ==
	       AV_CODEC_ID_HEVC);
	CHECK(ffmpeg_detect_video_codec(unknown, sizeof(unknown)) ==
	       AV_CODEC_ID_NONE);
	CHECK(ffmpeg_detect_video_codec(NULL, 0) == AV_CODEC_ID_NONE);

    const uint8_t h264_slice[] = {0, 0, 1, 0x41, 1, 1};
    CHECK(ffmpeg_detect_video_codec(h264_slice, sizeof(h264_slice)) == AV_CODEC_ID_NONE);
    const uint8_t hevc_idr[] = {0, 0, 1, 0x28, 1, 1};
    CHECK(ffmpeg_detect_video_codec(hevc_idr, sizeof(hevc_idr)) == AV_CODEC_ID_NONE);
    struct ffmpeg_decode unavailable = {0};
    CHECK(ffmpeg_decode_init_hardware(&unavailable, AV_CODEC_ID_H264,
        (enum AVHWDeviceType)9999) < 0);
    CHECK(!ffmpeg_decode_valid(&unavailable) && !unavailable.hardware_active);
    ffmpeg_decode_free(&unavailable);

	if (getenv("REQUIRE_CUDA_HEVC")) {
		struct ffmpeg_decode decoder = {0};
		CHECK(ffmpeg_decode_init_hardware(
			       &decoder, AV_CODEC_ID_HEVC,
			       AV_HWDEVICE_TYPE_CUDA) == 0);
		CHECK(decoder.hardware_active);
		CHECK(decoder.hardware_device_type == AV_HWDEVICE_TYPE_CUDA);
		ffmpeg_decode_free(&decoder);
	}

	return 0;
}
