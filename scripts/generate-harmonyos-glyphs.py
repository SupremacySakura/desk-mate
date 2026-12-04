#!/usr/bin/env python3
"""Generate the HarmonyOS Quiet Glyph path table from shared/icons/svg.

The HarmonyOS client renders glyphs with ArkUI Shape/Path so it can tint them
with ResourceColor at runtime. This script converts every SVG primitive to a
path command string and keeps fill-only geometry separate from stroked
geometry. It uses only the Python standard library.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path
from typing import Dict, List, Tuple


ROOT = Path(__file__).resolve().parents[1]
SVG_DIR = ROOT / "shared" / "icons" / "svg"
MANIFEST_PATH = ROOT / "shared" / "icons" / "manifest.json"
OUTPUT_PATH = (
    ROOT
    / "apps"
    / "harmonyos-client"
    / "entry"
    / "src"
    / "main"
    / "ets"
    / "components"
    / "StudioGlyphData.ets"
)

VIEWBOX = (0.0, 0.0, 24.0, 24.0)
EXPECTED_ICON_COUNT = 40
STYLE_KEYS = (
    "fill",
    "stroke",
    "stroke-width",
    "stroke-linecap",
    "stroke-linejoin",
)
SKIPPED_TAGS = {"title", "desc", "metadata"}
PRIMITIVE_TAGS = {"path", "circle", "ellipse", "rect", "line", "polyline", "polygon"}


class GenerationError(RuntimeError):
    pass


def local_name(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def fail(message: str) -> None:
    raise GenerationError(message)


def format_number(value: float) -> str:
    if abs(value) < 1e-9:
        value = 0.0
    text = f"{value:.6f}".rstrip("0").rstrip(".")
    return text if text and text != "-0" else "0"


def parse_number(value: str, context: str) -> float:
    try:
        return float(value)
    except ValueError:
        fail(f"{context}: expected a number, got {value!r}")
        raise AssertionError("unreachable")


def element_number(element: ET.Element, name: str, default: float, context: str) -> float:
    raw = element.attrib.get(name)
    return default if raw is None else parse_number(raw, f"{context} @{name}")


def parse_style_attribute(raw: str, context: str) -> Dict[str, str]:
    declarations: Dict[str, str] = {}
    for declaration in raw.split(";"):
        declaration = declaration.strip()
        if not declaration:
            continue
        if ":" not in declaration:
            fail(f"{context}: malformed style declaration {declaration!r}")
        key, value = declaration.split(":", 1)
        key = key.strip()
        value = value.strip()
        if key not in STYLE_KEYS:
            fail(f"{context}: unsupported style property {key!r}")
        declarations[key] = value
    return declarations


def resolve_style(element: ET.Element, inherited: Dict[str, str], context: str) -> Dict[str, str]:
    style = dict(inherited)
    for key in STYLE_KEYS:
        value = element.attrib.get(key)
        if value is not None:
            style[key] = value.strip()
    inline_style = element.attrib.get("style")
    if inline_style:
        style.update(parse_style_attribute(inline_style, context))
    return style


def parse_points(element: ET.Element, context: str) -> List[Tuple[float, float]]:
    raw = element.attrib.get("points", "").strip()
    if not raw:
        fail(f"{context}: missing points attribute")
    values = [value for value in re.split(r"[\s,]+", raw) if value]
    if len(values) % 2 != 0:
        fail(f"{context}: points must contain x/y pairs")
    numbers = [parse_number(value, f"{context} @points") for value in values]
    return list(zip(numbers[0::2], numbers[1::2]))


def circle_commands(cx: float, cy: float, rx: float, ry: float) -> str:
    left = format_number(cx - rx)
    right = format_number(cx + rx)
    center = format_number(cy)
    command = (
        f"M{left} {center}"
        f"A{format_number(rx)} {format_number(ry)} 0 1 0 {right} {center}"
        f"A{format_number(rx)} {format_number(ry)} 0 1 0 {left} {center}Z"
    )
    return command


def rounded_rect_commands(
    x: float, y: float, width: float, height: float, rx: float, ry: float
) -> str:
    if width <= 0 or height <= 0:
        fail("rect width and height must be positive")
    rx = min(max(rx, 0.0), width / 2.0)
    ry = min(max(ry, 0.0), height / 2.0)
    if rx > 0 and ry <= 0:
        ry = rx
    if ry > 0 and rx <= 0:
        rx = ry

    x0 = format_number(x)
    x1 = format_number(x + width)
    y0 = format_number(y)
    y1 = format_number(y + height)
    if rx <= 0 or ry <= 0:
        return f"M{x0} {y0}H{x1}V{y1}H{x0}Z"

    xr0 = format_number(x + rx)
    xr1 = format_number(x + width - rx)
    yr0 = format_number(y + ry)
    yr1 = format_number(y + height - ry)
    rx_text = format_number(rx)
    ry_text = format_number(ry)
    return (
        f"M{xr0} {y0}"
        f"H{xr1}"
        f"A{rx_text} {ry_text} 0 0 1 {x1} {yr0}"
        f"V{yr1}"
        f"A{rx_text} {ry_text} 0 0 1 {xr1} {y1}"
        f"H{xr0}"
        f"A{rx_text} {ry_text} 0 0 1 {x0} {yr1}"
        f"V{yr0}"
        f"A{rx_text} {ry_text} 0 0 1 {xr0} {y0}Z"
    )


def primitive_to_commands(element: ET.Element, tag: str, context: str) -> str:
    if tag == "path":
        raw = element.attrib.get("d", "").strip()
        if not raw:
            fail(f"{context}: path is missing a d attribute")
        return re.sub(r"\s+", " ", raw)

    if tag == "circle":
        cx = element_number(element, "cx", 0.0, context)
        cy = element_number(element, "cy", 0.0, context)
        r = element_number(element, "r", 0.0, context)
        if r <= 0:
            fail(f"{context}: circle radius must be positive")
        return circle_commands(cx, cy, r, r)

    if tag == "ellipse":
        cx = element_number(element, "cx", 0.0, context)
        cy = element_number(element, "cy", 0.0, context)
        rx = element_number(element, "rx", 0.0, context)
        ry = element_number(element, "ry", 0.0, context)
        if rx <= 0 or ry <= 0:
            fail(f"{context}: ellipse radii must be positive")
        return circle_commands(cx, cy, rx, ry)

    if tag == "rect":
        x = element_number(element, "x", 0.0, context)
        y = element_number(element, "y", 0.0, context)
        width = element_number(element, "width", 0.0, context)
        height = element_number(element, "height", 0.0, context)
        radius = element.attrib.get("rx", element.attrib.get("ry"))
        rx = 0.0 if radius is None else parse_number(radius, f"{context} @rx")
        ry = element_number(element, "ry", rx, context)
        return rounded_rect_commands(x, y, width, height, rx, ry)

    if tag == "line":
        x1 = format_number(element_number(element, "x1", 0.0, context))
        y1 = format_number(element_number(element, "y1", 0.0, context))
        x2 = format_number(element_number(element, "x2", 0.0, context))
        y2 = format_number(element_number(element, "y2", 0.0, context))
        return f"M{x1} {y1}L{x2} {y2}"

    if tag in {"polyline", "polygon"}:
        points = parse_points(element, context)
        if not points:
            fail(f"{context}: points must not be empty")
        command = f"M{format_number(points[0][0])} {format_number(points[0][1])}"
        for x, y in points[1:]:
            command += f"L{format_number(x)} {format_number(y)}"
        if tag == "polygon":
            command += "Z"
        return command

    fail(f"{context}: unsupported SVG element <{tag}>")
    raise AssertionError("unreachable")


def style_kind(value: str, property_name: str, context: str) -> str:
    normalized = value.strip().lower()
    if normalized in {"none", "transparent"}:
        return "none"
    if normalized == "currentcolor":
        return "currentColor"
    fail(f"{context}: {property_name} must be currentColor or none, got {value!r}")
    raise AssertionError("unreachable")


def collect_paths(
    element: ET.Element,
    inherited: Dict[str, str],
    strokes: List[str],
    fills: List[str],
    context: str,
) -> None:
    if element.attrib.get("transform"):
        fail(f"{context}: transform attributes are not supported")

    style = resolve_style(element, inherited, context)
    fill = style_kind(style.get("fill", "black"), "fill", context)
    stroke = style_kind(style.get("stroke", "none"), "stroke", context)
    stroke_width = parse_number(style.get("stroke-width", "1"), f"{context} @stroke-width")
    linecap = style.get("stroke-linecap", "butt").lower()
    linejoin = style.get("stroke-linejoin", "miter").lower()

    if stroke == "currentColor" and stroke_width > 0:
        if linecap != "round":
            fail(f"{context}: stroke-linecap must be round")
        if linejoin != "round":
            fail(f"{context}: stroke-linejoin must be round")
        strokes.append(primitive_to_commands(element, local_name(element.tag), context))
    if fill == "currentColor":
        fills.append(primitive_to_commands(element, local_name(element.tag), context))
    if fill != "currentColor" and (stroke != "currentColor" or stroke_width <= 0):
        fail(f"{context}: element has neither currentColor fill nor stroke")


def walk(
    element: ET.Element,
    inherited: Dict[str, str],
    strokes: List[str],
    fills: List[str],
    icon_name: str,
) -> None:
    tag = local_name(element.tag)
    context = f"{icon_name}.svg <{tag}>"
    if tag in SKIPPED_TAGS:
        return
    if element.attrib.get("transform"):
        fail(f"{context}: transform attributes are not supported")

    style = resolve_style(element, inherited, context)
    if tag == "g":
        for child in element:
            walk(child, style, strokes, fills, icon_name)
        return
    if tag not in PRIMITIVE_TAGS:
        fail(f"{context}: unsupported SVG element")
    collect_paths(element, inherited, strokes, fills, context)


def load_manifest() -> List[str]:
    try:
        manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        fail(f"cannot read {MANIFEST_PATH}: {error}")

    canvas = manifest.get("canvas", {})
    expected_canvas = {"width": 24, "height": 24, "liveArea": 20, "padding": 2}
    if canvas != expected_canvas:
        fail(f"manifest canvas changed: expected {expected_canvas}, got {canvas}")
    stroke = manifest.get("stroke", {})
    expected_stroke = {"width": 1.5, "cap": "round", "join": "round"}
    if stroke != expected_stroke:
        fail(f"manifest stroke changed: expected {expected_stroke}, got {stroke}")

    names = [icon["name"] for icon in manifest.get("icons", [])]
    if len(names) != EXPECTED_ICON_COUNT:
        fail(f"expected {EXPECTED_ICON_COUNT} icons in manifest, found {len(names)}")
    if len(set(names)) != len(names):
        fail("manifest contains duplicate icon names")
    return names


def read_icon(name: str) -> Tuple[List[str], List[str]]:
    path = SVG_DIR / f"{name}.svg"
    if not path.is_file():
        fail(f"missing SVG source: {path}")
    try:
        root = ET.parse(path).getroot()
    except ET.ParseError as error:
        fail(f"cannot parse {path}: {error}")

    if local_name(root.tag) != "svg":
        fail(f"{path}: root element is not <svg>")
    view_box_raw = root.attrib.get("viewBox", "")
    try:
        view_box = tuple(float(value) for value in re.split(r"[\s,]+", view_box_raw.strip()) if value)
    except ValueError:
        fail(f"{path}: invalid viewBox {view_box_raw!r}")
    if view_box != VIEWBOX:
        fail(f"{path}: expected viewBox 0 0 24 24, got {view_box_raw!r}")

    base_style = {
        "fill": "black",
        "stroke": "none",
        "stroke-width": "1",
        "stroke-linecap": "butt",
        "stroke-linejoin": "miter",
    }
    root_style = resolve_style(root, base_style, f"{name}.svg <svg>")
    if style_kind(root_style.get("fill", ""), "fill", name) != "none":
        fail(f"{path}: root fill must be none")
    if style_kind(root_style.get("stroke", ""), "stroke", name) != "currentColor":
        fail(f"{path}: root stroke must be currentColor")
    if abs(parse_number(root_style.get("stroke-width", "0"), f"{path} @stroke-width") - 1.5) > 1e-9:
        fail(f"{path}: root stroke-width must be 1.5")
    if root_style.get("stroke-linecap", "").lower() != "round":
        fail(f"{path}: root stroke-linecap must be round")
    if root_style.get("stroke-linejoin", "").lower() != "round":
        fail(f"{path}: root stroke-linejoin must be round")

    strokes: List[str] = []
    fills: List[str] = []
    for child in root:
        walk(child, root_style, strokes, fills, name)
    if not strokes and not fills:
        fail(f"{path}: no drawable geometry found")
    return strokes, fills


def quote_ts(value: str) -> str:
    return "'" + value.replace("\\", "\\\\").replace("'", "\\'") + "'"


def render(icons: List[Tuple[str, List[str], List[str]]]) -> str:
    lines = [
        "// Generated by scripts/generate-harmonyos-glyphs.py from shared/icons/svg.",
        "// Do not edit by hand; update the SVGs and rerun the generator.",
        "",
        "export interface StudioGlyphDefinition {",
        "  name: string;",
        "  strokePaths: Array<string>;",
        "  fillPaths: Array<string>;",
        "}",
        "",
        "export const STUDIO_GLYPHS: Array<StudioGlyphDefinition> = [",
    ]
    for name, strokes, fills in icons:
        lines.extend(["  {", f"    name: {quote_ts(name)},"])
        if strokes:
            lines.append("    strokePaths: [")
            lines.extend(f"      {quote_ts(command)}," for command in strokes)
            lines.append("    ],")
        else:
            lines.append("    strokePaths: [],")
        if fills:
            lines.append("    fillPaths: [")
            lines.extend(f"      {quote_ts(command)}," for command in fills)
            lines.append("    ]")
        else:
            lines.append("    fillPaths: []")
        lines.append("  },")
    lines.extend(["];", ""])
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check",
        action="store_true",
        help="verify that the checked-in ArkTS file matches the SVG sources",
    )
    args = parser.parse_args()

    try:
        names = load_manifest()
        svg_names = {path.stem for path in SVG_DIR.glob("*.svg")}
        unexpected = sorted(svg_names - set(names))
        if unexpected:
            fail(f"SVG files missing from manifest: {', '.join(unexpected)}")

        icons = []
        for name in names:
            strokes, fills = read_icon(name)
            icons.append((name, strokes, fills))
        rendered = render(icons)

        if args.check:
            if not OUTPUT_PATH.is_file():
                fail(f"generated file does not exist: {OUTPUT_PATH}")
            current = OUTPUT_PATH.read_text(encoding="utf-8")
            if current != rendered:
                fail(f"{OUTPUT_PATH} is stale; rerun this script")
            print(f"StudioGlyphData.ets is up to date ({len(icons)} icons).")
            return 0

        OUTPUT_PATH.parent.mkdir(parents=True, exist_ok=True)
        OUTPUT_PATH.write_text(rendered, encoding="utf-8")
        print(f"Wrote {OUTPUT_PATH.relative_to(ROOT)} ({len(icons)} icons).")
        return 0
    except GenerationError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
