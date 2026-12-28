#!/usr/bin/env python3
"""Contract tests for WiredGram branding icon assets, CLI generator, and bilingual READMEs."""

from __future__ import annotations

import ctypes
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zlib

HERE = Path(__file__).resolve().parent
REPO_ROOT = HERE.parents[2]
GENERATOR = HERE / "generate_icons.py"

SVG_NS = "http://www.w3.org/2000/svg"
PNG_SIG = b"\x89PNG\r\n\x1a\n"

LINUX_HICOLOR_MATRIX: dict[str, int] = {
    "Telegram/Resources/art/icon16.png": 16,
    "Telegram/Resources/art/icon32.png": 32,
    "Telegram/Resources/art/icon48.png": 48,
    "Telegram/Resources/art/icon64.png": 64,
    "Telegram/Resources/art/icon128.png": 128,
    "Telegram/Resources/art/icon256.png": 256,
    "Telegram/Resources/art/icon512.png": 512,
    "Telegram/Resources/art/icon16@2x.png": 32,
    "Telegram/Resources/art/icon32@2x.png": 64,
    "Telegram/Resources/art/icon48@2x.png": 96,
    "Telegram/Resources/art/icon64@2x.png": 128,
    "Telegram/Resources/art/icon128@2x.png": 256,
    "Telegram/Resources/art/icon256@2x.png": 512,
    "Telegram/Resources/art/icon512@2x.png": 1024,
}

EXPECTED_OUTPUTS = [
    "Telegram/Resources/art/logo_256.png",
    "Telegram/Resources/art/logo_256_no_margin.png",
    *LINUX_HICOLOR_MATRIX.keys(),
    "Telegram/Resources/art/icon256.ico",
    "Telegram/Resources/art/icon_round512@2x.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon16.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon16@2x.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon32.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon32@2x.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon128.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon128@2x.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon256.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon256@2x.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon512.png",
    "Telegram/Telegram/Images.xcassets/Icon.appiconset/icon512@2x.png",
    "Telegram/Resources/icons/tray_monochrome.svg",
    "Telegram/Resources/icons/tray_monochrome_attention.svg",
    "Telegram/Resources/icons/tray_monochrome_mute.svg",
    "Telegram/Resources/icons/mac_tray_icon.png",
    "Telegram/Resources/icons/mac_tray_icon@2x.png",
    "Telegram/Resources/icons/mac_tray_icon@3x.png",
]


def run_generator(*args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(GENERATOR), *args],
        capture_output=True,
        text=True,
    )


def decode_png_bytes(data: bytes) -> tuple[int, int, int, int, bytes]:
    """Decode PNG bytes independently into (width, height, bit_depth, color_type, rgba_bytes)."""
    if data[:8] != PNG_SIG:
        raise AssertionError("Missing PNG signature")
    pos = 8
    idat = bytearray()
    width = height = bit_depth = color_type = -1
    while pos < len(data):
        length, ctype = struct.unpack(">I4s", data[pos : pos + 8])
        chunk = data[pos + 8 : pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type, comp, filt, interlace = struct.unpack(
                ">IIBBBBB", chunk
            )
            if (comp, filt, interlace) != (0, 0, 0):
                raise AssertionError(f"Unsupported PNG IHDR flags: {(comp, filt, interlace)}")
        elif ctype == b"IDAT":
            idat.extend(chunk)
        elif ctype == b"IEND":
            break
    if bit_depth != 8 or color_type != 6:
        return width, height, bit_depth, color_type, b""

    raw = zlib.decompress(bytes(idat))
    bpp = 4
    stride = width * bpp
    recon = bytearray(height * stride)
    for y in range(height):
        ftype = raw[y * (stride + 1)]
        row = raw[y * (stride + 1) + 1 : (y + 1) * (stride + 1)]
        prev = recon[(y - 1) * stride : y * stride] if y > 0 else bytes(stride)
        out = bytearray(stride)
        for i in range(stride):
            a = out[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            val = row[i]
            if ftype == 0:
                out[i] = val
            elif ftype == 1:
                out[i] = (val + a) & 0xFF
            elif ftype == 2:
                out[i] = (val + b) & 0xFF
            elif ftype == 3:
                out[i] = (val + ((a + b) >> 1)) & 0xFF
            elif ftype == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                out[i] = (val + pr) & 0xFF
            else:
                raise AssertionError(f"Unknown PNG filter type: {ftype}")
        recon[y * stride : (y + 1) * stride] = out
    return width, height, bit_depth, color_type, bytes(recon)


def decode_png(path: Path) -> tuple[int, int, int, int, bytes]:
    return decode_png_bytes(path.read_bytes())


def pixel_at(rgba: bytes, width: int, x: int, y: int) -> tuple[int, int, int, int]:
    idx = (y * width + x) * 4
    return rgba[idx], rgba[idx + 1], rgba[idx + 2], rgba[idx + 3]


def opaque_bbox(rgba: bytes, width: int, height: int, alpha_threshold: int = 1) -> tuple[int, int, int, int]:
    minx, miny, maxx, maxy = width, height, -1, -1
    for y in range(height):
        row = y * width * 4
        for x in range(width):
            if rgba[row + x * 4 + 3] >= alpha_threshold:
                if x < minx:
                    minx = x
                if x > maxx:
                    maxx = x
                if y < miny:
                    miny = y
                if y > maxy:
                    maxy = y
    if maxx < 0:
        raise AssertionError("Image is completely transparent")
    return minx, miny, maxx, maxy


def _color_distance(rgb1: tuple[int, int, int], rgb2: tuple[int, int, int]) -> float:
    return math.sqrt(sum((a - b) ** 2 for a, b in zip(rgb1, rgb2)))


def rasterize_svg_via_librsvg(svg_bytes: bytes, size: int) -> bytes:
    """Independently rasterize an SVG with librsvg + libcairo to verify visual content."""

    class Rect(ctypes.Structure):
        _fields_ = [
            ("x", ctypes.c_double),
            ("y", ctypes.c_double),
            ("width", ctypes.c_double),
            ("height", ctypes.c_double),
        ]

    librsvg = ctypes.CDLL("librsvg-2.so.2")
    libcairo = ctypes.CDLL("libcairo.so.2")
    libgobject = ctypes.CDLL("libgobject-2.0.so.0")

    librsvg.rsvg_handle_new_from_data.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p]
    librsvg.rsvg_handle_new_from_data.restype = ctypes.c_void_p
    librsvg.rsvg_handle_render_document.argtypes = [
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.POINTER(Rect),
        ctypes.c_void_p,
    ]
    librsvg.rsvg_handle_render_document.restype = ctypes.c_bool
    libcairo.cairo_image_surface_create.argtypes = [ctypes.c_int, ctypes.c_int, ctypes.c_int]
    libcairo.cairo_image_surface_create.restype = ctypes.c_void_p
    libcairo.cairo_image_surface_get_data.argtypes = [ctypes.c_void_p]
    libcairo.cairo_image_surface_get_data.restype = ctypes.c_void_p
    libcairo.cairo_image_surface_get_stride.argtypes = [ctypes.c_void_p]
    libcairo.cairo_image_surface_get_stride.restype = ctypes.c_int
    libcairo.cairo_surface_flush.argtypes = [ctypes.c_void_p]
    libcairo.cairo_create.argtypes = [ctypes.c_void_p]
    libcairo.cairo_create.restype = ctypes.c_void_p
    libcairo.cairo_destroy.argtypes = [ctypes.c_void_p]
    libcairo.cairo_surface_destroy.argtypes = [ctypes.c_void_p]
    libgobject.g_object_unref.argtypes = [ctypes.c_void_p]

    handle = librsvg.rsvg_handle_new_from_data(svg_bytes, len(svg_bytes), None)
    assert handle, "librsvg rejected SVG"
    surface = libcairo.cairo_image_surface_create(0, size, size)
    cr = libcairo.cairo_create(surface)
    try:
        rect = Rect(0.0, 0.0, float(size), float(size))
        assert librsvg.rsvg_handle_render_document(handle, cr, ctypes.byref(rect), None)
        libcairo.cairo_surface_flush(surface)
        ptr = libcairo.cairo_image_surface_get_data(surface)
        stride = libcairo.cairo_image_surface_get_stride(surface)
        raw = ctypes.string_at(ptr, stride * size)
    finally:
        libcairo.cairo_destroy(cr)
        libcairo.cairo_surface_destroy(surface)
        libgobject.g_object_unref(handle)

    out = bytearray(size * size * 4)
    for y in range(size):
        for x in range(size):
            si = y * stride + x * 4
            di = (y * size + x) * 4
            b, g, r, a = raw[si], raw[si + 1], raw[si + 2], raw[si + 3]
            if a == 0:
                out[di : di + 4] = b"\x00\x00\x00\x00"
            else:
                out[di] = min(255, (r * 255 + (a >> 1)) // a)
                out[di + 1] = min(255, (g * 255 + (a >> 1)) // a)
                out[di + 2] = min(255, (b * 255 + (a >> 1)) // a)
                out[di + 3] = a
    return bytes(out)


class GeneratorCliTests(unittest.TestCase):
    def test_generate_reproducible_and_detects_drift(self) -> None:
        with tempfile.TemporaryDirectory() as tmp1, tempfile.TemporaryDirectory() as tmp2:
            out1 = Path(tmp1)
            out2 = Path(tmp2)

            res1 = run_generator("--output-dir", str(out1))
            self.assertEqual(res1.returncode, 0, res1.stderr)

            res2 = run_generator("--output-dir", str(out2))
            self.assertEqual(res2.returncode, 0, res2.stderr)

            for rel in EXPECTED_OUTPUTS:
                p1 = out1 / rel
                p2 = out2 / rel
                self.assertTrue(p1.is_file(), f"Missing generated output: {rel}")
                self.assertEqual(
                    p1.read_bytes(),
                    p2.read_bytes(),
                    f"Non-deterministic output for {rel}",
                )

            check_ok = run_generator("--check", "--output-dir", str(out1))
            self.assertEqual(check_ok.returncode, 0, check_ok.stderr)

            target = out1 / "Telegram/Resources/art/logo_256.png"
            original = target.read_bytes()
            target.write_bytes(original[:-1] + bytes([original[-1] ^ 0xFF]))
            check_modified = run_generator("--check", "--output-dir", str(out1))
            self.assertNotEqual(check_modified.returncode, 0)

            target.unlink()
            check_missing = run_generator("--check", "--output-dir", str(out1))
            self.assertNotEqual(check_missing.returncode, 0)

    def test_committed_assets_match_generator_check(self) -> None:
        result = run_generator("--check")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


class CommittedBrandingAssetContractTests(unittest.TestCase):
    def _assert_variant_a_palette(
        self,
        rgba: bytes,
        size: int,
        label: str,
        *,
        inset_fraction: float,
    ) -> None:
        # Sample top and bottom of background gradient along center column (away from white strokes)
        pad = size * inset_fraction
        span = size - 2.0 * pad
        cx = size // 2
        top_y = int(round(pad + span * 0.14))
        bot_y = int(round(pad + span * 0.86))

        top_r, top_g, top_b, top_a = pixel_at(rgba, size, cx, top_y)
        bot_r, bot_g, bot_b, bot_a = pixel_at(rgba, size, cx, bot_y)
        self.assertEqual(top_a, 255, f"{label}: top gradient pixel must be opaque")
        self.assertEqual(bot_a, 255, f"{label}: bottom gradient pixel must be opaque")

        # Expected linear interpolation of #87D6A5 (135,214,165) -> #66C28B (102,194,139)
        expected_top = (130, 211, 161)
        expected_bot = (107, 197, 143)
        self.assertLess(
            _color_distance((top_r, top_g, top_b), expected_top),
            12.0,
            f"{label}: top color {(top_r, top_g, top_b)} not pastel-mint #87D6A5 gradient",
        )
        self.assertLess(
            _color_distance((bot_r, bot_g, bot_b), expected_bot),
            12.0,
            f"{label}: bottom color {(bot_r, bot_g, bot_b)} not pastel-mint #66C28B gradient",
        )
        self.assertGreater(top_g, bot_g, f"{label}: gradient must flow lighter top -> deeper bottom")
        self.assertGreater(top_g, top_b, f"{label}: green must dominate over blue (not Telegram blue)")

        # Verify crisp white ワ/ foreground strokes exist inside the icon
        white_pixels = 0
        for y in range(int(pad + span * 0.25), int(pad + span * 0.75)):
            for x in range(int(pad + span * 0.18), int(pad + span * 0.82)):
                r, g, b, a = pixel_at(rgba, size, x, y)
                if a == 255 and r >= 245 and g >= 245 and b >= 245:
                    white_pixels += 1
        self.assertGreater(
            white_pixels,
            max(4, (size * size) // 500),
            f"{label}: missing bright white ワ/ foreground glyph strokes",
        )

    def test_canonical_masters_match_variant_a_spec(self) -> None:
        icon_root = ET.fromstring((HERE / "icon.svg").read_text(encoding="utf-8"))
        self.assertEqual(icon_root.get("viewBox"), "0 0 512 512")
        stops = icon_root.findall(f".//{{{SVG_NS}}}stop")
        self.assertEqual([s.get("stop-color") for s in stops], ["#87D6A5", "#66C28B"])
        rect = icon_root.find(f"{{{SVG_NS}}}rect")
        self.assertIsNotNone(rect)
        self.assertEqual(rect.get("rx"), "112")
        paths = icon_root.findall(f".//{{{SVG_NS}}}path")
        self.assertEqual(len(paths), 3)

        mono_root = ET.fromstring((HERE / "icon-mono.svg").read_text(encoding="utf-8"))
        self.assertEqual(mono_root.get("viewBox"), "0 0 512 512")
        mono_paths = mono_root.findall(f".//{{{SVG_NS}}}path")
        self.assertEqual(len(mono_paths), 3)

    def test_embedded_logos_framing_and_palette(self) -> None:
        padded_path = REPO_ROOT / "Telegram/Resources/art/logo_256.png"
        w, h, bd, ct, rgba = decode_png(padded_path)
        self.assertEqual((w, h, bd, ct), (256, 256, 8, 6))
        self.assertEqual(pixel_at(rgba, w, 0, 0)[3], 0, "logo_256.png corners must be transparent")
        minx, miny, maxx, maxy = opaque_bbox(rgba, w, h)
        margin_ratio = minx / w
        self.assertAlmostEqual(margin_ratio, 0.04, delta=0.01)
        self.assertEqual((minx, miny, maxx, maxy), (10, 10, 245, 245))
        self._assert_variant_a_palette(rgba, 256, "logo_256.png", inset_fraction=0.04)

        flush_path = REPO_ROOT / "Telegram/Resources/art/logo_256_no_margin.png"
        fw, fh, fbd, fct, frgba = decode_png(flush_path)
        self.assertEqual((fw, fh, fbd, fct), (256, 256, 8, 6))
        self.assertEqual(
            pixel_at(frgba, fw, 0, 0)[3],
            0,
            "logo_256_no_margin.png rounded corners must remain transparent",
        )
        self.assertEqual(
            opaque_bbox(frgba, fw, fh),
            (0, 0, 255, 255),
            "logo_256_no_margin.png must extend flush to all four edges",
        )
        self._assert_variant_a_palette(frgba, 256, "logo_256_no_margin.png", inset_fraction=0.0)

    def test_linux_hicolor_png_matrix(self) -> None:
        self.assertEqual(len(LINUX_HICOLOR_MATRIX), 14)
        for rel, expected_size in LINUX_HICOLOR_MATRIX.items():
            with self.subTest(asset=rel):
                w, h, bd, ct, rgba = decode_png(REPO_ROOT / rel)
                self.assertEqual((w, h, bd, ct), (expected_size, expected_size, 8, 6))
                self.assertEqual(pixel_at(rgba, w, 0, 0)[3], 0)
                minx, miny, maxx, maxy = opaque_bbox(rgba, w, h)
                if expected_size >= 64:
                    self.assertAlmostEqual(minx / w, 0.04, delta=0.015)
                    self.assertAlmostEqual((w - 1 - maxx) / w, 0.04, delta=0.015)
                    self._assert_variant_a_palette(rgba, expected_size, rel, inset_fraction=0.04)
                else:
                    # Verify green dominance even at small launcher sizes
                    r, g, b, a = pixel_at(rgba, w, w // 2, max(1, w // 6))
                    self.assertGreater(a, 128)
                    self.assertGreater(g, b)

    def test_windows_ico_five_frame_table_and_palette(self) -> None:
        ico_bytes = (REPO_ROOT / "Telegram/Resources/art/icon256.ico").read_bytes()
        reserved, itype, count = struct.unpack("<HHH", ico_bytes[:6])
        self.assertEqual((reserved, itype, count), (0, 1, 5))

        expected_sizes = [16, 24, 32, 48, 256]
        seen_sizes: list[int] = []
        for idx in range(count):
            entry = ico_bytes[6 + idx * 16 : 6 + (idx + 1) * 16]
            bw, bh, colors, res, planes, bpp, size, offset = struct.unpack("<BBBBHHII", entry)
            w = bw or 256
            h = bh or 256
            seen_sizes.append(w)
            self.assertEqual((w, h, colors, res, planes, bpp), (w, w, 0, 0, 1, 32))
            blob = ico_bytes[offset : offset + size]
            self.assertEqual(len(blob), size)

            if w == 256:
                pw, ph, pbd, pct, prgba = decode_png_bytes(blob)
                self.assertEqual((pw, ph, pbd, pct), (256, 256, 8, 6))
                self._assert_variant_a_palette(prgba, 256, "icon256.ico[256]", inset_fraction=0.04)
            else:
                hdr_size, dib_w, dib_h, dib_planes, dib_bpp, comp = struct.unpack("<IiiHHI", blob[:20])
                self.assertEqual((hdr_size, dib_w, dib_h, dib_planes, dib_bpp, comp), (40, w, w * 2, 1, 32, 0))
                and_stride = ((w + 31) // 32) * 4
                self.assertEqual(len(blob), 40 + w * w * 4 + and_stride * w)
                # Check green dominance near top-center of DIB (bottom-up BGRA)
                src_y = w - 1 - max(1, w // 6)
                pi = 40 + (src_y * w + (w // 2)) * 4
                b, g, r, a = blob[pi], blob[pi + 1], blob[pi + 2], blob[pi + 3]
                self.assertGreater(a, 128)
                self.assertGreater(g, b)
        self.assertEqual(seen_sizes, expected_sizes)

    def test_macos_appiconset_catalog_and_hig_inset(self) -> None:
        catalog_dir = REPO_ROOT / "Telegram/Telegram/Images.xcassets/Icon.appiconset"
        manifest = json.loads((catalog_dir / "Contents.json").read_text(encoding="utf-8"))
        images = manifest["images"]
        self.assertEqual(len(images), 10)

        for entry in images:
            filename = entry["filename"]
            base_pt = int(entry["size"].split("x")[0])
            scale = int(entry["scale"].rstrip("x"))
            expected_px = base_pt * scale
            with self.subTest(asset=filename, expected_px=expected_px):
                w, h, bd, ct, rgba = decode_png(catalog_dir / filename)
                self.assertEqual((w, h, bd, ct), (expected_px, expected_px, 8, 6))
                self.assertEqual(pixel_at(rgba, w, 0, 0)[3], 0)
                minx, miny, maxx, maxy = opaque_bbox(rgba, w, h)
                if expected_px >= 64:
                    margin_ratio = minx / w
                    self.assertAlmostEqual(margin_ratio, 0.086, delta=0.015)
                    self.assertGreater(
                        margin_ratio,
                        0.06,
                        f"{filename}: macOS HIG inset must be larger than ~4% Linux margin",
                    )
                    self._assert_variant_a_palette(rgba, expected_px, filename, inset_fraction=0.086)
                else:
                    r, g, b, a = pixel_at(rgba, w, w // 2, max(2, int(round(w * 0.22))))
                    self.assertGreater(a, 128)
                    self.assertGreater(g, b)

    def test_macos_circular_icon_geometry_and_palette(self) -> None:
        round_path = REPO_ROOT / "Telegram/Resources/art/icon_round512@2x.png"
        w, h, bd, ct, rgba = decode_png(round_path)
        self.assertEqual((w, h, bd, ct), (1024, 1024, 8, 6))
        minx, miny, maxx, maxy = opaque_bbox(rgba, w, h)
        self.assertAlmostEqual(minx / w, 0.049, delta=0.01)
        self.assertEqual((minx, miny, maxx, maxy), (50, 50, 973, 973))

        # A squircle with rx=112 at 50px inset would be opaque at (140, 140),
        # whereas a circle of radius 462 centered at (512, 512) has distance ~526 > 462 -> transparent!
        self.assertEqual(
            pixel_at(rgba, w, 140, 140)[3],
            0,
            "icon_round512@2x.png must be circular, not a squircle",
        )
        # Cardinal edge inside radius 462 must be opaque
        self.assertEqual(pixel_at(rgba, w, 512, 60)[3], 255)
        self.assertEqual(pixel_at(rgba, w, 60, 512)[3], 255)
        self._assert_variant_a_palette(rgba, 1024, "icon_round512@2x.png", inset_fraction=50.0 / 1024.0)

    def test_symbolic_monochrome_tray_svgs(self) -> None:
        specs = [
            ("Telegram/Resources/icons/tray_monochrome.svg", None, None),
            ("Telegram/Resources/icons/tray_monochrome_attention.svg", "#f23c34", "error"),
            ("Telegram/Resources/icons/tray_monochrome_mute.svg", "#888888", None),
        ]
        for rel, dot_fill, dot_class in specs:
            with self.subTest(asset=rel):
                svg_bytes = (REPO_ROOT / rel).read_bytes()
                root = ET.fromstring(svg_bytes)
                self.assertEqual(root.get("viewBox"), "0 0 16 16")
                self.assertEqual(root.get("width"), "16px")
                self.assertEqual(root.get("height"), "16px")

                # Verify foreground ワ/ paths use #FFFFFF fill (symbolic theme compatible)
                group = root.find(f"{{{SVG_NS}}}g")
                self.assertIsNotNone(group)
                self.assertEqual(group.get("fill"), "#FFFFFF")
                paths = group.findall(f"{{{SVG_NS}}}path")
                self.assertEqual(len(paths), 3, "Symbolic tray icon must contain the 3 ワ/ strokes")

                circles = root.findall(f".//{{{SVG_NS}}}circle")
                if dot_fill is None:
                    self.assertEqual(len(circles), 0)
                else:
                    self.assertEqual(len(circles), 1)
                    circle = circles[0]
                    self.assertEqual(circle.get("fill"), dot_fill)
                    self.assertEqual(circle.get("class"), dot_class)
                    self.assertEqual(circle.get("cx"), "3.9")
                    self.assertEqual(circle.get("cy"), "12.7")
                    self.assertEqual(circle.get("r"), "2.2")

                # Rasterize at 64x64 to verify visible white foreground on transparent background
                rgba = rasterize_svg_via_librsvg(svg_bytes, 64)
                self.assertEqual(pixel_at(rgba, 64, 0, 0)[3], 0)
                white_count = sum(
                    1
                    for y in range(64)
                    for x in range(64)
                    if (px := pixel_at(rgba, 64, x, y))[3] > 200
                    and px[0] >= 245
                    and px[1] >= 245
                    and px[2] >= 245
                )
                self.assertGreater(white_count, 200)
                if dot_fill == "#f23c34":
                    dr, dg, db, da = pixel_at(rgba, 64, int(3.9 * 4), int(12.7 * 4))
                    self.assertEqual(da, 255)
                    self.assertGreater(dr, 220)
                    self.assertLess(dg, 80)
                elif dot_fill == "#888888":
                    dr, dg, db, da = pixel_at(rgba, 64, int(3.9 * 4), int(12.7 * 4))
                    self.assertEqual(da, 255)
                    self.assertTrue(120 <= dr <= 150 and dr == dg == db)

    def test_macos_template_tray_luminance_mask_polarity(self) -> None:
        scales = [
            ("Telegram/Resources/icons/mac_tray_icon.png", 22),
            ("Telegram/Resources/icons/mac_tray_icon@2x.png", 44),
            ("Telegram/Resources/icons/mac_tray_icon@3x.png", 66),
        ]
        for rel, expected_size in scales:
            with self.subTest(asset=rel, size=expected_size):
                w, h, bd, ct, rgba = decode_png(REPO_ROOT / rel)
                self.assertEqual((w, h, bd, ct), (expected_size, expected_size, 8, 6))

                # Corners must be opaque black (#000000, alpha=255)
                for cx, cy in ((0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)):
                    self.assertEqual(
                        pixel_at(rgba, w, cx, cy),
                        (0, 0, 0, 255),
                        f"{rel}: corner {(cx, cy)} must be opaque black",
                    )

                bright_pixels = 0
                dark_pixels = 0
                for y in range(h):
                    for x in range(w):
                        r, g, b, a = pixel_at(rgba, w, x, y)
                        self.assertEqual(a, 255, f"{rel}: luminance mask must be fully opaque")
                        self.assertEqual((r, g), (g, b), f"{rel}: luminance mask must be grayscale")
                        if r >= 240:
                            bright_pixels += 1
                        elif r == 0:
                            dark_pixels += 1

                self.assertGreater(
                    bright_pixels,
                    (expected_size * expected_size) // 25,
                    f"{rel}: missing bright #FFFFFF foreground ワ/ silhouette",
                )
                self.assertGreater(
                    dark_pixels,
                    (expected_size * expected_size) // 2,
                    f"{rel}: background must be majority opaque black #000000",
                )


README_FILES = ("README.md", "README_RU.md")
FORBIDDEN_BADGE_PATTERNS = (
    "shields.io",
    "badge.fury.io",
    "/badge.svg",
    "/workflows/",
    "depot.dev",
    "preview.png",
)


class ReadmeDocumentationContractTests(unittest.TestCase):
    def _read_readme(self, name: str) -> str:
        path = REPO_ROOT / name
        self.assertTrue(path.is_file(), f"Missing documentation file: {name}")
        raw = path.read_bytes()
        self.assertFalse(
            raw.startswith(b"\xef\xbb\xbf"),
            f"{name} must be UTF-8 without BOM",
        )
        self.assertNotIn(b"\r\n", raw, f"{name} must use LF line endings")
        try:
            return raw.decode("utf-8")
        except UnicodeDecodeError as exc:
            self.fail(f"{name} is not valid UTF-8: {exc}")

    def test_readmes_utf8_without_bom_hero_logo_and_bidirectional_switcher(self) -> None:
        for name in README_FILES:
            with self.subTest(readme=name):
                text = self._read_readme(name)

                # Hero logo must appear before the H1 heading and reference the 256px logo at 112x112
                h1_match = re.search(r"^# WiredGram\s*$", text, re.MULTILINE)
                self.assertIsNotNone(h1_match, f"{name}: missing '# WiredGram' heading")
                preamble = text[: h1_match.start()]
                self.assertRegex(
                    preamble,
                    r'<p\s+align="center">',
                    f"{name}: hero logo must be centered before '# WiredGram'",
                )
                img_match = re.search(r"<img\s+([^>]+)/?>", preamble)
                self.assertIsNotNone(img_match, f"{name}: missing hero <img> before '# WiredGram'")
                attrs = img_match.group(1)
                self.assertRegex(attrs, r'src="Telegram/Resources/art/logo_256\.png"')
                self.assertRegex(attrs, r'width="112"')
                self.assertRegex(attrs, r'height="112"')
                self.assertRegex(attrs, r'alt="[^"]+"')

                # Top-of-page bidirectional language switcher before the first H2 section
                h2_match = re.search(r"^##\s+", text, re.MULTILINE)
                top_block = text[h1_match.end() : h2_match.start() if h2_match else len(text)]
                self.assertIn(
                    "[English](README.md) · [Русский](README_RU.md)",
                    top_block,
                    f"{name}: missing top-of-page bidirectional language switcher",
                )

                # Zero external badges or screenshot banners
                lower = text.lower()
                for forbidden in FORBIDDEN_BADGE_PATTERNS:
                    self.assertNotIn(
                        forbidden,
                        lower,
                        f"{name}: forbidden external badge/banner pattern '{forbidden}' found",
                    )
                self.assertIsNone(
                    re.search(r"!\[[^\]]*\]\(\s*https?://", text, re.IGNORECASE),
                    f"{name}: external markdown image/badge URLs are forbidden",
                )
                self.assertIsNone(
                    re.search(r'<img[^>]+src=["\']https?://', text, re.IGNORECASE),
                    f"{name}: external HTML image/badge URLs are forbidden",
                )

    @staticmethod
    def _strip_fenced_code(text: str) -> str:
        return re.sub(r"```.*?```", "", text, flags=re.DOTALL)

    def _extract_h2_sections(self, text: str) -> list[tuple[str, str]]:
        cleaned = self._strip_fenced_code(text)
        matches = list(re.finditer(r"^##\s+(.+?)\s*$", cleaned, re.MULTILINE))
        sections: list[tuple[str, str]] = []
        for idx, match in enumerate(matches):
            start = match.end()
            end = matches[idx + 1].start() if idx + 1 < len(matches) else len(cleaned)
            sections.append((match.group(1), cleaned[start:end]))
        return sections

    def test_readmes_section_parity_capabilities_platforms_and_build_instructions(self) -> None:
        en_text = self._read_readme("README.md")
        ru_text = self._read_readme("README_RU.md")

        en_sections = self._extract_h2_sections(en_text)
        ru_sections = self._extract_h2_sections(ru_text)
        self.assertEqual(
            len(en_sections),
            6,
            f"README.md must have 6 H2 sections matching Inugram Minimal layout, got {[h for h, _ in en_sections]}",
        )
        self.assertEqual(
            len(en_sections),
            len(ru_sections),
            f"Section count mismatch between EN ({[h for h, _ in en_sections]}) and RU ({[h for h, _ in ru_sections]})",
        )

        # Canonical GLOSSARY.md terms and 7 inline capability bullets in the primary goals section
        canonical_terms = (
            "WiredGram",
            "Material You Theme",
            "Ghost Mode",
            "Message Archive",
            "Local Premium",
            "Registration Date Estimate",
            "Hidden Participant",
            "Icon Pack",
            "tdata",
            "Solar",
            "3/6",
        )
        for name, text, sections in (
            ("README.md", en_text, en_sections),
            ("README_RU.md", ru_text, ru_sections),
        ):
            with self.subTest(readme=name):
                goals_bullets = re.findall(r"^- .+$", sections[0][1], re.MULTILINE)
                self.assertEqual(
                    len(goals_bullets),
                    7,
                    f"{name}: primary goals must list all 7 inline WiredGram capabilities",
                )
                for term in canonical_terms:
                    self.assertIn(
                        term,
                        text,
                        f"{name}: missing canonical capability/glossary term '{term}'",
                    )

                # Platforms table: Linux primary, Windows supported, macOS supported
                platforms_body = sections[2][1]
                self.assertRegex(
                    platforms_body,
                    r"\|\s*\*\*Linux\*\*\s*\|\s*(primary|основная)\s*\|",
                    f"{name}: missing Linux primary row in platforms table",
                )
                self.assertRegex(
                    platforms_body,
                    r"\|\s*\*\*Windows\*\*\s*\|\s*(supported|поддерживается)\s*\|",
                    f"{name}: missing Windows supported row in platforms table",
                )
                self.assertRegex(
                    platforms_body,
                    r"\|\s*\*\*macOS\*\*\s*\|\s*(supported|поддерживается)\s*\|",
                    f"{name}: missing macOS supported row in platforms table",
                )

                # Building section: recursive clone + upstream build doc links
                self.assertIn(
                    "git clone --recursive https://github.com/batyka2001/tdesktop.git",
                    text,
                    f"{name}: missing recursive clone command for batyka2001/tdesktop",
                )
                self.assertIn(
                    "https://github.com/telegramdesktop/tdesktop#build-instructions",
                    text,
                    f"{name}: missing upstream Telegram Desktop build instructions link",
                )
                for doc_link in (
                    "docs/building-linux.md",
                    "docs/building-win.md",
                    "docs/building-mac.md",
                ):
                    self.assertIn(
                        doc_link,
                        text,
                        f"{name}: missing local upstream build doc link '{doc_link}'",
                    )

    @staticmethod
    def _extract_local_relative_targets(text: str) -> list[str]:
        cleaned = ReadmeDocumentationContractTests._strip_fenced_code(text)
        targets: list[str] = []
        for match in re.finditer(r"\[[^\]]+\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)", cleaned):
            targets.append(match.group(1))
        for match in re.finditer(r'<img[^>]+src=["\']([^"\']+)["\']', cleaned, re.IGNORECASE):
            targets.append(match.group(1))
        local: list[str] = []
        for raw in targets:
            if raw.startswith(("http://", "https://", "mailto:", "#")):
                continue
            local.append(raw.split("#", 1)[0])
        return local

    def test_readmes_mandatory_attributions_ai_disclosure_and_local_links(self) -> None:
        required_urls = (
            "https://github.com/telegramdesktop/tdesktop",
            "https://github.com/teidesu/inugram",
            "https://github.com/kukuruzka165/materialgram",
            "https://github.com/metawka/exDesktop",
            "https://t.me/r4in80w",
            "https://github.com/480-Design/Solar-Icon-Set",
            "https://creativecommons.org/licenses/by/4.0/",
        )
        forbidden_exdesktop_services = (
            "exdesktop.xyz",
            "t.me/exdesktop",
        )

        for name in README_FILES:
            with self.subTest(readme=name):
                text = self._read_readme(name)
                sections = self._extract_h2_sections(text)
                ack_body = sections[4][1]
                license_body = sections[5][1]

                for url in required_urls:
                    self.assertIn(url, text, f"{name}: missing mandatory canonical URL '{url}'")

                # Attribution bullets & explicit license notices in acknowledgements
                self.assertRegex(
                    ack_body,
                    r"Telegram Desktop.*GPL-3\.0.*OpenSSL",
                    f"{name}: Telegram Desktop attribution must state GPL-3.0 + OpenSSL",
                )
                self.assertRegex(
                    ack_body,
                    r"Inugram.*https://github\.com/teidesu/inugram.*MIT",
                    f"{name}: Inugram attribution must include canonical URL and MIT license",
                )
                self.assertRegex(
                    ack_body,
                    r"materialgram.*https://github\.com/kukuruzka165/materialgram.*GPL-3\.0",
                    f"{name}: materialgram attribution must include canonical URL and GPL-3.0 license",
                )
                self.assertRegex(
                    ack_body,
                    r"exDesktop.*https://github\.com/metawka/exDesktop.*GPL-3\.0.*Section 7",
                    f"{name}: exDesktop attribution must include canonical URL, GPL-3.0, and Section 7 Additional Terms",
                )
                self.assertRegex(
                    ack_body.lower(),
                    r"(no exdesktop branding or services|без брендинга и сервисов exdesktop)",
                    f"{name}: exDesktop Section 7 compliance must explicitly state zero exDesktop branding/services",
                )
                for forbidden_url in forbidden_exdesktop_services:
                    self.assertNotIn(
                        forbidden_url,
                        text.lower(),
                        f"{name}: must not link exDesktop external service '{forbidden_url}'",
                    )
                self.assertRegex(
                    ack_body,
                    r"Solar.*@r4in80w.*480 Design.*CC BY 4\.0",
                    f"{name}: Solar Icon Pack attribution must credit @r4in80w / 480 Design under CC BY 4.0",
                )

                # AI-assisted development disclosure
                self.assertRegex(
                    ack_body,
                    r"AI-assisted.*LLM|AI.*LLM.*AI-assisted",
                    f"{name}: missing AI-assisted development disclosure",
                )

                # License section references GPL-3.0 + OpenSSL + LICENSE + LEGAL + CC BY 4.0
                self.assertIn("GNU General Public License v3.0", license_body)
                self.assertIn("OpenSSL", license_body)
                self.assertIn("[LICENSE](LICENSE)", license_body)
                self.assertIn("[LEGAL](LEGAL)", license_body)
                self.assertIn("CC BY 4.0", license_body)

                # Every local relative link/image resolves to an existing file in the repo
                local_targets = self._extract_local_relative_targets(text)
                for mandatory_local in (
                    "Telegram/Resources/art/logo_256.png",
                    "README.md",
                    "README_RU.md",
                    "LICENSE",
                    "LEGAL",
                ):
                    self.assertIn(
                        mandatory_local,
                        local_targets,
                        f"{name}: missing mandatory local relative target '{mandatory_local}'",
                    )
                for rel in local_targets:
                    resolved = (REPO_ROOT / rel).resolve()
                    self.assertTrue(
                        resolved.is_file() and REPO_ROOT in resolved.parents,
                        f"{name}: broken or out-of-repo local relative link '{rel}'",
                    )

    @staticmethod
    def _parse_glossary_avoid_terms() -> list[str]:
        glossary_text = (REPO_ROOT / "GLOSSARY.md").read_text(encoding="utf-8")
        terms: list[str] = []
        for match in re.finditer(r"^_Avoid_:\s*(.+?)\s*$", glossary_text, re.MULTILINE):
            for raw in match.group(1).split(","):
                term = raw.strip()
                if term:
                    terms.append(term)
        return terms

    @staticmethod
    def _find_forbidden_terms(text: str, avoid_terms: list[str]) -> list[str]:
        found: list[str] = []
        for term in avoid_terms:
            pattern = re.compile(rf"(?<!\w){re.escape(term)}(?!\w)", re.IGNORECASE)
            if pattern.search(text):
                found.append(term)
        return found

    def test_readmes_contain_zero_forbidden_glossary_avoid_terms(self) -> None:
        avoid_terms = self._parse_glossary_avoid_terms()
        self.assertGreaterEqual(
            len(avoid_terms),
            15,
            f"Expected full GLOSSARY.md _Avoid_ list, parsed only {avoid_terms}",
        )
        # Sanity-check detector sensitivity & word boundaries
        self.assertEqual(
            self._find_forbidden_terms("Ghost Mode uses modern UI", avoid_terms),
            [],
        )
        self.assertEqual(
            self._find_forbidden_terms("A patchset mod with Fake Premium", avoid_terms),
            ["patchset", "mod", "fake premium"],
        )

        for name in README_FILES:
            with self.subTest(readme=name):
                text = self._read_readme(name)
                found = self._find_forbidden_terms(text, avoid_terms)
                self.assertEqual(
                    found,
                    [],
                    f"{name}: contains forbidden GLOSSARY.md _Avoid_ term(s): {found}",
                )


if __name__ == "__main__":
    unittest.main()
