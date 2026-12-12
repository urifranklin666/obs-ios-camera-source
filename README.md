<div align = "center">
<img src=".github/obs-logo.svg" width="128" height="128" />
</div>


obs-ios-camera-source
==============
Use your iPhone camera as a video source in OBS Studio and stream high quality video from your iPhone's camera over USB.

This plugin pairs with the [accompanying iOS app](https://obs.camera/) to begin streaming in OBS.

## Downloads

Binaries for Windows and Mac are available in the [Releases](https://github.com/wtsnz/obs-ios-camera-source/releases) section.

## Linux build

Linux builds use the system copies of OBS, FFmpeg, libimobiledevice, and
libusbmuxd. Install their development packages, along with CMake, a C++17
compiler, and pkg-config. Then run:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build --parallel
```

Install the plugin for the current user without root access:

```sh
cmake --build build --target install-user
```

Restart OBS, add an **iOS Camera** source, connect and unlock the iPhone, and
accept the trust prompt if one appears. The accompanying iOS app must be
running. Device discovery can be checked independently with `idevice_id -l`.

For distribution packaging or a system-wide install, use the standard CMake
install target instead. Its destinations respect `CMAKE_INSTALL_PREFIX` and
the GNU installation directory variables.


## Decoder and stream controls

**Disconnect when inactive** defaults to enabled so camera sources in other
scenes do not keep competing for the same phone connection. Disable it only
when keeping that source connected in the background is intentional.

In the iOS Camera source properties, **Video Decoder** offers **Automatic**,
**Software**, and the hardware backends compiled into FFmpeg. Automatic tries
backends supported by the selected codec and falls back to software when no
usable device is available. A hardware decode error also switches to software;
changing the decoder setting allows hardware to be tried again. Backend names
in the list indicate FFmpeg support, not that a compatible GPU is installed.
The old macOS hardware-decoder checkbox migrates to FFmpeg's VideoToolbox
backend so H.264 and HEVC use the same buffering and recovery path.

**Stream Status** shows connection state, the active video codec/backend,
queued bytes and packets, the age of the oldest queued packet, decoded frame
counts, and dropped packet counts. Click **Refresh Status** for a new snapshot.
Dropped counts cover overload, stale packets, and packets skipped while
recovering; deliberate disconnects and settings changes clear buffers without
counting those packets as overload drops.

Video buffering is limited to 128 packets / 32 MiB; audio buffering is limited
to 512 packets / 4 MiB. A full queue discards its backlog and marks a stream
discontinuity. Video resumes at a keyframe with cached codec parameter sets,
and suppresses HEVC RASL leading pictures after CRA recovery. Stale video
packets are discarded after 250 ms in Low latency mode or 500 ms in Normal
mode; stale audio packets are discarded after 500 ms. These are queue-age
limits, not a guarantee of end-to-end latency. Recovery may wait for the
phone's next keyframe.

The transport rejects payloads over 16 MiB and reconnects after invalid
framing. Protocol version and control packet types remain compatible with the
mobile app; this repository does not specify a version/type whitelist.

The mobile protocol does not carry capture timestamps. Video uses host packet
receipt times, and audio uses a host receipt anchor plus sample counts, with
resetting after reconnects, discontinuities, sample-rate changes, or long
stalls. This reduces decode-scheduling jitter; capture-clock synchronization
would require an accompanying mobile-app protocol change.

## Tests

After a Linux build, run:

```sh
ctest --test-dir build --output-on-failure
```

Tests cover queue ownership and capacity, fragmented and oversized protocol
frames, simulated disconnect/reconnect, audio sample timing, H.264/HEVC
classification, AAC multi-frame draining, and recovery after lost reference frames. The video decode
tests generate synthetic frames in memory using FFmpeg's libx264/libx265
encoders and skip if the corresponding encoder is unavailable. No phone is
required. To additionally require working CUDA HEVC initialization on a
machine with a supported NVIDIA GPU and drivers:

```sh
cmake -S . -B build -DENABLE_CUDA_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
REQUIRE_CUDA_HEVC=1 ./build/codec-detection-test
```

Phone streaming, live audio/video sync, and platform-specific GPU behavior
still need validation on the target hardware.


## Special thanks

- The entire [obs-websockets](https://github.com/Palakis/obs-websocket) project for providing a stella example of an obs plugin build pipeline!
