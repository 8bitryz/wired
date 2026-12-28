#!/usr/bin/env python3
"""Deterministic generator for all WiredGram cross-platform app and tray icons."""

from __future__ import annotations

import argparse
import ctypes
import math
from pathlib import Path
import re
import struct
import sys
import xml.etree.ElementTree as ET
import zlib

HERE = Path(__file__).resolve().parent
DEFAULT_REPO_ROOT = HERE.parents[2]

STANDARD_INSET = 0.04
NO_MARGIN_INSET = 0.0
MACOS_HIG_INSET = 0.086
MACOS_ROUND_INSET = 50.0 / 1024.0

TRAY_SVG_SCALE = 0.036
TRAY_SVG_TX = -1.108
TRAY_SVG_TY = -2.088

CAIRO_FORMAT_ARGB32 = 0
SVG_NS = "http://www.w3.org/2000/svg"
ET.register_namespace("", SVG_NS)


class _RsvgRectangle(ctypes.Structure):
    _fields_ = [
        ("x", ctypes.c_double),
        ("y", ctypes.c_double),
        ("width", ctypes.c_double),
        ("height", ctypes.c_double),
    ]


class _SvgRenderer:
    def __init__(self) -> None:
        self._librsvg = ctypes.CDLL("librsvg-2.so.2")
        self._libcairo = ctypes.CDLL("libcairo.so.2")
        self._libgobject = ctypes.CDLL("libgobject-2.0.so.0")

        self._librsvg.rsvg_handle_new_from_data.argtypes = [
            ctypes.c_char_p,
            ctypes.c_size_t,
            ctypes.c_void_p,
        ]
        self._librsvg.rsvg_handle_new_from_data.restype = ctypes.c_void_p
        self._librsvg.rsvg_handle_render_document.argtypes = [
            ctypes.c_void_p,
            ctypes.c_void_p,
            ctypes.POINTER(_RsvgRectangle),
            ctypes.c_void_p,
        ]
        self._librsvg.rsvg_handle_render_document.restype = ctypes.c_bool

        self._libcairo.cairo_image_surface_create.argtypes = [
            ctypes.c_int,
            ctypes.c_int,
            ctypes.c_int,
        ]
        self._libcairo.cairo_image_surface_create.restype = ctypes.c_void_p
        self._libcairo.cairo_image_surface_get_data.argtypes = [ctypes.c_void_p]
        self._libcairo.cairo_image_surface_get_data.restype = ctypes.c_void_p
        self._libcairo.cairo_image_surface_get_stride.argtypes = [ctypes.c_void_p]
        self._libcairo.cairo_image_surface_get_stride.restype = ctypes.c_int
        self._libcairo.cairo_surface_flush.argtypes = [ctypes.c_void_p]
        self._libcairo.cairo_create.argtypes = [ctypes.c_void_p]
        self._libcairo.cairo_create.restype = ctypes.c_void_p
        self._libcairo.cairo_set_source_rgb.argtypes = [
            ctypes.c_void_p,
            ctypes.c_double,
            ctypes.c_double,
            ctypes.c_double,
        ]
        self._libcairo.cairo_paint.argtypes = [ctypes.c_void_p]
        self._libcairo.cairo_destroy.argtypes = [ctypes.c_void_p]
        self._libcairo.cairo_surface_destroy.argtypes = [ctypes.c_void_p]
        self._libgobject.g_object_unref.argtypes = [ctypes.c_void_p]

    def render_rgba(
        self,
        svg_bytes: bytes,
        size: int,
        *,
        inset_fraction: float = 0.0,
        opaque_black_bg: bool = False,
    ) -> bytes:
        handle = self._librsvg.rsvg_handle_new_from_data(svg_bytes, len(svg_bytes), None)
        if not handle:
            raise RuntimeError("librsvg failed to parse SVG data")
        surface = self._libcairo.cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size)
        cr = self._libcairo.cairo_create(surface)
        try:
            if opaque_black_bg:
                self._libcairo.cairo_set_source_rgb(cr, 0.0, 0.0, 0.0)
                self._libcairo.cairo_paint(cr)

            pad = size * inset_fraction
            span = size - 2.0 * pad
            viewport = _RsvgRectangle(pad, pad, span, span)
            ok = self._librsvg.rsvg_handle_render_document(
                handle,
                cr,
                ctypes.byref(viewport),
                None,
            )
            if not ok:
                raise RuntimeError("librsvg failed to render SVG document")

            self._libcairo.cairo_surface_flush(surface)
            data_ptr = self._libcairo.cairo_image_surface_get_data(surface)
            stride = self._libcairo.cairo_image_surface_get_stride(surface)
            raw = ctypes.string_at(data_ptr, stride * size)
        finally:
            self._libcairo.cairo_destroy(cr)
            self._libcairo.cairo_surface_destroy(surface)
            self._libgobject.g_object_unref(handle)

        out = bytearray(size * size * 4)
        for y in range(size):
            row_off = y * stride
            dst_off = y * size * 4
            for x in range(size):
                si = row_off + x * 4
                di = dst_off + x * 4
                b = raw[si]
                g = raw[si + 1]
                r = raw[si + 2]
                a = raw[si + 3]
                if opaque_black_bg:
                    lum = max(r, g, b)
                    out[di] = lum
                    out[di + 1] = lum
                    out[di + 2] = lum
                    out[di + 3] = 255
                elif a == 0:
                    out[di] = 0
                    out[di + 1] = 0
                    out[di + 2] = 0
                    out[di + 3] = 0
                elif a == 255:
                    out[di] = r
                    out[di + 1] = g
                    out[di + 2] = b
                    out[di + 3] = 255
                else:
                    out[di] = min(255, (r * 255 + (a >> 1)) // a)
                    out[di + 1] = min(255, (g * 255 + (a >> 1)) // a)
                    out[di + 2] = min(255, (b * 255 + (a >> 1)) // a)
                    out[di + 3] = a
        return bytes(out)


def _png_chunk(chunk_type: bytes, data: bytes) -> bytes:
    crc = zlib.crc32(chunk_type + data) & 0xFFFFFFFF
    return struct.pack(">I", len(data)) + chunk_type + data + struct.pack(">I", crc)


def encode_rgba_png(width: int, height: int, rgba: bytes) -> bytes:
    stride = width * 4
    scanlines = bytearray()
    for y in range(height):
        scanlines.append(0)
        start = y * stride
        scanlines.extend(rgba[start : start + stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(scanlines), level=9)
    return (
        b"\x89PNG\r\n\x1a\n"
        + _png_chunk(b"IHDR", ihdr)
        + _png_chunk(b"IDAT", idat)
        + _png_chunk(b"IEND", b"")
    )


def _encode_ico_dib_frame(size: int, rgba: bytes) -> bytes:
    and_row_stride = ((size + 31) // 32) * 4
    and_mask = bytearray(and_row_stride * size)
    xor_data = bytearray(size * size * 4)

    for y in range(size):
        src_y = size - 1 - y
        for x in range(size):
            si = (src_y * size + x) * 4
            di = (y * size + x) * 4
            r, g, b, a = rgba[si], rgba[si + 1], rgba[si + 2], rgba[si + 3]
            xor_data[di] = b
            xor_data[di + 1] = g
            xor_data[di + 2] = r
            xor_data[di + 3] = a
            if a == 0:
                and_mask[y * and_row_stride + (x >> 3)] |= 1 << (7 - (x & 7))

    header = struct.pack(
        "<IiiHHIIiiII",
        40,
        size,
        size * 2,
        1,
        32,
        0,
        len(xor_data) + len(and_mask),
        0,
        0,
        0,
        0,
    )
    return header + bytes(xor_data) + bytes(and_mask)


def encode_windows_ico(frames: list[tuple[int, bytes, bool]]) -> bytes:
    """Build a multi-frame 32bpp RGBA ICO from (size, rgba_bytes, use_png)."""
    payloads: list[tuple[int, bytes]] = []
    for size, rgba, use_png in frames:
        if use_png:
            payloads.append((size, encode_rgba_png(size, size, rgba)))
        else:
            payloads.append((size, _encode_ico_dib_frame(size, rgba)))

    header = struct.pack("<HHH", 0, 1, len(payloads))
    directory = bytearray()
    offset = 6 + 16 * len(payloads)
    for size, blob in payloads:
        dim = 0 if size >= 256 else size
        directory.extend(
            struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(blob), offset)
        )
        offset += len(blob)
    return header + bytes(directory) + b"".join(blob for _, blob in payloads)


def _derive_round_svg(icon_svg_bytes: bytes) -> bytes:
    root = ET.fromstring(icon_svg_bytes)
    rect = root.find(f"{{{SVG_NS}}}rect")
    if rect is None:
        raise RuntimeError("Canonical icon.svg is missing background <rect>")
    rect.set("rx", "256")
    return ET.tostring(root, encoding="utf-8")


def _derive_white_mono_svg(mono_svg_bytes: bytes) -> bytes:
    root = ET.fromstring(mono_svg_bytes)
    for elem in root.iter():
        if elem.get("stroke") == "#000000":
            elem.set("stroke", "#FFFFFF")
    return ET.tostring(root, encoding="utf-8")


_TOKEN_RE = re.compile(r"[MLC]|[-+]?(?:\d+\.?\d*|\.\d+)")


def _sample_svg_path(d: str, curve_steps: int = 28) -> list[tuple[float, float]]:
    tokens = _TOKEN_RE.findall(d)
    pts: list[tuple[float, float]] = []
    idx = 0
    cmd = ""
    cx = cy = 0.0
    while idx < len(tokens):
        tok = tokens[idx]
        if tok in ("M", "L", "C"):
            cmd = tok
            idx += 1
        if cmd == "M":
            cx, cy = float(tokens[idx]), float(tokens[idx + 1])
            idx += 2
            pts.append((cx, cy))
            cmd = "L"
        elif cmd == "L":
            nx, ny = float(tokens[idx]), float(tokens[idx + 1])
            idx += 2
            if not pts or math.hypot(nx - cx, ny - cy) > 1e-6:
                pts.append((nx, ny))
            cx, cy = nx, ny
        elif cmd == "C":
            x1, y1 = float(tokens[idx]), float(tokens[idx + 1])
            x2, y2 = float(tokens[idx + 2]), float(tokens[idx + 3])
            x3, y3 = float(tokens[idx + 4]), float(tokens[idx + 5])
            idx += 6
            x0, y0 = cx, cy
            for step in range(1, curve_steps + 1):
                t = step / curve_steps
                mt = 1.0 - t
                px = (
                    mt * mt * mt * x0
                    + 3.0 * mt * mt * t * x1
                    + 3.0 * mt * t * t * x2
                    + t * t * t * x3
                )
                py = (
                    mt * mt * mt * y0
                    + 3.0 * mt * mt * t * y1
                    + 3.0 * mt * t * t * y2
                    + t * t * t * y3
                )
                if math.hypot(px - pts[-1][0], py - pts[-1][1]) > 1e-6:
                    pts.append((px, py))
            cx, cy = x3, y3
        else:
            raise ValueError(f"Unsupported SVG path command: {cmd!r}")
    return pts


def _stroke_to_filled_path(
    pts: list[tuple[float, float]],
    radius: float,
    cap_steps: int = 12,
) -> str:
    n = len(pts)
    if n < 2:
        raise ValueError("Stroke path requires at least 2 points")

    tangents: list[tuple[float, float]] = []
    for i in range(n):
        if i == 0:
            dx = pts[1][0] - pts[0][0]
            dy = pts[1][1] - pts[0][1]
        elif i == n - 1:
            dx = pts[-1][0] - pts[-2][0]
            dy = pts[-1][1] - pts[-2][1]
        else:
            dx1, dy1 = pts[i][0] - pts[i - 1][0], pts[i][1] - pts[i - 1][1]
            l1 = math.hypot(dx1, dy1)
            dx2, dy2 = pts[i + 1][0] - pts[i][0], pts[i + 1][1] - pts[i][1]
            l2 = math.hypot(dx2, dy2)
            dx = dx1 / l1 + dx2 / l2
            dy = dy1 / l1 + dy2 / l2
        length = math.hypot(dx, dy)
        tangents.append((dx / length, dy / length))

    normals = [(-ty, tx) for tx, ty in tangents]
    outline: list[tuple[float, float]] = []

    for i in range(n):
        outline.append((pts[i][0] + radius * normals[i][0], pts[i][1] + radius * normals[i][1]))

    ex, ey = pts[-1]
    etx, ety = tangents[-1]
    enx, eny = normals[-1]
    for s in range(1, cap_steps):
        angle = math.pi * s / cap_steps
        ca, sa = math.cos(angle), math.sin(angle)
        outline.append((ex + radius * (ca * enx + sa * etx), ey + radius * (ca * eny + sa * ety)))

    for i in range(n - 1, -1, -1):
        outline.append((pts[i][0] - radius * normals[i][0], pts[i][1] - radius * normals[i][1]))

    sx, sy = pts[0]
    stx, sty = tangents[0]
    snx, sny = normals[0]
    for s in range(1, cap_steps):
        angle = math.pi * s / cap_steps
        ca, sa = math.cos(angle), math.sin(angle)
        outline.append((sx - radius * (ca * snx + sa * stx), sy - radius * (ca * sny + sa * sty)))

    head = f"M{outline[0][0]:.3f},{outline[0][1]:.3f}"
    tail = "".join(f"L{x:.3f},{y:.3f}" for x, y in outline[1:])
    return f"{head}{tail}Z"


def _build_symbolic_tray_svg(mono_svg_bytes: bytes, dot_markup: str | None) -> bytes:
    root = ET.fromstring(mono_svg_bytes)
    group = root.find(f"{{{SVG_NS}}}g")
    if group is None:
        raise RuntimeError("Canonical icon-mono.svg is missing <g> stroke container")
    stroke_width = float(group.get("stroke-width", "44"))
    radius = (stroke_width * TRAY_SVG_SCALE) / 2.0

    filled_paths: list[str] = []
    for path_el in group.findall(f"{{{SVG_NS}}}path"):
        d = path_el.get("d")
        if not d:
            continue
        raw_pts = _sample_svg_path(d)
        scaled_pts = [
            (x * TRAY_SVG_SCALE + TRAY_SVG_TX, y * TRAY_SVG_SCALE + TRAY_SVG_TY)
            for x, y in raw_pts
        ]
        filled_paths.append(_stroke_to_filled_path(scaled_pts, radius))

    lines = [
        '<?xml version="1.0" encoding="UTF-8"?>',
        '<svg width="16px" height="16px" viewBox="0 0 16 16" version="1.1"'
        ' xmlns="http://www.w3.org/2000/svg">',
        '    <g id="wiredgram-tray" stroke="none" fill="#FFFFFF">',
    ]
    for i, path_d in enumerate(filled_paths, start=1):
        lines.append(f'        <path id="stroke-{i}" d="{path_d}"/>')
    lines.append("    </g>")
    if dot_markup:
        lines.append(f"    {dot_markup}")
    lines.append("</svg>")
    return ("\n".join(lines) + "\n").encode("utf-8")


def build_all_assets(masters_dir: Path) -> dict[str, bytes]:
    icon_svg = (masters_dir / "icon.svg").read_bytes()
    mono_svg = (masters_dir / "icon-mono.svg").read_bytes()
    round_svg = _derive_round_svg(icon_svg)
    white_mono_svg = _derive_white_mono_svg(mono_svg)

    renderer = _SvgRenderer()
    outputs: dict[str, bytes] = {}
    standard_png_cache: dict[int, tuple[bytes, bytes]] = {}
    macos_png_cache: dict[int, bytes] = {}

    def get_standard(size: int) -> tuple[bytes, bytes]:
        if size not in standard_png_cache:
            rgba = renderer.render_rgba(icon_svg, size, inset_fraction=STANDARD_INSET)
            standard_png_cache[size] = (rgba, encode_rgba_png(size, size, rgba))
        return standard_png_cache[size]

    def get_macos_hig(size: int) -> bytes:
        if size not in macos_png_cache:
            rgba = renderer.render_rgba(icon_svg, size, inset_fraction=MACOS_HIG_INSET)
            macos_png_cache[size] = encode_rgba_png(size, size, rgba)
        return macos_png_cache[size]

    # Embedded application logos
    outputs["Telegram/Resources/art/logo_256.png"] = get_standard(256)[1]
    no_margin_rgba = renderer.render_rgba(icon_svg, 256, inset_fraction=NO_MARGIN_INSET)
    outputs["Telegram/Resources/art/logo_256_no_margin.png"] = encode_rgba_png(
        256, 256, no_margin_rgba
    )

    # Linux hicolor PNG matrix (16..512 at 1x and 2x)
    for pt in (16, 32, 48, 64, 128, 256, 512):
        outputs[f"Telegram/Resources/art/icon{pt}.png"] = get_standard(pt)[1]
        outputs[f"Telegram/Resources/art/icon{pt}@2x.png"] = get_standard(pt * 2)[1]

    # Windows 5-frame 32bpp RGBA ICO
    ico_frames = [
        (16, get_standard(16)[0], False),
        (24, get_standard(24)[0], False),
        (32, get_standard(32)[0], False),
        (48, get_standard(48)[0], False),
        (256, get_standard(256)[0], True),
    ]
    outputs["Telegram/Resources/art/icon256.ico"] = encode_windows_ico(ico_frames)

    # macOS AppIcon catalog (16..512 pt at 1x and 2x with Apple HIG inset)
    for pt in (16, 32, 128, 256, 512):
        outputs[f"Telegram/Telegram/Images.xcassets/Icon.appiconset/icon{pt}.png"] = (
            get_macos_hig(pt)
        )
        outputs[f"Telegram/Telegram/Images.xcassets/Icon.appiconset/icon{pt}@2x.png"] = (
            get_macos_hig(pt * 2)
        )

    # macOS circular 1024x1024 icon option
    round_rgba = renderer.render_rgba(round_svg, 1024, inset_fraction=MACOS_ROUND_INSET)
    outputs["Telegram/Resources/art/icon_round512@2x.png"] = encode_rgba_png(
        1024, 1024, round_rgba
    )

    # Linux & Windows symbolic monochrome tray SVGs
    outputs["Telegram/Resources/icons/tray_monochrome.svg"] = _build_symbolic_tray_svg(
        mono_svg, None
    )
    outputs["Telegram/Resources/icons/tray_monochrome_attention.svg"] = _build_symbolic_tray_svg(
        mono_svg,
        '<circle class="error" fill="#f23c34" cx="3.9" cy="12.7" r="2.2"/>',
    )
    outputs["Telegram/Resources/icons/tray_monochrome_mute.svg"] = _build_symbolic_tray_svg(
        mono_svg,
        '<circle fill="#888888" cx="3.9" cy="12.7" r="2.2"/>',
    )

    # macOS 1x/2x/3x luminance-mask template tray PNGs
    for suffix, size in (("", 22), ("@2x", 44), ("@3x", 66)):
        tray_rgba = renderer.render_rgba(
            white_mono_svg,
            size,
            inset_fraction=0.0,
            opaque_black_bg=True,
        )
        outputs[f"Telegram/Resources/icons/mac_tray_icon{suffix}.png"] = encode_rgba_png(
            size, size, tray_rgba
        )

    return outputs


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Generate or verify WiredGram cross-platform app and tray icon assets.",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=DEFAULT_REPO_ROOT,
        help="Target repository root directory (default: repository root).",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify existing files match deterministically generated outputs without writing.",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(sys.argv[1:] if argv is None else argv)
    output_root = args.output_dir.resolve()
    assets = build_all_assets(HERE)

    if args.check:
        mismatches: list[str] = []
        for rel, expected in sorted(assets.items()):
            path = output_root / rel
            if not path.is_file():
                mismatches.append(f"MISSING: {rel}")
            elif path.read_bytes() != expected:
                mismatches.append(f"DRIFT: {rel}")
        if mismatches:
            for item in mismatches:
                print(item, file=sys.stderr)
            print(
                f"{len(mismatches)} of {len(assets)} WiredGram icon assets failed drift check.",
                file=sys.stderr,
            )
            return 1
        print(f"OK: all {len(assets)} WiredGram icon assets match canonical masters.")
        return 0

    for rel, content in sorted(assets.items()):
        path = output_root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
    print(f"Generated {len(assets)} WiredGram icon assets under {output_root}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
