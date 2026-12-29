#!/usr/bin/env python3
"""Deterministic packager and verifier for WiredGram's bundled Solar .icons pack.

Standard builds consume the committed prebuilt archive at
Telegram/Resources/icon_packs/solar.icons with zero network or Node.js
dependencies. This script reproduces or verifies that archive deterministically
using Python's standard library alone.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
from pathlib import Path
import sys
import xml.etree.ElementTree as ET
import zipfile

HERE = Path(__file__).resolve().parent
DEFAULT_REPO_ROOT = HERE.parents[2]
DEFAULT_OUTPUT = DEFAULT_REPO_ROOT / "Telegram/Resources/icon_packs/solar.icons"

PINNED_ZIP_DATETIME = (2020, 1, 1, 0, 0, 0)
PINNED_CREATE_SYSTEM = 3
PINNED_EXTERNAL_ATTR = 0o100644 << 16
COMPRESSION_LEVEL = 9

PACK_ID = "solar"
PACK_NAME = "Solar"
PACK_AUTHOR = "@r4in80w"
PACK_VERSION = "1"
LICENSE_NAME = "CC BY 4.0"
LICENSE_URL = "https://creativecommons.org/licenses/by/4.0/"
PACK_ATTRIBUTION = (
    "Solar Icon Set by Damir Tuarshev / 480 Design (@r4in80w), "
    "licensed under CC BY 4.0 (https://creativecommons.org/licenses/by/4.0/). "
    "Adapted and packaged as a desktop .icons archive for WiredGram."
)

LICENSE_TEXT = """\
Solar Icon Pack for WiredGram
=============================

License: Creative Commons Attribution 4.0 International (CC BY 4.0)
License URL: https://creativecommons.org/licenses/by/4.0/

Original Artwork:
  Solar Icon Set by Damir Tuarshev / 480 Design (@r4in80w)
  GitHub: https://github.com/480-Design/Solar-Icon-Set
  Figma Community: https://www.figma.com/community/file/1166831539721848736
  Telegram: https://t.me/r4in80w

Modifications Notice:
  Adapted from the Solar Icon Set into a deterministic Telegram Desktop .icons
  archive for WiredGram: normalized white-tintable SVG assets, Android-to-Desktop
  key mappings, desktop-native Solar SVG overrides, and reproducible ZIP packaging.
  No additional legal or technological restrictions are applied to the artwork.
"""

DISALLOWED_SVG_TAGS = frozenset({
    "script",
    "foreignobject",
    "iframe",
    "object",
    "embed",
    "audio",
    "video",
    "animate",
    "animatecolor",
    "animatemotion",
    "animatetransform",
    "set",
    "marker",
    "text",
    "textarea",
})

MAX_ARCHIVE_BYTES = 32 * 1024 * 1024
MAX_STATIC_ICON_BYTES = 1 * 1024 * 1024
MAX_ENTRIES = 3000


def validate_rel_path(rel_path: str) -> str:
    if not rel_path or "\x00" in rel_path or "\\" in rel_path:
        raise ValueError(f"Unsafe archive path: {rel_path!r}")
    if rel_path.startswith("/") or rel_path.endswith("/"):
        raise ValueError(f"Archive path must be a relative file path: {rel_path!r}")
    if len(rel_path) >= 2 and rel_path[0].isalpha() and rel_path[1] == ":":
        raise ValueError(f"Drive-qualified archive path is not allowed: {rel_path!r}")
    parts = rel_path.split("/")
    for part in parts:
        if not part or part in (".", ".."):
            raise ValueError(f"Invalid path segment in archive path: {rel_path!r}")
    return rel_path


def normalize_svg_bytes(raw: bytes, label: str) -> bytes:
    if not raw:
        raise ValueError(f"Empty SVG payload: {label}")
    if len(raw) > MAX_STATIC_ICON_BYTES:
        raise ValueError(f"SVG exceeds 1 MiB limit: {label} ({len(raw)} bytes)")
    if b"<!DOCTYPE" in raw.upper() or b"<!ENTITY" in raw.upper():
        raise ValueError(f"SVG contains disallowed DTD/ENTITY declaration: {label}")
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise ValueError(f"SVG is not valid UTF-8: {label}: {exc}") from exc
    if text.startswith("\ufeff"):
        text = text[1:]
    text = text.replace("\r\n", "\n").replace("\r", "\n")
    normalized = text.encode("utf-8")
    try:
        root = ET.fromstring(normalized)
    except ET.ParseError as exc:
        raise ValueError(f"Malformed SVG XML: {label}: {exc}") from exc
    root_tag = root.tag.rsplit("}", 1)[-1].lower()
    if root_tag != "svg":
        raise ValueError(f"SVG root element must be <svg>, got <{root_tag}> in {label}")
    for elem in root.iter():
        tag = elem.tag.rsplit("}", 1)[-1].lower()
        if tag in DISALLOWED_SVG_TAGS:
            raise ValueError(f"Disallowed SVG element <{tag}> in {label}")
        for attr_name, attr_val in elem.attrib.items():
            local_attr = attr_name.rsplit("}", 1)[-1].lower()
            if local_attr.startswith("on") or local_attr.startswith("marker"):
                raise ValueError(f"Disallowed SVG attribute {attr_name!r} in {label}")
            if local_attr == "href" and not attr_val.strip().startswith("#"):
                raise ValueError(f"External href not allowed in {label}: {attr_val!r}")
            if "url(" in attr_val.lower() and "url(#" not in attr_val.lower():
                raise ValueError(f"External url() reference not allowed in {label}: {attr_val!r}")
    return normalized


def read_android_source(
    source_path: Path,
) -> tuple[dict[str, str], dict[str, bytes]]:
    if source_path.is_file():
        with zipfile.ZipFile(source_path, "r") as zf:
            if "metadata.json" not in zf.namelist():
                raise ValueError(f"{source_path}: missing metadata.json")
            meta = json.loads(zf.read("metadata.json").decode("utf-8"))
            raw_icons = meta.get("icons")
            if not isinstance(raw_icons, dict) or not raw_icons:
                raise ValueError(f"{source_path}: metadata.json has no icons mapping")
            icons: dict[str, str] = {}
            assets: dict[str, bytes] = {}
            for key, target in sorted(raw_icons.items()):
                if not isinstance(key, str) or not isinstance(target, str):
                    raise ValueError(f"{source_path}: non-string icons entry {key!r}")
                rel = validate_rel_path(target.strip())
                if rel not in assets:
                    assets[rel] = normalize_svg_bytes(zf.read(rel), rel)
                icons[key.strip()] = rel
            return icons, assets

    if source_path.is_dir():
        meta_path = source_path / "metadata.json"
        if not meta_path.is_file():
            raise ValueError(f"{source_path}: missing metadata.json")
        meta = json.loads(meta_path.read_text(encoding="utf-8"))
        raw_icons = meta.get("icons")
        if not isinstance(raw_icons, dict) or not raw_icons:
            raise ValueError(f"{source_path}: metadata.json has no icons mapping")
        icons = {}
        assets = {}
        for key, target in sorted(raw_icons.items()):
            if not isinstance(key, str) or not isinstance(target, str):
                raise ValueError(f"{source_path}: non-string icons entry {key!r}")
            rel = validate_rel_path(target.strip())
            file_path = source_path / rel
            if not file_path.is_file():
                raise ValueError(f"{source_path}: missing referenced icon {rel}")
            if rel not in assets:
                assets[rel] = normalize_svg_bytes(file_path.read_bytes(), rel)
            icons[key.strip()] = rel
        return icons, assets

    raise FileNotFoundError(f"Android source does not exist: {source_path}")


def read_desktop_dir(
    desktop_dir: Path,
) -> tuple[dict[str, str], dict[str, bytes]]:
    if not desktop_dir.is_dir():
        raise FileNotFoundError(f"Desktop SVG directory does not exist: {desktop_dir}")
    desktop: dict[str, str] = {}
    assets: dict[str, bytes] = {}
    svg_paths = sorted(p for p in desktop_dir.rglob("*.svg") if p.is_file())
    if not svg_paths:
        raise ValueError(f"No desktop SVG files found under {desktop_dir}")
    for svg_path in svg_paths:
        rel_svg = svg_path.relative_to(desktop_dir).as_posix()
        validate_rel_path(rel_svg)
        stem = rel_svg[:-4]
        target = validate_rel_path(f"desktop/{rel_svg}")
        desktop[stem] = target
        assets[target] = normalize_svg_bytes(svg_path.read_bytes(), target)
    return desktop, assets


def read_existing_pack(
    archive_path: Path,
) -> tuple[dict[str, str], dict[str, str], dict[str, bytes]]:
    with zipfile.ZipFile(archive_path, "r") as zf:
        if "metadata.json" not in zf.namelist():
            raise ValueError(f"{archive_path}: missing metadata.json")
        meta = json.loads(zf.read("metadata.json").decode("utf-8"))
        raw_icons = meta.get("icons")
        raw_desktop = meta.get("desktop")
        if not isinstance(raw_icons, dict) or not raw_icons:
            raise ValueError(f"{archive_path}: metadata.json missing non-empty icons")
        if not isinstance(raw_desktop, dict) or not raw_desktop:
            raise ValueError(f"{archive_path}: metadata.json missing non-empty desktop")
        icons: dict[str, str] = {}
        desktop: dict[str, str] = {}
        assets: dict[str, bytes] = {}
        for key, target in sorted(raw_icons.items()):
            rel = validate_rel_path(str(target).strip())
            if rel not in assets:
                assets[rel] = normalize_svg_bytes(zf.read(rel), rel)
            icons[str(key).strip()] = rel
        for key, target in sorted(raw_desktop.items()):
            rel = validate_rel_path(str(target).strip())
            if rel not in assets:
                assets[rel] = normalize_svg_bytes(zf.read(rel), rel)
            desktop[str(key).strip()] = rel
        return icons, desktop, assets


def build_deterministic_archive(
    icons: dict[str, str],
    desktop: dict[str, str],
    assets: dict[str, bytes],
) -> bytes:
    sorted_icons = dict(sorted(icons.items()))
    sorted_desktop = dict(sorted(desktop.items()))

    metadata = {
        "schemaVersion": 1,
        "packId": PACK_ID,
        "packName": PACK_NAME,
        "author": PACK_AUTHOR,
        "version": PACK_VERSION,
        "license": LICENSE_NAME,
        "licenseUrl": LICENSE_URL,
        "attribution": PACK_ATTRIBUTION,
        "icons": sorted_icons,
        "desktop": sorted_desktop,
    }
    metadata_bytes = (
        json.dumps(metadata, indent=2, ensure_ascii=False) + "\n"
    ).encode("utf-8")
    license_bytes = LICENSE_TEXT.encode("utf-8")

    entries: dict[str, bytes] = {}
    for rel, data in assets.items():
        validate_rel_path(rel)
        entries[rel] = data
    entries["LICENSE.txt"] = license_bytes
    entries["metadata.json"] = metadata_bytes

    if len(entries) > MAX_ENTRIES:
        raise ValueError(f"Archive entry count {len(entries)} exceeds limit {MAX_ENTRIES}")

    buf = io.BytesIO()
    with zipfile.ZipFile(
        buf,
        mode="w",
        compression=zipfile.ZIP_DEFLATED,
        compresslevel=COMPRESSION_LEVEL,
    ) as zf:
        for name in sorted(entries.keys()):
            info = zipfile.ZipInfo(filename=name, date_time=PINNED_ZIP_DATETIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.create_system = PINNED_CREATE_SYSTEM
            info.external_attr = PINNED_EXTERNAL_ATTR
            zf.writestr(
                info,
                entries[name],
                compress_type=zipfile.ZIP_DEFLATED,
                compresslevel=COMPRESSION_LEVEL,
            )

    archive_bytes = buf.getvalue()
    if len(archive_bytes) > MAX_ARCHIVE_BYTES:
        raise ValueError(f"Archive exceeds 32 MiB limit ({len(archive_bytes)} bytes)")
    return archive_bytes


def verify_archive(archive_path: Path) -> None:
    if not archive_path.is_file():
        raise SystemExit(f"Missing bundled Solar archive: {archive_path}")

    committed_bytes = archive_path.read_bytes()
    if not committed_bytes or len(committed_bytes) > MAX_ARCHIVE_BYTES:
        raise SystemExit(f"Invalid archive size: {len(committed_bytes)} bytes")

    with zipfile.ZipFile(io.BytesIO(committed_bytes), "r") as zf:
        infos = zf.infolist()
        names = [info.filename for info in infos]
        if names != sorted(names):
            raise SystemExit("Archive entries are not sorted lexicographically")
        if len(names) != len(set(names)):
            raise SystemExit("Archive contains duplicate entries")
        for info in infos:
            validate_rel_path(info.filename)
            if info.date_time != PINNED_ZIP_DATETIME:
                raise SystemExit(
                    f"Entry {info.filename} has non-pinned timestamp {info.date_time}; "
                    f"expected {PINNED_ZIP_DATETIME}"
                )
            if info.compress_type != zipfile.ZIP_DEFLATED:
                raise SystemExit(
                    f"Entry {info.filename} uses compression {info.compress_type}; "
                    f"expected ZIP_DEFLATED"
                )
            if info.filename.startswith("__MACOSX/") or info.filename.startswith(".claude"):
                raise SystemExit(f"Stray metadata entry found: {info.filename}")

        if "metadata.json" not in names or "LICENSE.txt" not in names:
            raise SystemExit("Archive must contain metadata.json and LICENSE.txt")

        meta = json.loads(zf.read("metadata.json").decode("utf-8"))
        for key, expected in (
            ("packId", PACK_ID),
            ("packName", PACK_NAME),
            ("author", PACK_AUTHOR),
            ("version", PACK_VERSION),
            ("license", LICENSE_NAME),
            ("licenseUrl", LICENSE_URL),
        ):
            if meta.get(key) != expected:
                raise SystemExit(
                    f"metadata.json {key!r} = {meta.get(key)!r}, expected {expected!r}"
                )
        attribution = meta.get("attribution", "")
        for needle in ("Damir Tuarshev", "480 Design", "@r4in80w", LICENSE_URL, "Adapted"):
            if needle not in attribution:
                raise SystemExit(f"metadata.json attribution missing {needle!r}")

        license_text = zf.read("LICENSE.txt").decode("utf-8")
        for needle in (
            "Damir Tuarshev",
            "480 Design",
            "@r4in80w",
            "CC BY 4.0",
            LICENSE_URL,
            "Modifications Notice",
        ):
            if needle not in license_text:
                raise SystemExit(f"LICENSE.txt missing required text {needle!r}")

    icons, desktop, assets = read_existing_pack(archive_path)
    rebuilt = build_deterministic_archive(icons, desktop, assets)
    if rebuilt != committed_bytes:
        committed_sha = hashlib.sha256(committed_bytes).hexdigest()
        rebuilt_sha = hashlib.sha256(rebuilt).hexdigest()
        raise SystemExit(
            "Committed solar.icons is not byte-for-byte deterministic!\n"
            f"  committed: {len(committed_bytes)} bytes, sha256={committed_sha}\n"
            f"  rebuilt:   {len(rebuilt)} bytes, sha256={rebuilt_sha}"
        )

    sha = hashlib.sha256(committed_bytes).hexdigest()
    print(
        f"OK: {archive_path} ({len(committed_bytes)} bytes, "
        f"{len(icons)} Android mappings, {len(desktop)} desktop overrides, "
        f"{len(assets)} SVGs, sha256={sha})"
    )


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Build or verify WiredGram's deterministic bundled Solar .icons archive."
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=DEFAULT_OUTPUT,
        help="Output .icons archive path (default: Telegram/Resources/icon_packs/solar.icons).",
    )
    parser.add_argument(
        "--android-source",
        type=Path,
        help="Path to Android Solar .icons archive or extracted directory containing metadata.json.",
    )
    parser.add_argument(
        "--desktop-dir",
        type=Path,
        help="Directory of desktop-native Solar SVG overrides.",
    )
    parser.add_argument(
        "--repack",
        type=Path,
        help="Deterministically repack an existing combined .icons archive.",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify the committed archive is valid and byte-for-byte deterministic.",
    )
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    if args.check:
        verify_archive(args.output)
        return 0

    if args.repack:
        icons, desktop, assets = read_existing_pack(args.repack)
    elif args.android_source and args.desktop_dir:
        icons, android_assets = read_android_source(args.android_source)
        desktop, desktop_assets = read_desktop_dir(args.desktop_dir)
        assets = {**android_assets, **desktop_assets}
    else:
        raise SystemExit(
            "Specify --check, --repack <archive>, or both --android-source and --desktop-dir."
        )

    archive_bytes = build_deterministic_archive(icons, desktop, assets)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(archive_bytes)
    verify_archive(args.output)
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
