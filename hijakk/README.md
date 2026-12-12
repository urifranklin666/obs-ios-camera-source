# HiJakk

![HiJakk showing the live webcam status](ui/preview.png)

HiJakk turns the USB feed from the iPhone's Camera for OBS Studio app into a
Linux webcam. It publishes H.264 and HEVC video as 1920×1080 at the incoming
frame cadence, with letterboxing when needed. Pass `--size WIDTHxHEIGHT` to the
receiver for a different resolution.

## Desktop controls

Open **HiJakk** from the Omarchy app launcher. The window shows whether the
camera is live, waiting for the iPhone, or stopped. Use **Start camera** or
**Stop camera** to control the background receiver. Closing the window keeps
the camera running.

| Key | Action |
| --- | --- |
| Space | Start or stop the camera |
| Q | Close the window |
| ? | Show keyboard shortcuts |

To build and install the desktop app on Arch, run
`./hijakk/ui/bin/install` from the repository root.

## Setup

Install Python 3, FFmpeg, libimobiledevice, usbmuxd, and v4l2loopback (including
the `v4l2loopback-ctl` utility). Create the webcam once per boot.

```sh
sudo modprobe v4l2loopback
sudo v4l2loopback-ctl add -n HiJakk -x 1
```

Connect and trust the iPhone over USB, open Camera for OBS Studio in USB mode,
and run from the repository root.

```sh
./hijakk/hijakk
```

Select **HiJakk** in the receiving app once video starts. If the camera picker
was already open, reopen it after the receiver starts. Use `--udid DEVICE_ID`
to select a specific USB phone. The receiver retries when the phone disconnects.
Press Ctrl+C to stop it. Select your preferred microphone separately.

For a background session managed by systemd, run from the repository root.

```sh
systemd-run --user --unit=hijakk --collect "$(pwd)/hijakk/hijakk"
```

Use `journalctl --user -u hijakk -f` to see the log and
`systemctl --user stop hijakk` to stop the background receiver.
