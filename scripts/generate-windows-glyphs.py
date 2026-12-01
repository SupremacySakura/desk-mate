#!/usr/bin/env python3
"""Generate Direct2D-ready static path data from the shared Quiet Glyph SVGs."""

from __future__ import annotations

import argparse
import json
import math
import re
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_SVG_DIR = REPO_ROOT / "shared" / "icons" / "svg"
DEFAULT_MANIFEST = REPO_ROOT / "shared" / "icons" / "manifest.json"
DEFAULT_HEADER = REPO_ROOT / "apps" / "windows-host" / "src" / "studio_ui_glyph_data.hpp"
DEFAULT_SOURCE = REPO_ROOT / "apps" / "windows-host" / "src" / "studio_ui_glyph_data.cpp"

REQUIRED_ICONS = {
    "settings",
    "display",
    "touch",
    "audio",
    "audio-off",
    "video",
    "update",
    "diagnostics",
    "permissions",
    "refresh",
    "reconnect",
    "power",
    "more",
    "back",
    "close",
    "check",
    "warning",
    "info",
    "chevron-down",
    "chevron-right",
}

TOKEN_RE = re.compile(
    r"[MmZzLlHhVvCcSsQqTtAa]|[-+]?(?:(?:\d+\.\d*)|(?:\.\d+)|(?:\d+))(?:[eE][-+]?\d+)?"
)
COMMAND_ARITY = {
    "M": 2,
    "L": 2,
    "H": 1,
    "V": 1,
    "C": 6,
    "S": 4,
    "Q": 4,
    "T": 2,
    "A": 7,
}


class SvgError(ValueError):
    pass


@dataclass(frozen=True)
class Point:
    x: float
    y: float


ZERO = Point(0.0, 0.0)


@dataclass(frozen=True)
class Command:
    kind: str
    p0: Point = ZERO
    p1: Point = ZERO
    p2: Point = ZERO


@dataclass
class Icon:
    name: str
    view_box_width: float
    view_box_height: float
    stroke_width: float
    fill_paths: list[list[Command]]
    stroke_paths: list[list[Command]]


def local_name(tag: str) -> str:
    return tag.rsplit("}", 1)[-1]


def parse_float(value: str, what: str) -> float:
    try:
        number = float(value)
    except (TypeError, ValueError) as exc:
        raise SvgError(f"{what}: expected a number, got {value!r}") from exc
    if not math.isfinite(number):
        raise SvgError(f"{what}: expected a finite number, got {value!r}")
    return number


def parse_style(value: str | None) -> dict[str, str]:
    result: dict[str, str] = {}
    if not value:
        return result
    for item in value.split(";"):
        if not item.strip():
            continue
        key, sep, val = item.partition(":")
        if not sep:
            raise SvgError(f"invalid style entry: {item!r}")
        result[key.strip()] = val.strip()
    return result


def parse_points(value: str) -> list[Point]:
    matches = TOKEN_RE.findall(value)
    if not matches:
        return []
    gap_text = TOKEN_RE.sub("", value)
    if gap_text.strip(" \t\r\n,"):
        raise SvgError(f"invalid points data: {value!r}")
    if len(matches) % 2 != 0:
        raise SvgError(f"points data must contain coordinate pairs: {value!r}")
    return [
        Point(float(matches[index]), float(matches[index + 1]))
        for index in range(0, len(matches), 2)
    ]


def line_commands(start: Point, end: Point) -> list[Command]:
    return [Command("Move", start), Command("Line", end)]


def circle_commands(cx: float, cy: float, radius: float) -> list[Command]:
    if radius <= 0.0:
        return []
    kappa = 0.5522847498307936
    k = radius * kappa
    return [
        Command("Move", Point(cx + radius, cy)),
        Command(
            "Cubic",
            Point(cx + radius, cy + k),
            Point(cx + k, cy + radius),
            Point(cx, cy + radius),
        ),
        Command(
            "Cubic",
            Point(cx - k, cy + radius),
            Point(cx - radius, cy + k),
            Point(cx - radius, cy),
        ),
        Command(
            "Cubic",
            Point(cx - radius, cy - k),
            Point(cx - k, cy - radius),
            Point(cx, cy - radius),
        ),
        Command(
            "Cubic",
            Point(cx + k, cy - radius),
            Point(cx + radius, cy - k),
            Point(cx + radius, cy),
        ),
        Command("Close"),
    ]


def rect_commands(
    x: float, y: float, width: float, height: float, rx: float, ry: float
) -> list[Command]:
    if width <= 0.0 or height <= 0.0:
        return []
    rx = max(0.0, min(rx, width * 0.5))
    ry = max(0.0, min(ry, height * 0.5))
    if rx <= 0.0 or ry <= 0.0:
        return [
            Command("Move", Point(x, y)),
            Command("Line", Point(x + width, y)),
            Command("Line", Point(x + width, y + height)),
            Command("Line", Point(x, y + height)),
            Command("Close"),
        ]

    kappa = 0.5522847498307936
    kx = rx * kappa
    ky = ry * kappa
    right = x + width
    bottom = y + height
    return [
        Command("Move", Point(x + rx, y)),
        Command("Line", Point(right - rx, y)),
        Command(
            "Cubic",
            Point(right - rx + kx, y),
            Point(right, y + ry - ky),
            Point(right, y + ry),
        ),
        Command("Line", Point(right, bottom - ry)),
        Command(
            "Cubic",
            Point(right, bottom - ry + ky),
            Point(right - rx + kx, bottom),
            Point(right - rx, bottom),
        ),
        Command("Line", Point(x + rx, bottom)),
        Command(
            "Cubic",
            Point(x + rx - kx, bottom),
            Point(x, bottom - ry + ky),
            Point(x, bottom - ry),
        ),
        Command("Line", Point(x, y + ry)),
        Command(
            "Cubic",
            Point(x, y + ry - ky),
            Point(x + rx - kx, y),
            Point(x + rx, y),
        ),
        Command("Close"),
    ]


def tokenize_path(data: str) -> list[str]:
    tokens: list[str] = []
    cursor = 0
    for match in TOKEN_RE.finditer(data):
        gap = data[cursor : match.start()]
        if gap.strip(" \t\r\n,"):
            raise SvgError(f"unsupported path syntax near {gap!r}")
        tokens.append(match.group())
        cursor = match.end()
    tail = data[cursor:]
    if tail.strip(" \t\r\n,"):
        raise SvgError(f"unsupported path syntax near {tail!r}")
    return tokens


def vector_angle(ux: float, uy: float, vx: float, vy: float) -> float:
    dot = max(-1.0, min(1.0, ux * vx + uy * vy))
    cross = ux * vy - uy * vx
    return math.atan2(cross, dot)


def arc_to_cubics(
    start: Point,
    rx: float,
    ry: float,
    rotation_degrees: float,
    large_arc: bool,
    sweep: bool,
    end: Point,
) -> list[Command]:
    if start == end:
        return []
    rx = abs(rx)
    ry = abs(ry)
    if rx <= 0.0 or ry <= 0.0:
        return [Command("Line", end)]

    phi = math.radians(rotation_degrees % 360.0)
    cos_phi = math.cos(phi)
    sin_phi = math.sin(phi)

    dx = (start.x - end.x) * 0.5
    dy = (start.y - end.y) * 0.5
    x1p = cos_phi * dx + sin_phi * dy
    y1p = -sin_phi * dx + cos_phi * dy

    radii_scale = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry)
    if radii_scale > 1.0:
        scale = math.sqrt(radii_scale)
        rx *= scale
        ry *= scale

    rx2 = rx * rx
    ry2 = ry * ry
    x1p2 = x1p * x1p
    y1p2 = y1p * y1p
    denominator = rx2 * y1p2 + ry2 * x1p2
    numerator = max(0.0, rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2)
    coefficient = 0.0
    if denominator > 0.0:
        coefficient = math.sqrt(numerator / denominator)
        if large_arc == sweep:
            coefficient = -coefficient

    cxp = coefficient * rx * y1p / ry
    cyp = -coefficient * ry * x1p / rx
    cx = cos_phi * cxp - sin_phi * cyp + (start.x + end.x) * 0.5
    cy = sin_phi * cxp + cos_phi * cyp + (start.y + end.y) * 0.5

    start_vector = ((x1p - cxp) / rx, (y1p - cyp) / ry)
    end_vector = ((-x1p - cxp) / rx, (-y1p - cyp) / ry)
    theta_start = vector_angle(1.0, 0.0, start_vector[0], start_vector[1])
    theta_delta = vector_angle(
        start_vector[0], start_vector[1], end_vector[0], end_vector[1]
    )
    if not sweep and theta_delta > 0.0:
        theta_delta -= math.tau
    elif sweep and theta_delta < 0.0:
        theta_delta += math.tau

    segment_count = max(1, int(math.ceil(abs(theta_delta) / (math.pi * 0.5) - 1e-9)))
    segment_delta = theta_delta / segment_count
    tangents = 4.0 / 3.0 * math.tan(segment_delta * 0.25)

    def ellipse_point(theta: float) -> Point:
        ex = rx * math.cos(theta)
        ey = ry * math.sin(theta)
        return Point(
            cx + cos_phi * ex - sin_phi * ey,
            cy + sin_phi * ex + cos_phi * ey,
        )

    def ellipse_tangent(theta: float) -> Point:
        ex = -rx * math.sin(theta)
        ey = ry * math.cos(theta)
        return Point(
            cos_phi * ex - sin_phi * ey,
            sin_phi * ex + cos_phi * ey,
        )

    commands: list[Command] = []
    theta = theta_start
    for index in range(segment_count):
        next_theta = theta + segment_delta
        p0 = ellipse_point(theta)
        p3 = ellipse_point(next_theta)
        t0 = ellipse_tangent(theta)
        t3 = ellipse_tangent(next_theta)
        p1 = Point(p0.x + tangents * t0.x, p0.y + tangents * t0.y)
        p2 = Point(p3.x - tangents * t3.x, p3.y - tangents * t3.y)
        if index == 0:
            p0 = start
        if index == segment_count - 1:
            p3 = end
        commands.append(Command("Cubic", p1, p2, p3))
        theta = next_theta
    return commands


def parse_path_data(data: str) -> list[Command]:
    tokens = tokenize_path(data)
    if not tokens:
        return []

    commands: list[Command] = []
    current = ZERO
    subpath_start = ZERO
    active: str | None = None
    last_cubic_control: Point | None = None
    last_quadratic_control: Point | None = None
    index = 0

    def read_args(count: int) -> list[float]:
        nonlocal index
        if index + count > len(tokens):
            raise SvgError(f"path command {active!r} needs {count} parameters")
        values: list[float] = []
        for offset in range(count):
            token = tokens[index + offset]
            if is_command_token(token):
                raise SvgError(f"path command {active!r} needs {count} parameters")
            values.append(float(token))
        index += count
        return values

    while index < len(tokens):
        token = tokens[index]
        if is_command_token(token):
            active = token
            index += 1
            if active in "Zz":
                commands.append(Command("Close"))
                current = subpath_start
                last_cubic_control = None
                last_quadratic_control = None
                active = None
            continue
        if active is None:
            raise SvgError(f"path data has a number without a command: {token!r}")

        upper = active.upper()
        arity = COMMAND_ARITY[upper]
        values = read_args(arity)
        relative = active.islower()
        ox = current.x if relative else 0.0
        oy = current.y if relative else 0.0

        if upper == "M":
            current = Point(values[0] + ox, values[1] + oy)
            subpath_start = current
            commands.append(Command("Move", current))
            active = "l" if relative else "L"
            last_cubic_control = None
            last_quadratic_control = None
            continue

        if upper == "L":
            current = Point(values[0] + ox, values[1] + oy)
            commands.append(Command("Line", current))
            last_cubic_control = None
            last_quadratic_control = None
            continue

        if upper == "H":
            current = Point(values[0] + ox, current.y)
            commands.append(Command("Line", current))
            last_cubic_control = None
            last_quadratic_control = None
            continue

        if upper == "V":
            current = Point(current.x, values[0] + oy)
            commands.append(Command("Line", current))
            last_cubic_control = None
            last_quadratic_control = None
            continue

        if upper == "C":
            c1 = Point(values[0] + ox, values[1] + oy)
            c2 = Point(values[2] + ox, values[3] + oy)
            end = Point(values[4] + ox, values[5] + oy)
            commands.append(Command("Cubic", c1, c2, end))
            current = end
            last_cubic_control = c2
            last_quadratic_control = None
            continue

        if upper == "S":
            if last_cubic_control is None:
                c1 = current
            else:
                c1 = Point(
                    current.x * 2.0 - last_cubic_control.x,
                    current.y * 2.0 - last_cubic_control.y,
                )
            c2 = Point(values[0] + ox, values[1] + oy)
            end = Point(values[2] + ox, values[3] + oy)
            commands.append(Command("Cubic", c1, c2, end))
            current = end
            last_cubic_control = c2
            last_quadratic_control = None
            continue

        if upper == "Q":
            control = Point(values[0] + ox, values[1] + oy)
            end = Point(values[2] + ox, values[3] + oy)
            c1 = Point(
                current.x + (control.x - current.x) * (2.0 / 3.0),
                current.y + (control.y - current.y) * (2.0 / 3.0),
            )
            c2 = Point(
                end.x + (control.x - end.x) * (2.0 / 3.0),
                end.y + (control.y - end.y) * (2.0 / 3.0),
            )
            commands.append(Command("Cubic", c1, c2, end))
            current = end
            last_cubic_control = None
            last_quadratic_control = control
            continue

        if upper == "T":
            if last_quadratic_control is None:
                control = current
            else:
                control = Point(
                    current.x * 2.0 - last_quadratic_control.x,
                    current.y * 2.0 - last_quadratic_control.y,
                )
            end = Point(values[0] + ox, values[1] + oy)
            c1 = Point(
                current.x + (control.x - current.x) * (2.0 / 3.0),
                current.y + (control.y - current.y) * (2.0 / 3.0),
            )
            c2 = Point(
                end.x + (control.x - end.x) * (2.0 / 3.0),
                end.y + (control.y - end.y) * (2.0 / 3.0),
            )
            commands.append(Command("Cubic", c1, c2, end))
            current = end
            last_cubic_control = None
            last_quadratic_control = control
            continue

        if upper == "A":
            end = Point(values[5] + ox, values[6] + oy)
            arc_commands = arc_to_cubics(
                current,
                values[0],
                values[1],
                values[2],
                bool(values[3]),
                bool(values[4]),
                end,
            )
            commands.extend(arc_commands)
            current = end
            last_cubic_control = None
            last_quadratic_control = None
            continue

        raise SvgError(f"unsupported path command: {active!r}")

    return commands


def is_command_token(token: str) -> bool:
    return len(token) == 1 and token.isalpha()


def parse_view_box(root: ET.Element, svg_path: Path) -> tuple[float, float]:
    raw = root.attrib.get("viewBox", "").strip()
    if not raw:
        raise SvgError(f"{svg_path.name}: missing viewBox")
    parts = re.split(r"[\s,]+", raw)
    if len(parts) != 4:
        raise SvgError(f"{svg_path.name}: invalid viewBox {raw!r}")
    values = [parse_float(part, "viewBox") for part in parts]
    width = values[2]
    height = values[3]
    if width <= 0.0 or height <= 0.0:
        raise SvgError(f"{svg_path.name}: viewBox must have positive dimensions")
    if not math.isclose(width, height, rel_tol=0.0, abs_tol=1e-6):
        raise SvgError(f"{svg_path.name}: expected a square viewBox, got {width}x{height}")
    return width, height


def parse_svg(svg_path: Path) -> Icon:
    try:
        root = ET.parse(svg_path).getroot()
    except ET.ParseError as exc:
        raise SvgError(f"{svg_path.name}: invalid XML: {exc}") from exc
    if local_name(root.tag) != "svg":
        raise SvgError(f"{svg_path.name}: root element is not <svg>")

    view_box_width, view_box_height = parse_view_box(root, svg_path)
    root_style = parse_style(root.attrib.get("style"))
    inherited: dict[str, str] = dict(root.attrib)
    inherited.update(root_style)
    stroke_width = parse_float(inherited.get("stroke-width", "1.5"), "stroke-width")
    if stroke_width <= 0.0:
        raise SvgError(f"{svg_path.name}: stroke-width must be positive")
    if inherited.get("stroke-linecap", "butt").lower() != "round":
        raise SvgError(f"{svg_path.name}: only round stroke caps are supported")
    if inherited.get("stroke-linejoin", "miter").lower() != "round":
        raise SvgError(f"{svg_path.name}: only round stroke joins are supported")

    fill_paths: list[list[Command]] = []
    stroke_paths: list[list[Command]] = []

    def visit(element: ET.Element, parent_style: dict[str, str], source: Path) -> None:
        tag = local_name(element.tag)
        if tag in {"title", "desc", "metadata", "defs", "clipPath"}:
            return
        if element.attrib.get("transform"):
            raise SvgError(f"{source.name}: transforms are not supported")

        current_style = dict(parent_style)
        current_style.update(element.attrib)
        current_style.update(parse_style(element.attrib.get("style")))

        if tag in {"svg", "g"}:
            for child in element:
                visit(child, current_style, source)
            return

        fill = current_style.get("fill", "black")
        stroke = current_style.get("stroke", "none")
        has_fill = fill.lower() not in {"none", "transparent"}
        has_stroke = stroke.lower() not in {"none", "transparent"}
        element_stroke_width = parse_float(
            current_style.get("stroke-width", str(stroke_width)), "stroke-width"
        )
        if has_stroke and not math.isclose(
            element_stroke_width, stroke_width, rel_tol=0.0, abs_tol=1e-6
        ):
            raise SvgError(
                f"{source.name}: per-element stroke-width is not supported"
            )
        if has_stroke:
            if current_style.get("stroke-linecap", "butt").lower() != "round":
                raise SvgError(f"{source.name}: only round stroke caps are supported")
            if current_style.get("stroke-linejoin", "miter").lower() != "round":
                raise SvgError(f"{source.name}: only round stroke joins are supported")
        if current_style.get("fill-rule", "nonzero").lower() == "evenodd":
            raise SvgError(f"{source.name}: evenodd fill rule is not supported")

        commands: list[Command] = []
        if tag == "path":
            data = element.attrib.get("d")
            if data is None:
                raise SvgError(f"{source.name}: <path> is missing d")
            commands = parse_path_data(data)
        elif tag == "rect":
            x = parse_float(element.attrib.get("x", "0"), "rect x")
            y = parse_float(element.attrib.get("y", "0"), "rect y")
            width = parse_float(element.attrib.get("width", "0"), "rect width")
            height = parse_float(element.attrib.get("height", "0"), "rect height")
            rx = parse_float(element.attrib.get("rx", "0"), "rect rx")
            ry_raw = element.attrib.get("ry")
            ry = parse_float(ry_raw, "rect ry") if ry_raw is not None else rx
            commands = rect_commands(x, y, width, height, rx, ry)
        elif tag == "circle":
            cx = parse_float(element.attrib.get("cx", "0"), "circle cx")
            cy = parse_float(element.attrib.get("cy", "0"), "circle cy")
            radius = parse_float(element.attrib.get("r", "0"), "circle r")
            commands = circle_commands(cx, cy, radius)
        elif tag == "line":
            commands = line_commands(
                Point(
                    parse_float(element.attrib.get("x1", "0"), "line x1"),
                    parse_float(element.attrib.get("y1", "0"), "line y1"),
                ),
                Point(
                    parse_float(element.attrib.get("x2", "0"), "line x2"),
                    parse_float(element.attrib.get("y2", "0"), "line y2"),
                ),
            )
        elif tag in {"polyline", "polygon"}:
            points = parse_points(element.attrib.get("points", ""))
            if points:
                commands = [Command("Move", points[0])]
                commands.extend(Command("Line", point) for point in points[1:])
                if tag == "polygon":
                    commands.append(Command("Close"))
        else:
            raise SvgError(f"{source.name}: unsupported SVG element <{tag}>")

        if not commands:
            return
        if has_fill:
            fill_paths.append(commands)
        if has_stroke:
            stroke_paths.append(commands)

    visit(root, inherited, svg_path)
    if not fill_paths and not stroke_paths:
        raise SvgError(f"{svg_path.name}: contains no drawable geometry")
    return Icon(
        name=svg_path.stem,
        view_box_width=view_box_width,
        view_box_height=view_box_height,
        stroke_width=stroke_width,
        fill_paths=fill_paths,
        stroke_paths=stroke_paths,
    )


def cpp_float(value: float) -> str:
    value = round(value, 6)
    if abs(value) < 0.0000005:
        value = 0.0
    text = f"{value:.6f}".rstrip("0").rstrip(".")
    if "." not in text:
        text += ".0"
    return text + "f"


def render_header() -> str:
    return """\
// Generated by scripts/generate-windows-glyphs.py. Do not edit by hand.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace deskmate::windows::studio_ui::glyphs {

enum class CommandType : std::uint8_t {
  Move,
  Line,
  Cubic,
  Close,
};

struct Point {
  float x;
  float y;
};

struct Command {
  CommandType type;
  Point p0;
  Point p1;
  Point p2;
};

struct Path {
  const Command* commands;
  std::size_t command_count;
};

struct Icon {
  const char* name;
  float view_box_width;
  float view_box_height;
  float stroke_width;
  const Path* fill_paths;
  std::size_t fill_path_count;
  const Path* stroke_paths;
  std::size_t stroke_path_count;
};

const Icon* find(std::string_view name) noexcept;

}  // namespace deskmate::windows::studio_ui::glyphs
"""


def render_source(icons: list[Icon]) -> str:
    lines = [
        "// Generated by scripts/generate-windows-glyphs.py. Do not edit by hand.",
        '#include "studio_ui_glyph_data.hpp"',
        "",
        "namespace deskmate::windows::studio_ui::glyphs {",
        "namespace {",
        "",
    ]

    for icon_index, icon in enumerate(icons):
        for group_name, paths in (
            ("Fill", icon.fill_paths),
            ("Stroke", icon.stroke_paths),
        ):
            for path_index, commands in enumerate(paths):
                array_name = f"kIcon{icon_index:02d}{group_name}{path_index}Commands"
                lines.append(f"constexpr Command {array_name}[] = {{")
                for command in commands:
                    point0 = f"{{{cpp_float(command.p0.x)}, {cpp_float(command.p0.y)}}}"
                    point1 = f"{{{cpp_float(command.p1.x)}, {cpp_float(command.p1.y)}}}"
                    point2 = f"{{{cpp_float(command.p2.x)}, {cpp_float(command.p2.y)}}}"
                    lines.append(
                        f"    {{CommandType::{command.kind}, {point0}, {point1}, {point2}}},"
                    )
                lines.append("};")
                lines.append("")

            if paths:
                path_array_name = f"kIcon{icon_index:02d}{group_name}Paths"
                lines.append(f"constexpr Path {path_array_name}[] = {{")
                for path_index, commands in enumerate(paths):
                    commands_name = (
                        f"kIcon{icon_index:02d}{group_name}{path_index}Commands"
                    )
                    lines.append(f"    {{{commands_name}, {len(commands)}}},")
                lines.append("};")
                lines.append("")

    lines.append("constexpr Icon kIcons[] = {")
    for icon_index, icon in enumerate(icons):
        fill_paths = (
            f"kIcon{icon_index:02d}FillPaths" if icon.fill_paths else "nullptr"
        )
        stroke_paths = (
            f"kIcon{icon_index:02d}StrokePaths" if icon.stroke_paths else "nullptr"
        )
        lines.append(
            "    {"
            f"{json.dumps(icon.name)}, "
            f"{cpp_float(icon.view_box_width)}, "
            f"{cpp_float(icon.view_box_height)}, "
            f"{cpp_float(icon.stroke_width)}, "
            f"{fill_paths}, {len(icon.fill_paths)}, "
            f"{stroke_paths}, {len(icon.stroke_paths)}"
            "},"
        )
    lines.extend(
        [
            "};",
            "",
            "}  // namespace",
            "",
            "const Icon* find(std::string_view name) noexcept {",
            "  for (const Icon& icon : kIcons) {",
            "    if (name == icon.name) {",
            "      return &icon;",
            "    }",
            "  }",
            "  return nullptr;",
            "}",
            "",
            "}  // namespace deskmate::windows::studio_ui::glyphs",
            "",
        ]
    )
    return "\n".join(lines)


def load_manifest_names(manifest_path: Path) -> list[str]:
    try:
        data = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise SvgError(f"cannot read {manifest_path}: {exc}") from exc
    names = []
    for item in data.get("icons", []):
        name = item.get("name")
        if not isinstance(name, str) or not name:
            raise SvgError(f"{manifest_path}: icon entry without a valid name")
        names.append(name)
    return names


def generate(
    svg_dir: Path, manifest_path: Path, header_path: Path, source_path: Path
) -> tuple[dict[Path, str], list[Icon]]:
    manifest_names = load_manifest_names(manifest_path)
    svg_paths = sorted(svg_dir.glob("*.svg"))
    if not svg_paths:
        raise SvgError(f"no SVG icons found in {svg_dir}")
    actual_names = {path.stem for path in svg_paths}
    missing_from_disk = sorted(set(manifest_names) - actual_names)
    missing_from_manifest = sorted(actual_names - set(manifest_names))
    if missing_from_disk:
        raise SvgError(
            "manifest icons missing SVG sources: " + ", ".join(missing_from_disk)
        )
    if missing_from_manifest:
        raise SvgError(
            "SVG sources missing manifest entries: " + ", ".join(missing_from_manifest)
        )
    missing_required = sorted(REQUIRED_ICONS - actual_names)
    if missing_required:
        raise SvgError("required icons missing: " + ", ".join(missing_required))

    icons = [parse_svg(path) for path in svg_paths]
    outputs = {
        header_path: render_header(),
        source_path: render_source(icons),
    }
    return outputs, icons


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--svg-dir", type=Path, default=DEFAULT_SVG_DIR)
    parser.add_argument("--manifest", type=Path, default=DEFAULT_MANIFEST)
    parser.add_argument("--header", type=Path, default=DEFAULT_HEADER)
    parser.add_argument("--source", type=Path, default=DEFAULT_SOURCE)
    parser.add_argument(
        "--check",
        action="store_true",
        help="verify committed generated files match the SVG sources",
    )
    args = parser.parse_args()

    try:
        outputs, icons = generate(
            args.svg_dir.resolve(),
            args.manifest.resolve(),
            args.header.resolve(),
            args.source.resolve(),
        )
    except SvgError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    if args.check:
        stale: list[Path] = []
        for path, content in outputs.items():
            try:
                current = path.read_text(encoding="utf-8")
            except OSError as exc:
                print(f"error: cannot read {path}: {exc}", file=sys.stderr)
                return 1
            if current != content:
                stale.append(path)
        if stale:
            for path in stale:
                print(f"stale: {path}", file=sys.stderr)
            print(
                "error: generated glyph data is out of date; "
                "run python3 scripts/generate-windows-glyphs.py",
                file=sys.stderr,
            )
            return 1
        print(
            f"ok: {len(icons)} Quiet Glyph icons and generated C++ data are in sync"
        )
        return 0

    for path, content in outputs.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
        print(f"wrote {path.relative_to(REPO_ROOT)}")
    fill_count = sum(len(icon.fill_paths) for icon in icons)
    stroke_count = sum(len(icon.stroke_paths) for icon in icons)
    print(
        f"generated {len(icons)} icons, {fill_count} fill paths, "
        f"{stroke_count} stroke paths"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
