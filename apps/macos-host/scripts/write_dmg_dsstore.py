#!/usr/bin/env python3
"""Deterministic macOS .DS_Store writer for DeskMate DMG window layout.

Pure Python 3 stdlib (zero external dependencies, safe for headless CI).
Generates a BuddyAllocator ('Bud1') + DSDB B-tree containing:
  - '.' bwsp (window bounds, hidden toolbar/statusbar/sidebar)
  - '.' icvp (icon view options + Alias v2 reference to .background/background.png)
  - '.' vSrn (view settings version = 1)
  - 'Iloc' coordinates for DeskMate.app, Applications, and first-open guide
"""

from __future__ import annotations

import argparse
import os
import plistlib
import struct
from pathlib import Path

MAC_EPOCH_OFFSET = 2082844800  # seconds between 1904-01-01 and 1970-01-01


def _build_alias_v2(
    mount_point: Path, rel_path: str, vol_name: str, alias_mount: str | None = None
) -> bytes:
    """Build a classic Mac OS Alias v2 record for icvp.backgroundImageAlias."""
    target = mount_point / rel_path
    parent = target.parent
    st_vol = os.stat(mount_point)
    st_parent = os.stat(parent)
    st_target = os.stat(target)

    vol_ctime = int(getattr(st_vol, "st_birthtime", st_vol.st_ctime)) + MAC_EPOCH_OFFSET
    file_ctime = int(getattr(st_target, "st_birthtime", st_target.st_ctime)) + MAC_EPOCH_OFFSET

    vol_utf8 = vol_name.encode("utf-8")[:27]
    vol_pstr = bytes([len(vol_utf8)]) + vol_utf8.ljust(27, b"\x00")

    file_name = target.name
    file_utf8 = file_name.encode("utf-8")[:63]
    file_pstr = bytes([len(file_utf8)]) + file_utf8.ljust(63, b"\x00")

    # 150-byte Alias v2 header (total size patched after tags)
    header = bytearray(150)
    struct.pack_into(">4sHHH", header, 0, b"\x00\x00\x00\x00", 0, 2, 0)
    header[10:38] = vol_pstr
    struct.pack_into(">I2sHI", header, 38, vol_ctime, b"H+", 5, st_parent.st_ino & 0xFFFFFFFF)
    header[50:114] = file_pstr
    struct.pack_into(">II", header, 114, st_target.st_ino & 0xFFFFFFFF, file_ctime)
    struct.pack_into(">4s4s", header, 122, b"\x00\x00\x00\x00", b"\x00\x00\x00\x00")
    struct.pack_into(">HHHH", header, 130, 0xFFFF, 0xFFFF, 0, 0)

    carbon_path = f"{vol_name}:{rel_path.replace('/', ':')}".encode("utf-8")
    tags: list[tuple[int, bytes]] = [
        (0, parent.name.encode("utf-8")),
        (1, struct.pack(">I", st_parent.st_ino & 0xFFFFFFFF)),
        (2, carbon_path),
        (14, struct.pack(">H", len(file_name)) + file_name.encode("utf-16-be")),
        (15, struct.pack(">H", len(vol_name)) + vol_name.encode("utf-16-be")),
        (16, struct.pack(">II", vol_ctime, 0)),
        (17, struct.pack(">II", file_ctime, 0)),
        (18, ("/" + rel_path.lstrip("/")).encode("utf-8")),
        (19, (alias_mount or str(mount_point)).encode("utf-8")),
    ]

    tag_bytes = bytearray()
    for tag_id, payload in tags:
        tag_bytes.extend(struct.pack(">hH", tag_id, len(payload)))
        tag_bytes.extend(payload)
        if len(payload) % 2 == 1:
            tag_bytes.append(0)
    tag_bytes.extend(struct.pack(">hH", -1, 0))

    total_len = len(header) + len(tag_bytes)
    struct.pack_into(">H", header, 4, total_len)
    return bytes(header) + bytes(tag_bytes)


def _encode_record(filename: str, rec_type: str, data_type: str, value: bytes | int) -> bytes:
    u16 = filename.encode("utf-16-be")
    out = bytearray()
    out.extend(struct.pack(">I", len(filename)))
    out.extend(u16)
    out.extend(rec_type.encode("latin1"))
    out.extend(data_type.encode("latin1"))
    if data_type == "long":
        out.extend(struct.pack(">I", int(value)))
    elif data_type == "blob":
        assert isinstance(value, (bytes, bytearray))
        out.extend(struct.pack(">I", len(value)))
        out.extend(value)
    else:
        raise ValueError(f"Unsupported data_type: {data_type}")
    return bytes(out)


def _ceil_pow2_exp(size: int) -> int:
    exp = 5
    while (1 << exp) < size:
        exp += 1
    return exp


def write_ds_store(
    mount_point: Path,
    vol_name: str,
    bg_rel_path: str,
    window_bounds: str,
    icon_size: float,
    positions: list[tuple[str, int, int]],
    alias_mount: str | None = None,
) -> None:
    """Write a complete .DS_Store file directly at mount_point/.DS_Store."""
    alias_bytes = _build_alias_v2(mount_point, bg_rel_path, vol_name, alias_mount=alias_mount)

    bwsp_plist = plistlib.dumps(
        {
            "ContainerShowSidebar": False,
            "ShowSidebar": False,
            "ShowStatusBar": False,
            "ShowTabView": False,
            "ShowToolbar": False,
            "WindowBounds": window_bounds,
        },
        fmt=plistlib.FMT_BINARY,
    )

    icvp_plist = plistlib.dumps(
        {
            "arrangeBy": "none",
            "backgroundColorBlue": 1.0,
            "backgroundColorGreen": 1.0,
            "backgroundColorRed": 1.0,
            "backgroundImageAlias": alias_bytes,
            "backgroundType": 2,
            "gridOffsetX": 0.0,
            "gridOffsetY": 0.0,
            "gridSpacing": 100.0,
            "iconSize": float(icon_size),
            "labelOnBottom": True,
            "showIconPreview": True,
            "showItemInfo": False,
            "textSize": 12.0,
            "viewOptionsVersion": 1,
        },
        fmt=plistlib.FMT_BINARY,
    )

    records: list[tuple[str, str, str, bytes | int]] = [
        (".", "bwsp", "blob", bwsp_plist),
        (".", "icvp", "blob", icvp_plist),
        (".", "vSrn", "long", 1),
    ]
    for name, x, y in positions:
        iloc = struct.pack(">IIII", int(x), int(y), 0xFFFFFFFF, 0xFFFF0000)
        records.append((name, "Iloc", "blob", iloc))

    records.sort(key=lambda r: (r[0].casefold(), r[1]))

    leaf_body = bytearray(struct.pack(">II", 0, len(records)))
    for fn, rt, dt, val in records:
        leaf_body.extend(_encode_record(fn, rt, dt, val))

    leaf_exp = max(12, _ceil_pow2_exp(len(leaf_body)))
    leaf_sz = 1 << leaf_exp
    leaf_off = leaf_sz
    root_exp = 11
    root_sz = 1 << root_exp
    root_off = leaf_off + leaf_sz

    dsdb_block = struct.pack(">IIIII", 2, 0, len(records), 1, leaf_sz).ljust(32, b"\x00")

    root_buf = bytearray()
    root_buf.extend(struct.pack(">II", 3, 0))
    root_buf.extend(struct.pack(">IIII", root_off | root_exp, 64 | 5, leaf_off | leaf_exp, 0))
    root_buf.extend(b"\x00" * ((256 - 4) * 4))
    root_buf.extend(struct.pack(">I", 1))
    root_buf.extend(b"\x04DSDB" + struct.pack(">I", 1))

    occupied = [
        (0, 32),
        (64, 96),
        (leaf_off, leaf_off + leaf_sz),
        (root_off, root_off + root_sz),
    ]
    buckets: list[list[int]] = [[] for _ in range(32)]

    def walk_buddy(start: int, exp: int) -> None:
        end = start + (1 << exp)
        hit = any(not (end <= a or start >= b) for a, b in occupied)
        if not hit:
            buckets[exp].append(start)
            return
        if exp <= 5:
            return
        half = 1 << (exp - 1)
        walk_buddy(start, exp - 1)
        walk_buddy(start + half, exp - 1)

    walk_buddy(0, 31)
    for b in range(32):
        vals = sorted(buckets[b])
        root_buf.extend(struct.pack(">I", len(vals)))
        for v in vals:
            root_buf.extend(struct.pack(">I", v))

    assert len(root_buf) <= root_sz, f"root_buf ({len(root_buf)}) exceeded {root_sz}"
    root_padded = bytes(root_buf).ljust(root_sz, b"\x00")

    total_data_size = root_off + root_sz
    buf = bytearray(4 + total_data_size)

    struct.pack_into(">I4sIIII", buf, 0, 1, b"Bud1", root_off, root_sz, root_off, 0x100C)
    buf[4 + 64 : 4 + 64 + 32] = dsdb_block
    buf[4 + leaf_off : 4 + leaf_off + len(leaf_body)] = leaf_body
    buf[4 + root_off : 4 + root_off + root_sz] = root_padded

    (mount_point / ".DS_Store").write_bytes(buf)


def main() -> int:
    parser = argparse.ArgumentParser(description="Write deterministic DMG .DS_Store")
    parser.add_argument("--mount", required=True, help="Mounted DMG root directory")
    parser.add_argument("--volname", default="桌伴副屏", help="Volume name")
    parser.add_argument("--bg", default=".background/background.png", help="Relative background image path")
    parser.add_argument("--bounds", default="{{200, 240}, {660, 420}}", help="Finder WindowBounds string")
    parser.add_argument("--icon-size", type=float, default=80.0, help="Finder icon size")
    parser.add_argument("--app-name", default="桌伴副屏.app", help="App bundle filename")
    parser.add_argument("--guide-name", default="首次打开说明.txt", help="First-open guide filename")
    parser.add_argument("--alias-mount", default="", help="Mount path embedded in Alias tag 19 (e.g. /Volumes/桌伴副屏)")
    args = parser.parse_args()

    mount_path = Path(args.mount)
    if not mount_path.is_dir():
        raise FileNotFoundError(f"Mount directory not found: {mount_path}")

    positions = [
        (args.app_name, 180, 170),
        ("Applications", 480, 170),
    ]
    if (mount_path / args.guide_name).exists():
        positions.append((args.guide_name, 116, 326))

    write_ds_store(
        mount_point=mount_path,
        vol_name=args.volname,
        bg_rel_path=args.bg,
        window_bounds=args.bounds,
        icon_size=args.icon_size,
        positions=positions,
        alias_mount=args.alias_mount or f"/Volumes/{args.volname}",
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
