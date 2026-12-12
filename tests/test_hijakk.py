import importlib.machinery
import importlib.util
from pathlib import Path
from io import BytesIO
import unittest


loader = importlib.machinery.SourceFileLoader(
    "hijakk", str(Path(__file__).resolve().parents[1] / "hijakk" / "hijakk")
)
spec = importlib.util.spec_from_loader(loader.name, loader)
hijakk = importlib.util.module_from_spec(spec)
loader.exec_module(hijakk)


class FragmentedStream(BytesIO):
    def recv_into(self, buffer):
        return self.readinto(buffer[:3])


class HiJakkTests(unittest.TestCase):
    def test_video_packet_framing(self):
        def frame(kind, payload):
            return hijakk.HEADER.pack(1, kind, 24, len(payload)) + payload

        data = frame(102, b"audio") + frame(101, b"") + frame(101, b"video")
        packets = hijakk.video_packets(FragmentedStream(data))
        self.assertEqual(next(packets), b"video")
        with self.assertRaisesRegex(EOFError, "closed"):
            next(packets)

    def test_rejects_oversized_packet(self):
        data = hijakk.HEADER.pack(1, 101, 0, hijakk.MAX_PAYLOAD + 1)
        with self.assertRaisesRegex(ValueError, "16 MiB"):
            next(hijakk.video_packets(FragmentedStream(data)))

    def test_codec_detection_requires_parameter_set(self):
        self.assertEqual(hijakk.detect_codec(b"\0\0\1\x67\x64"), "h264")
        self.assertEqual(hijakk.detect_codec(b"\0\0\0\1\x40\x01"), "hevc")
        self.assertIsNone(hijakk.detect_codec(b"\0\0\1\x65\0\0\1"))

    def test_webcam_defaults_to_1080p(self):
        self.assertEqual(hijakk.DEFAULT_SIZE, (1920, 1080))
        filters = hijakk.video_filters(hijakk.DEFAULT_SIZE)
        self.assertIn("scale=1920:1080:", filters)
        self.assertIn("pad=1920:1080:", filters)

    def test_size_option(self):
        self.assertEqual(hijakk.parse_size("1280x720"), (1280, 720))
        for bad in ("1280", "1281x720", "0x0", "wide"):
            with self.assertRaises(hijakk.argparse.ArgumentTypeError):
                hijakk.parse_size(bad)
