# SPDX-License-Identifier: GPL-3.0-or-later

import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
import h264_reference as video


UVD_PITCH, UVD_CHROMA_OFFSET, UVD_FRAME_BYTES = 512, 98304, 147456
UVD_LAYOUT = ("--linear-layout", UVD_PITCH, UVD_CHROMA_OFFSET, UVD_FRAME_BYTES)
UVD_IMAGE_TEST = os.environ.get("PS4_UVD_IMAGE_TEST")


class H264ReferenceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.directory = Path(temp.name)
        cls.call("generate").check_returncode()

    @classmethod
    def call(cls, command, *args):
        return subprocess.run([sys.executable, video.__file__, command, str(cls.directory), *map(str, args)],
                              capture_output=True, text=True)

    def swapped_chroma(self, source, name):
        data = bytearray(source.read_bytes())
        for start in range(0, len(data), video.FRAME_BYTES):
            first, end = start + video.Y_BYTES, start + video.FRAME_BYTES
            data[first:end:2], data[first + 1:end:2] = data[first + 1:end:2], data[first:end:2]
        path = self.directory / name
        path.write_bytes(data)
        return path

    def assert_rejected(self, result, message):
        self.assertEqual(result.returncode, 1, result.stdout + result.stderr)
        self.assertIn(message, result.stderr)

    def test_decode_visible_planes(self):
        for vector in video.VECTORS:
            with self.subTest(vector=vector):
                reference = self.directory / f"{vector}.nv12"
                result = self.call("check-decode", vector, reference)
                self.assertEqual(result.returncode, 0, result.stderr)
                swapped = self.swapped_chroma(reference, f"{vector}-swapped.nv12")
                self.assert_rejected(self.call("check-decode", vector, swapped), "frame 0, Cb (0,0)")

    def test_decode_short_capture(self):
        path = self.directory / "short.nv12"
        path.write_bytes((self.directory / "intra.nv12").read_bytes()[:-1])
        self.assert_rejected(self.call("check-decode", "intra", path), "expected exactly")

    def test_annex_b_manifest(self):
        for vector in video.VECTORS:
            with self.subTest(vector=vector):
                bitstream = (self.directory / f"{vector}.h264").read_bytes()
                pictures = json.loads((self.directory / f"{vector}.json").read_text(encoding="utf-8"))
                self.assertEqual(len(pictures), 12)
                offset = 0
                for picture in pictures:
                    self.assertEqual(picture["offset"], offset)
                    self.assertTrue(bitstream.startswith((b"\0\0\1", b"\0\0\0\1"), offset))
                    self.assertGreater(picture["bytes"], 0)
                    self.assertEqual(picture["padded_bytes"] % 128, 0)
                    self.assertIn(picture["padded_bytes"] - picture["bytes"], range(128))
                    offset += picture["bytes"]
                self.assertEqual(offset, len(bitstream))
                order = [picture["display_index"] for picture in pictures]
                self.assertEqual(sorted(order), list(range(12)))
                types = {picture["picture_type"] for picture in pictures}
                if vector == "intra":
                    self.assertEqual(order, list(range(12)))
                    self.assertEqual(types, {"I"})
                else:
                    self.assertNotEqual(order, list(range(12)))
                    self.assertEqual(types, {"I", "P", "B"})
                    self.assertEqual([picture["picture_type"] for picture in pictures[:4]], ["I", "P", "B", "B"])
                    self.assertEqual(order[:4], [0, 3, 1, 2])

    def test_annex_b_manifest_rejects_inconsistent_ranges(self):
        data = b"\0\0\0\1abc\0\0\1def"
        frame = {"pkt_pos": "0", "pkt_size": "7", "pict_type": "I"}
        for frames, message in (
            ([frame, dict(frame, pkt_pos="0")], "noncontiguous"),
            ([frame, dict(frame, pkt_pos="8", pkt_size="5")], "noncontiguous"),
            ([frame, dict(frame, pkt_pos="7", pkt_size="7")], "noncontiguous"),
            ([frame], "complete Annex B stream"),
            ([dict(frame, pkt_pos="N/A")], "invalid Annex B packet range"),
        ):
            with self.subTest(frames=frames), self.assertRaisesRegex(ValueError, message):
                video.annex_b_manifest(data, frames)

    def first_access_unit(self, vector):
        stream = (self.directory / f"{vector}.h264").read_bytes()
        first = json.loads((self.directory / f"{vector}.json").read_text(encoding="utf-8"))[0]
        self.assertEqual(first["offset"], 0)
        return stream[:first["bytes"]]

    @staticmethod
    def nal_units(access_unit):
        starts = list(re.finditer(rb"\x00\x00\x00?\x01", access_unit))
        return [(access_unit[prefix.end()] & 31, access_unit[prefix.start():end])
                for prefix, end in zip(starts, [p.start() for p in starts[1:]] + [len(access_unit)])]

    def build_idr(self, access_unit):
        path = self.directory / "uvd-idr.h264"
        path.write_bytes(access_unit)
        return subprocess.run([UVD_IMAGE_TEST, "--idr", str(path)], capture_output=True)

    def build_sequence(self, access_units, lengths=None):
        path = self.directory / "uvd-sequence.h264"
        path.write_bytes(b"".join(access_units))
        lengths = map(len, access_units) if lengths is None else lengths
        return subprocess.run([UVD_IMAGE_TEST, "--sequence", str(path), *map(str, lengths)], capture_output=True)

    def decode_records(self, result):
        self.assertEqual(result.returncode, 0, result.stderr.decode())
        records, offset = [], 0
        while offset < len(result.stdout):
            words = struct.unpack_from("<1024I", result.stdout, offset)
            start = offset + 4096
            offset = start + words[22]
            self.assertLessEqual(offset, len(result.stdout))
            records.append((words, result.stdout[start:offset]))
        return records

    @unittest.skipUnless(UVD_IMAGE_TEST, "UVD fixture harness is supplied by CTest")
    def test_onboard_idr_fixture_matches_software_decode(self):
        output = subprocess.check_output([UVD_IMAGE_TEST, "--probe-idr"])
        command, expected = output[:-video.FRAME_BYTES], output[-video.FRAME_BYTES:]
        # SPS/PPS from the synthetic stream used to produce the embedded IDR.
        parameters = bytes.fromhex("000000016742c00ddc1419f9f0110000030001000003003c0f142b80"
                                    "0000000168ce0f2c80")
        stream = parameters + command[4096:].rstrip(b"\0")
        parsed = self.build_idr(stream)
        self.assertEqual(parsed.returncode, 0, parsed.stderr.decode())
        self.assertEqual(parsed.stdout, command)
        path = self.directory / "onboard-idr.h264"
        path.write_bytes(stream)
        actual = video.run("ffmpeg", "-nostdin", "-xerror", "-err_detect", "explode",
                           "-i", str(path), "-pix_fmt", "nv12", "-f", "rawvideo", "pipe:1")
        self.assertEqual(actual, expected)

    @unittest.skipUnless(UVD_IMAGE_TEST, "UVD fixture harness is supplied by CTest")
    def test_onboard_ipbb_matches_software_decode_and_parsed_dpb(self):
        output = subprocess.check_output([UVD_IMAGE_TEST, "--probe-ipbb"])
        command, expected = output[:-video.FRAME_BYTES], output[-video.FRAME_BYTES:]
        parameters = bytes.fromhex("00000001674d400deca0a0cfcf8088000003000800000301e078a14cb0"
                                    "0000000168cbe3cb20")
        records = self.decode_records(subprocess.CompletedProcess([], 0, command, b""))
        self.assertEqual(len(records), 4)
        slices = [data.rstrip(b"\0") for _, data in records]
        access_units = [parameters + slices[0], *slices[1:]]
        parsed = self.build_sequence(access_units)
        self.assertEqual(parsed.returncode, 0, parsed.stderr.decode())
        self.assertEqual(parsed.stdout, command)
        path = self.directory / "onboard-ipbb.h264"
        path.write_bytes(b"".join(access_units))
        actual = video.run("ffmpeg", "-nostdin", "-xerror", "-err_detect", "explode",
                           "-i", str(path), "-pix_fmt", "nv12", "-f", "rawvideo", "pipe:1")
        self.assertEqual(actual, expected * 4)

    @unittest.skipUnless(UVD_IMAGE_TEST, "UVD fixture harness is supplied by CTest")
    def test_onboard_varying_ipbb_matches_distinct_display_frames(self):
        output = subprocess.check_output([UVD_IMAGE_TEST, "--probe-ipbb-varying"])
        size = video.FRAME_BYTES
        command, expected = output[:-4 * size], output[-4 * size:]
        parameters = bytes.fromhex("00000001674d400deca0a0cfcf08000003000800000301e078a14cb0"
                                    "0000000168ebe0acb2")
        records = self.decode_records(subprocess.CompletedProcess([], 0, command, b""))
        self.assertEqual([words[138] for words, _ in records], [0, 6, 2, 4])
        slices = [data.rstrip(b"\0") for _, data in records]
        access_units = [parameters + slices[0], *slices[1:]]
        parsed = self.build_sequence(access_units)
        self.assertEqual(parsed.returncode, 0, parsed.stderr.decode())
        self.assertEqual(parsed.stdout, command)
        path = self.directory / "onboard-ipbb-varying.h264"
        path.write_bytes(b"".join(access_units))
        actual = video.run("ffmpeg", "-nostdin", "-xerror", "-err_detect", "explode",
                           "-i", str(path), "-pix_fmt", "nv12", "-f", "rawvideo", "pipe:1")
        frames = [expected[i:i + size] for i in range(0, len(expected), size)]
        self.assertEqual(len(set(frames)), 4)
        self.assertEqual(actual, b"".join(frames[i] for i in (0, 2, 3, 1)))

    @unittest.skipUnless(UVD_IMAGE_TEST, "UVD fixture harness is supplied by CTest")
    def test_idr_packets_use_real_annex_b_headers(self):
        for vector, codec in (
            ("intra", (0, 13, 5, 0x008, 1, 2, 0xFEFE00F6, 0)),
            ("reordered", (1, 13, 5, 0x168, 1, 0x00040200, 0xFEFE00F6, 0)),
        ):
            with self.subTest(vector=vector):
                access_unit = self.first_access_unit(vector)
                slices = [nal for kind, nal in self.nal_units(access_unit) if kind == 5]
                self.assertEqual(len(slices), 1)
                payload = slices[0]
                pad = -len(payload) % 128
                result = self.build_idr(access_unit)
                self.assertEqual(result.returncode, 0, result.stderr.decode())
                page, bitstream = result.stdout[:4096], result.stdout[4096:]
                words = struct.unpack("<1024I", page)
                self.assertEqual(words[0:10], (0xDE4, 1, 1, 1, 0, 1, 320, 192, 0, 2357760))
                self.assertEqual(words[22], len(payload) + pad)
                self.assertEqual(words[56:64], codec)
                self.assertEqual(page[65 * 4:121 * 4], b"\x10" * 224)
                self.assertEqual(words[121:173], (0,) * 52)
                self.assertEqual(bitstream, payload + bytes(pad))

    @unittest.skipUnless(UVD_IMAGE_TEST, "UVD fixture harness is supplied by CTest")
    def test_four_slice_idr_upload(self):
        access_unit = video.run(
            "ffmpeg", "-nostdin", "-xerror", "-f", "rawvideo", "-pixel_format", "nv12",
            "-video_size", f"{video.WIDTH}x{video.HEIGHT}", "-i", str(self.directory / "input.nv12"),
            "-frames:v", "1", "-c:v", "libx264", "-threads", "1", "-profile:v", "baseline",
            "-x264-params", "slices=4", "-f", "h264", "pipe:1",
        )
        slices = [nal for kind, nal in self.nal_units(access_unit) if kind == 5]
        self.assertEqual(len(slices), 4)
        payload = b"".join(slices)
        records = self.decode_records(self.build_idr(access_unit))
        self.assertEqual(len(records), 1)
        words, upload = records[0]
        self.assertEqual(words[22], len(payload) + (-len(payload) % 128))
        self.assertEqual(upload, payload + bytes(-len(payload) % 128))

    @unittest.skipUnless(UVD_IMAGE_TEST, "UVD fixture harness is supplied by CTest")
    def test_idr_rejects_unsupported_or_incomplete_headers(self):
        units = dict(self.nal_units(self.first_access_unit("reordered")))
        slice_nal = units[5]
        prefix_bytes = len(slice_nal) - len(slice_nal.lstrip(b"\x00")) + 1
        non_idr = slice_nal[:prefix_bytes] + b"\x41" + slice_nal[prefix_bytes + 1:]
        parameters = units[7] + units[8]
        for reason, access_unit in (
            ("missing PPS", units[7] + slice_nal),
            ("non-IDR picture", parameters + non_idr),
            ("truncated slice header", parameters + slice_nal[:prefix_bytes + 2]),
            ("duplicate first slice", parameters + slice_nal + slice_nal),
        ):
            with self.subTest(reason=reason):
                result = self.build_idr(access_unit)
                self.assertEqual(result.returncode, 1, result.stderr.decode())
                self.assertIn(b"invalid or unsupported single IDR access unit", result.stderr)
                self.assertEqual(result.stdout, b"")

    @unittest.skipUnless(UVD_IMAGE_TEST, "UVD fixture harness is supplied by CTest")
    def test_sequence_serializes_real_poc_and_short_term_dpb(self):
        # FFmpeg 4.4.2 trace_headers and the pre-picture DPB from -debug mmco,
        # with its internal 65536 POC bias removed.
        reordered = (
            ("I", 0,  0, 0, ()),
            ("P", 1,  6, 0, (0,)),
            ("B", 2,  2, 0, (1, 0)),
            ("B", 3,  4, 1, (2, 1, 0)),
            ("P", 3, 12, 4, (2, 1, 0)),
            ("B", 4,  8, 2, (3, 2, 1, 0)),
            ("B", 5, 10, 1, (4, 3, 1)),
            ("P", 5, 18, 4, (4, 3, 1)),
            ("B", 6, 14, 2, (5, 4, 3, 1)),
            ("B", 7, 16, 1, (6, 5, 3)),
            ("P", 7, 22, 4, (6, 5, 3)),
            ("B", 8, 20, 1, (7, 6, 5)),
        )
        for vector, expected in (("intra", (("I", 0, 0, 0, ()),) * 12), ("reordered", reordered)):
            bitstream = (self.directory / f"{vector}.h264").read_bytes()
            manifest = json.loads((self.directory / f"{vector}.json").read_text(encoding="utf-8"))
            access_units = [bitstream[pic["offset"]:pic["offset"] + pic["bytes"]] for pic in manifest]
            records = self.decode_records(self.build_sequence(access_units, [pic["bytes"] for pic in manifest]))
            self.assertEqual(len(records), len(expected))
            ref_pocs = {0: 0}
            for number, ((kind, frame_num, poc, l0, refs), (words, padded)) in enumerate(zip(expected, records), 1):
                with self.subTest(vector=vector, access_unit=number):
                    self.assertEqual(manifest[number - 1]["picture_type"], kind)
                    self.assertEqual(words[:10], (0xDE4, 1, 1, number, 0, 1, 320, 192, 0, 2357760))
                    self.assertEqual(words[61], 2 if vector == "intra" else 0x00040200)
                    self.assertEqual(words[63], l0 << 16)
                    self.assertEqual(words[121], frame_num)
                    self.assertEqual(words[122:138], refs + (0,) * (16 - len(refs)))
                    self.assertEqual(words[138:140], (poc, poc))
                    expected_ref_pocs = tuple(ref_pocs[ref] for ref in refs for _ in range(2))
                    self.assertEqual(words[140:172], expected_ref_pocs + (0,) * (32 - len(expected_ref_pocs)))
                    self.assertEqual(words[172], frame_num)
                    [(nal, payload)] = [(nal, data) for nal, data in self.nal_units(access_units[number - 1])
                                        if nal in (1, 5)]
                    self.assertEqual(nal, 5 if kind == "I" else 1)
                    self.assertEqual(words[22], len(payload) + (-len(payload) % 128))
                    self.assertEqual(padded, payload + bytes(words[22] - len(payload)))
                    ref_pocs[frame_num] = poc

    @staticmethod
    def synthetic_main_inter(frame_num, poc_lsb, *, b_l1=None, list_mods="0", marking="0"):
        # Headers only, with the Main fixture's SPS/PPS (4 frame_num bits,
        # 6 POC bits, CABAC, weighted P and implicit weighted B).
        b_slice = b_l1 is not None
        header = "1" + ("010" if b_slice else "1") + "1"  # first_mb, slice_type, pps_id
        header += f"{frame_num:04b}{poc_lsb:06b}"
        if b_slice:
            header += "1"  # direct_spatial_mv_pred_flag
        header += "11"  # override with one L0 reference
        if b_slice:
            header += "1" if b_l1 == 0 else "010"
        header += list_mods
        if b_slice:
            header += "0"  # no L1 modifications
        else:
            header += "1100" + marking  # weight denominators zero, no weights, reference marking
        header += "11010"  # cabac_init_idc=0, slice_qp_delta=0, disable_deblocking_filter_idc=1
        header += "1" * (-len(header) % 8)
        return (b"\x00\x00\x01" + (b"\x01" if b_slice else b"\x41") +
                int(header, 2).to_bytes(len(header) // 8, "big") + b"\x80")

    @unittest.skipUnless(UVD_IMAGE_TEST, "UVD fixture harness is supplied by CTest")
    def test_poc_wrap_uses_previous_reference_and_dpb_slides(self):
        inter = self.synthetic_main_inter
        access_units = [
            self.first_access_unit("reordered"), inter(1, 63, b_l1=0), inter(1, 31), inter(2, 62),
            inter(3, 31, b_l1=1), inter(3, 2), inter(4, 63, b_l1=0), inter(4, 34), inter(5, 2),
        ]
        words = [page for page, _ in self.decode_records(self.build_sequence(access_units))]
        self.assertEqual([page[138:140] for page in words],
                         [(poc & 0xFFFFFFFF,) * 2 for poc in (0, -1, 31, 62, 31, 66, 63, 98, 130)])
        self.assertEqual(words[4][63], 1 << 24)
        self.assertEqual(words[7][122:127], (3, 2, 1, 0, 0))
        self.assertEqual(words[8][122:127], (4, 3, 2, 1, 0))
        self.assertEqual(words[8][140:148], (98, 98, 66, 66, 62, 62, 31, 31))

    @unittest.skipUnless(UVD_IMAGE_TEST, "UVD fixture harness is supplied by CTest")
    def test_sequence_rejects_unsupported_marking_and_boundaries(self):
        idr = self.first_access_unit("reordered")
        inter = self.synthetic_main_inter
        for access_units, message in (
            ([inter(1, 6)], b"invalid or unsupported access unit 1"),
            ([idr, inter(3, 6)], b"invalid or unsupported access unit 2"),  # frame_num gap
            ([idr, inter(1, 6, list_mods="1011")], b"invalid or unsupported access unit 2"),  # long-term list op
            ([idr, inter(1, 6, marking="100110")], b"invalid or unsupported access unit 2"),  # MMCO 5
            ([idr, inter(1, 6, marking="10100101")], b"invalid or unsupported access unit 2"),  # missing ref
        ):
            result = self.build_sequence(access_units)
            self.assertEqual(result.returncode, 1, result.stderr.decode())
            self.assertIn(message, result.stderr)
        for lengths, message in (
            ((len(idr),), b"do not cover the complete stream"),
            ((len(idr), -1), b"invalid byte count for access unit 2"),
        ):
            result = self.build_sequence([idr, inter(1, 6)], lengths)
            self.assertEqual(result.returncode, 1, result.stderr.decode())
            self.assertIn(message, result.stderr)

    def padded_capture(self, vector, order=range(video.FRAMES)):
        packed = (self.directory / f"{vector}.nv12").read_bytes()
        padded = bytearray(b"\xF2" * (UVD_FRAME_BYTES * video.FRAMES))
        for slot, display_index in enumerate(order):
            source = display_index * video.FRAME_BYTES
            target = slot * UVD_FRAME_BYTES
            for row in range(video.HEIGHT + video.HEIGHT // 2):
                offset = target + row * UVD_PITCH
                if row >= video.HEIGHT:
                    offset += UVD_CHROMA_OFFSET - video.HEIGHT * UVD_PITCH
                padded[offset:offset + video.WIDTH] = packed[source:source + video.WIDTH]
                source += video.WIDTH
        return padded

    def test_decode_padded_capture(self):
        for vector in video.VECTORS:
            with self.subTest(vector=vector):
                path = self.directory / f"{vector}-linear.nv12"
                path.write_bytes(self.padded_capture(vector))
                result = self.call("check-decode", vector, path, *UVD_LAYOUT)
                self.assertEqual(result.returncode, 0, result.stderr)

        path = self.directory / "reordered-damaged-linear.nv12"
        capture = self.padded_capture("reordered")
        capture[7 * UVD_FRAME_BYTES + UVD_CHROMA_OFFSET + 89 * UVD_PITCH + 35] ^= 1
        path.write_bytes(capture)
        result = self.call("check-decode", "reordered", path, *UVD_LAYOUT)
        self.assert_rejected(result, "frame 7, Cr (17,89)")

    def test_decode_order_capture(self):
        vector = "reordered"
        manifest = self.directory / f"{vector}.json"
        original = manifest.read_text(encoding="utf-8")
        pictures = json.loads(original)
        order = [picture["display_index"] for picture in pictures]
        path = self.directory / "reordered-bitstream-order.nv12"
        path.write_bytes(self.padded_capture(vector, order))
        result = self.call("check-decode", vector, path, *UVD_LAYOUT, "--decode-order")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assert_rejected(self.call("check-decode", vector, path, *UVD_LAYOUT), "frame 1, Y (")

        pictures[1]["display_index"] = pictures[0]["display_index"]
        try:
            manifest.write_text(json.dumps(pictures), encoding="utf-8")
            self.assert_rejected(self.call("check-decode", vector, path, *UVD_LAYOUT, "--decode-order"),
                                 "display indices must include every frame exactly once")
        finally:
            manifest.write_text(original, encoding="utf-8")

    def test_decode_invalid_linear_layout_or_length(self):
        path = self.directory / "short-linear.nv12"
        path.write_bytes(self.padded_capture("intra")[:-1])
        for params, message in (
            ((319, UVD_CHROMA_OFFSET, UVD_FRAME_BYTES), "NV12 pitch"),
            ((UVD_PITCH, UVD_CHROMA_OFFSET - 1, UVD_FRAME_BYTES), "chroma offset"),
            ((UVD_PITCH, UVD_PITCH * (video.HEIGHT - 1), UVD_FRAME_BYTES), "chroma offset"),
            ((UVD_PITCH, UVD_CHROMA_OFFSET, UVD_CHROMA_OFFSET), "contain all visible chroma rows"),
            (UVD_LAYOUT[1:], "expected exactly 1769472 bytes of linear NV12"),
        ):
            with self.subTest(params=params):
                self.assert_rejected(self.call("check-decode", "intra", path, "--linear-layout", *params), message)

    def test_encode_quality_and_chroma(self):
        result = self.call("check-encode", self.directory / "reordered.h264", "--min-psnr-db", 30)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("12 H.264 frames", result.stdout)
        swapped = self.swapped_chroma(self.directory / "input.nv12", "input-swapped.nv12")
        stream = self.directory / "swapped.h264"
        stream.write_bytes(video.encode_h264(swapped, "reordered"))
        self.assert_rejected(self.call("check-encode", stream, "--min-psnr-db", 30), "PSNR below 30 dB")

    def test_encode_missing_frames(self):
        source = self.directory / "short-input.nv12"
        source.write_bytes((self.directory / "input.nv12").read_bytes()[:-video.FRAME_BYTES])
        stream = self.directory / "short.h264"
        stream.write_bytes(video.encode_h264(source, "intra"))
        self.assert_rejected(self.call("check-encode", stream, "--min-psnr-db", 30), "got 11")


if __name__ == "__main__":
    missing = [command for command in ("ffmpeg", "ffprobe") if not shutil.which(command)]
    if missing:
        print(f"Missing video reference tools: {', '.join(missing)}", file=sys.stderr)
        sys.exit(77)
    unittest.main()
