#!/usr/bin/env python3
"""Generate Android VectorDrawables from the shared Quiet Glyph SVG source.

The SVG files are the only design source. This script converts their simple
path/rect/circle geometry without redrawing it, while compensating the stroke
so the 1.5dp visual weight survives at the Android display size:

    viewport stroke = 1.5 * 24 / render_size_dp

For the default 18dp render size this produces a 2.0 viewport-unit stroke.
The four settings-category glyphs render at 22dp and use the same compensation
to keep their visual stroke at 1.5dp.
Generated paths use white paint; Android callers tint them at runtime.

Usage:
    python3 scripts/generate-android-icons.py
    python3 scripts/generate-android-icons.py --check
    python3 scripts/generate-android-icons.py --icons back close refresh
    python3 scripts/generate-android-icons.py --all
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET

REPO_ROOT = Path(__file__).resolve().parent.parent
SVG_DIR = REPO_ROOT / "shared" / "icons" / "svg"
MANIFEST_PATH = REPO_ROOT / "shared" / "icons" / "manifest.json"
DEFAULT_OUTPUT_DIR = (
    REPO_ROOT / "apps" / "android-client" / "app" / "src" / "main" / "res" / "drawable"
)

DEFAULT_ICONS = (
    "video",
    "display",
    "performance",
    "diagnostics",
    "back",
    "close",
    "chevron-down",
    "chevron-right",
    "chevron-up",
    "arrow-up",
    "arrow-down",
    "arrow-left",
    "arrow-right",
    "refresh",
    "reconnect",
    "warning",
    "info",
    "settings",
    "audio",
    "audio-low",
    "audio-off",
    "brightness",
    "screenshot",
    "play",
    "pause",
    "skip-back",
    "skip-forward",
    "music",
    "more",
    "power",
    "touch",
    "keyboard",
    "check",
    "copy",
    "edit",
    "trash",
    "update",
)

# Settings categories are the primary navigation hierarchy on tablets and
# phones, so their intrinsic drawable size is one step above regular UI icons.
CATEGORY_ICON_RENDER_DP = {
    "video": 22.0,
    "display": 22.0,
    "touch": 22.0,
    "performance": 22.0,
    "info": 22.0,
}

PAINT_WHITE = "#FFFFFFFF"
PAINT_TRANSPARENT = "#00000000"
NS_ANDROID = "http://schemas.android.com/apk/res/android"


class GenerationError(RuntimeError):
    pass


def _tag_name(element: ET.Element) -> str:
    return element.tag.rsplit("}", 1)[-1]


def _number(value: float) -> str:
    text = f"{value:.6f}".rstrip("0").rstrip(".")
    return text if text not in ("", "-0") else "0"


def _parse_number(value: str | None, field: str, source: Path) -> float:
    if value is None:
        raise GenerationError(f"{source}: missing {field}")
    match = re.fullmatch(r"\s*(-?(?:\d+(?:\.\d*)?|\.\d+))\s*", value)
    if match is None:
        raise GenerationError(f"{source}: unsupported {field}={value!r}")
    return float(match.group(1))


def _resolve_paint(value: str | None, inherited: str, source: Path) -> str | None:
    paint = inherited if value is None else value.strip()
    if paint == "none":
        return None
    if paint == "currentColor":
        return PAINT_WHITE
    raise GenerationError(
        f"{source}: only currentColor/none paints are supported, found {paint!r}"
    )


def _rounded_rect_path(
    x: float,
    y: float,
    width: float,
    height: float,
    rx: float,
    ry: float,
) -> str:
    right = x + width
    bottom = y + height
    if rx <= 0.0 or ry <= 0.0:
        return (
            f"M{_number(x)},{_number(y)} "
            f"H{_number(right)} V{_number(bottom)} H{_number(x)} Z"
        )
    return (
        f"M{_number(x + rx)},{_number(y)} "
        f"H{_number(right - rx)} "
        f"A{_number(rx)},{_number(ry)} 0 0 1 {_number(right)},{_number(y + ry)} "
        f"V{_number(bottom - ry)} "
        f"A{_number(rx)},{_number(ry)} 0 0 1 {_number(right - rx)},{_number(bottom)} "
        f"H{_number(x + rx)} "
        f"A{_number(rx)},{_number(ry)} 0 0 1 {_number(x)},{_number(bottom - ry)} "
        f"V{_number(y + ry)} "
        f"A{_number(rx)},{_number(ry)} 0 0 1 {_number(x + rx)},{_number(y)} Z"
    )


def _ellipse_path(cx: float, cy: float, rx: float, ry: float) -> str:
    left = cx - rx
    right = cx + rx
    return (
        f"M{_number(left)},{_number(cy)} "
        f"A{_number(rx)},{_number(ry)} 0 1 1 {_number(right)},{_number(cy)} "
        f"A{_number(rx)},{_number(ry)} 0 1 1 {_number(left)},{_number(cy)} Z"
    )


def _shape_path(element: ET.Element, source: Path) -> str:
    tag = _tag_name(element)
    attrs = element.attrib
    if tag == "path":
        path_data = attrs.get("d", "").strip()
        if not path_data:
            raise GenerationError(f"{source}: empty path data")
        return path_data
    if tag == "rect":
        x = _parse_number(attrs.get("x", "0"), "x", source)
        y = _parse_number(attrs.get("y", "0"), "y", source)
        width = _parse_number(attrs.get("width"), "width", source)
        height = _parse_number(attrs.get("height"), "height", source)
        if width <= 0.0 or height <= 0.0:
            raise GenerationError(f"{source}: rect width/height must be positive")
        rx = _parse_number(attrs.get("rx", "0"), "rx", source)
        ry = _parse_number(attrs.get("ry", attrs.get("rx", "0")), "ry", source)
        rx = min(max(rx, 0.0), width * 0.5)
        ry = min(max(ry, 0.0), height * 0.5)
        return _rounded_rect_path(x, y, width, height, rx, ry)
    if tag == "circle":
        cx = _parse_number(attrs.get("cx", "0"), "cx", source)
        cy = _parse_number(attrs.get("cy", "0"), "cy", source)
        radius = _parse_number(attrs.get("r"), "r", source)
        if radius <= 0.0:
            raise GenerationError(f"{source}: circle radius must be positive")
        return _ellipse_path(cx, cy, radius, radius)
    if tag == "ellipse":
        cx = _parse_number(attrs.get("cx", "0"), "cx", source)
        cy = _parse_number(attrs.get("cy", "0"), "cy", source)
        rx = _parse_number(attrs.get("rx"), "rx", source)
        ry = _parse_number(attrs.get("ry"), "ry", source)
        if rx <= 0.0 or ry <= 0.0:
            raise GenerationError(f"{source}: ellipse radii must be positive")
        return _ellipse_path(cx, cy, rx, ry)
    if tag == "line":
        x1 = _parse_number(attrs.get("x1", "0"), "x1", source)
        y1 = _parse_number(attrs.get("y1", "0"), "y1", source)
        x2 = _parse_number(attrs.get("x2", "0"), "x2", source)
        y2 = _parse_number(attrs.get("y2", "0"), "y2", source)
        return f"M{_number(x1)},{_number(y1)} L{_number(x2)},{_number(y2)}"
    if tag in ("polyline", "polygon"):
        points = attrs.get("points", "").strip()
        if not points:
            raise GenerationError(f"{source}: empty {tag} points")
        values = re.findall(r"-?(?:\d+(?:\.\d*)?|\.\d+)", points)
        if len(values) < 4 or len(values) % 2 != 0:
            raise GenerationError(f"{source}: invalid {tag} points")
        commands = [f"M{_number(float(values[0]))},{_number(float(values[1]))}"]
        for index in range(2, len(values), 2):
            commands.append(
                f"L{_number(float(values[index]))},{_number(float(values[index + 1]))}"
            )
        if tag == "polygon":
            commands.append("Z")
        return " ".join(commands)
    raise GenerationError(f"{source}: unsupported SVG element <{tag}>")


def _read_svg(source: Path, render_size_dp: float) -> list[dict[str, str]]:
    try:
        root = ET.parse(source).getroot()
    except ET.ParseError as error:
        raise GenerationError(f"{source}: invalid XML: {error}") from error
    if _tag_name(root) != "svg":
        raise GenerationError(f"{source}: root element must be <svg>")
    if "transform" in root.attrib or "style" in root.attrib:
        raise GenerationError(f"{source}: transform/style attributes are not supported")
    view_box = root.attrib.get("viewBox", "0 0 24 24").replace(",", " ").split()
    try:
        view_box_values = [float(value) for value in view_box]
    except ValueError as error:
        raise GenerationError(f"{source}: invalid viewBox={root.attrib.get('viewBox')!r}") from error
    if view_box_values != [0.0, 0.0, 24.0, 24.0]:
        raise GenerationError(f"{source}: expected viewBox='0 0 24 24'")
    if root.attrib.get("stroke-linecap", "round") != "round":
        raise GenerationError(f"{source}: only round stroke caps are supported")
    if root.attrib.get("stroke-linejoin", "round") != "round":
        raise GenerationError(f"{source}: only round stroke joins are supported")

    inherited_fill = root.attrib.get("fill", "none")
    inherited_stroke = root.attrib.get("stroke", "none")
    base_stroke_width = _parse_number(
        root.attrib.get("stroke-width", "1.5"), "stroke-width", source
    )
    if base_stroke_width <= 0.0:
        raise GenerationError(f"{source}: stroke-width must be positive")
    stroke_width = base_stroke_width * 24.0 / render_size_dp

    paths: list[dict[str, str]] = []
    for child in root:
        tag = _tag_name(child)
        if tag in ("title", "desc", "metadata"):
            continue
        if tag == "g":
            raise GenerationError(f"{source}: grouped SVG elements are not supported")
        unsupported = {
            "transform",
            "style",
            "opacity",
            "clip-path",
            "mask",
            "filter",
        }
        if unsupported.intersection(child.attrib):
            raise GenerationError(
                f"{source}: unsupported attributes on <{tag}>: "
                + ", ".join(sorted(unsupported.intersection(child.attrib)))
            )
        fill = _resolve_paint(child.attrib.get("fill"), inherited_fill, source)
        stroke = _resolve_paint(child.attrib.get("stroke"), inherited_stroke, source)
        if fill is None and stroke is None:
            raise GenerationError(f"{source}: <{tag}> has no paint")
        paths.append(
            {
                "pathData": _shape_path(child, source),
                "fill": fill,
                "stroke": stroke,
                "strokeWidth": _number(stroke_width),
            }
        )
    if not paths:
        raise GenerationError(f"{source}: no drawable geometry")
    return paths


def _xml_escape(value: str) -> str:
    return (
        value.replace("&", "&amp;")
        .replace("<", "&lt;")
        .replace(">", "&gt;")
        .replace('"', "&quot;")
    )


def _render_vector(name: str, paths: list[dict[str, str]], render_size_dp: float,
                   auto_mirrored: bool) -> str:
    size = _number(render_size_dp)
    lines = [
        '<?xml version="1.0" encoding="utf-8"?>',
        "<!-- Generated by scripts/generate-android-icons.py from "
        f"shared/icons/svg/{name}.svg. Do not edit by hand. -->",
        '<vector xmlns:android="http://schemas.android.com/apk/res/android"',
        f'    android:width="{size}dp"',
        f'    android:height="{size}dp"',
        '    android:viewportWidth="24"',
        '    android:viewportHeight="24"',
    ]
    if auto_mirrored:
        lines.append('    android:autoMirrored="true"')
    lines[-1] += ">"
    for path in paths:
        lines.extend(
            [
                "    <path",
                f'        android:pathData="{_xml_escape(path["pathData"])}"',
                '        android:fillColor="' + (path["fill"] or PAINT_TRANSPARENT) + '"',
            ]
        )
        if path["stroke"] is not None:
            lines.extend(
                [
                    '        android:strokeColor="' + path["stroke"] + '"',
                    f'        android:strokeWidth="{path["strokeWidth"]}"',
                    '        android:strokeLineCap="round"',
                    '        android:strokeLineJoin="round"',
                ]
            )
        lines.append("        />")
    lines.append("</vector>")
    return "\n".join(lines) + "\n"


def _load_mirror_map() -> dict[str, bool]:
    try:
        manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise GenerationError(f"cannot read {MANIFEST_PATH}: {error}") from error
    return {
        icon["name"]: bool(icon.get("rtlMirror", False))
        for icon in manifest.get("icons", [])
    }


def _android_resource_name(icon_name: str) -> str:
    if not re.fullmatch(r"[a-z0-9]+(?:-[a-z0-9]+)*", icon_name):
        raise GenerationError(f"invalid icon name: {icon_name!r}")
    return "ic_quiet_" + icon_name.replace("-", "_")


def _generate(icon_names: list[str], output_dir: Path, render_size_dp: float,
              check: bool) -> int:
    if render_size_dp <= 0.0:
        raise GenerationError("--render-dp must be positive")
    mirror_map = _load_mirror_map()
    mismatches: list[str] = []
    output_dir.mkdir(parents=True, exist_ok=True)

    for icon_name in icon_names:
        source = SVG_DIR / f"{icon_name}.svg"
        if not source.is_file():
            raise GenerationError(f"missing shared icon: {source}")
        icon_render_size_dp = CATEGORY_ICON_RENDER_DP.get(icon_name, render_size_dp)
        paths = _read_svg(source, icon_render_size_dp)
        expected = _render_vector(
            icon_name,
            paths,
            icon_render_size_dp,
            mirror_map.get(icon_name, False),
        )
        destination = output_dir / f"{_android_resource_name(icon_name)}.xml"
        if check:
            actual = destination.read_text(encoding="utf-8") if destination.is_file() else None
            if actual != expected:
                mismatches.append(str(destination.relative_to(REPO_ROOT)))
        else:
            destination.write_text(expected, encoding="utf-8")
            print(f"generated {destination.relative_to(REPO_ROOT)}")

    if check:
        if mismatches:
            print("generated drawables are stale:", file=sys.stderr)
            for mismatch in mismatches:
                print(f"  {mismatch}", file=sys.stderr)
            return 1
        print(f"verified {len(icon_names)} generated drawables")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Generate Android VectorDrawables from shared Quiet Glyph SVGs."
    )
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument(
        "--icons",
        nargs="+",
        metavar="NAME",
        help="icon slugs from shared/icons/svg (default: Android integration set)",
    )
    selection.add_argument(
        "--all",
        action="store_true",
        help="generate every SVG in shared/icons/svg",
    )
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=DEFAULT_OUTPUT_DIR,
        help=f"destination directory (default: {DEFAULT_OUTPUT_DIR.relative_to(REPO_ROOT)})",
    )
    parser.add_argument(
        "--render-dp",
        type=float,
        default=18.0,
        help=(
            "intended display size used to compensate stroke width for regular "
            "icons (default: 18; settings categories stay at 22)"
        ),
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="verify committed drawables match the generated output",
    )
    args = parser.parse_args()

    if args.icons:
        icon_names = args.icons
    elif args.all:
        icon_names = sorted(path.stem for path in SVG_DIR.glob("*.svg"))
    else:
        icon_names = list(DEFAULT_ICONS)

    try:
        return _generate(
            icon_names,
            args.output_dir.resolve(),
            args.render_dp,
            args.check,
        )
    except GenerationError as error:
        print(f"error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
