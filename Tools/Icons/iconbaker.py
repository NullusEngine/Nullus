#!/usr/bin/env python3
"""IconBaker: manifest -> multi-size PNGs + generated C++.

The repository intentionally keeps this tool dependency-free (Python standard
library only) so CI and every workstation produce byte-identical output. The
built-in rasterizer supports the flat SVG subset used by Editor and Launcher
icons: rect(+rx), circle, ellipse(+rotate), polygon, and path M/L/H/V/C/A/Z
with multiple subpaths. Round joins and round or butt stroke caps are supported;
dashed strokes, text and gradients are rejected with a diagnostic.

Usage:
  python Tools/Icons/iconbaker.py            # build assets + generated code
  python Tools/Icons/iconbaker.py --check    # rebuild into a temp dir and compare
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import re
import shutil
import struct
import sys
import tempfile
import zlib
from pathlib import Path

SS = 8  # supersampling factor (fixed; part of the deterministic toolchain)
ROOT = Path(__file__).resolve().parents[2]
ICON_ROOT = ROOT / "Tools" / "Icons"
MANIFEST = ICON_ROOT / "icons.manifest.json"
SOURCE_ROOT = ICON_ROOT / "Source"
ASSET_OUT = ROOT / "App" / "Assets" / "Editor" / "Icons"
GENERATED_OUT = ROOT / "Project" / "Editor" / "Icons" / "Generated"
LAUNCHER_GENERATED_OUT = ROOT / "Project" / "Launcher" / "Gen"
ICON_CACHE = ROOT / "build" / "nullus-iconbaker-cache.json"

ATTR_RE = re.compile(r'([\w:-]+)="([^"]*)"')
ELEM_RE = re.compile(r'<(rect|circle|ellipse|polygon|path)\b([^>]*?)/?>', re.S)
NUM = r'[-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?'


class BakeError(RuntimeError):
    pass


def parse_color(text: str) -> tuple[int, int, int]:
    m = re.fullmatch(r"#([0-9a-fA-F]{6})", text.strip())
    if not m:
        raise BakeError(f"unsupported fill {text!r} (only #RRGGBB is supported)")
    value = int(m.group(1), 16)
    return (value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF


def arc_points(cx, cy, rx, ry, a0, a1, steps):
    return [
        (cx + rx * math.cos(a0 + (a1 - a0) * i / steps),
         cy + ry * math.sin(a0 + (a1 - a0) * i / steps))
        for i in range(steps + 1)
    ]


def rect_polygon(x, y, w, h, rx):
    if rx <= 0:
        return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]
    rx = min(rx, w / 2.0, h / 2.0)
    points = []
    points += arc_points(x + w - rx, y + rx, rx, rx, -math.pi / 2, 0, 24)
    points += arc_points(x + w - rx, y + h - rx, rx, rx, 0, math.pi / 2, 24)
    points += arc_points(x + rx, y + h - rx, rx, rx, math.pi / 2, math.pi, 24)
    points += arc_points(x + rx, y + rx, rx, rx, math.pi, math.pi * 1.5, 24)
    return points


def ellipse_loop(cx, cy, rx, ry, rotate_deg=0.0, steps=256):
    points = [
        (cx + rx * math.cos(2 * math.pi * i / steps),
         cy + ry * math.sin(2 * math.pi * i / steps))
        for i in range(steps)
    ]
    if rotate_deg:
        angle = math.radians(rotate_deg)
        ca, sa = math.cos(angle), math.sin(angle)
        points = [
            ((px - cx) * ca - (py - cy) * sa + cx,
             (px - cx) * sa + (py - cy) * ca + cy)
            for px, py in points
        ]
    return points


def append_arc_points(start, rx, ry, rotation, large_arc, sweep, end, steps):
    rx, ry = abs(rx), abs(ry)
    if rx == 0.0 or ry == 0.0 or start == end:
        return [end]

    phi = math.radians(rotation % 360.0)
    cos_phi, sin_phi = math.cos(phi), math.sin(phi)
    half_dx = (start[0] - end[0]) / 2.0
    half_dy = (start[1] - end[1]) / 2.0
    x_prime = cos_phi * half_dx + sin_phi * half_dy
    y_prime = -sin_phi * half_dx + cos_phi * half_dy

    radius_scale = x_prime * x_prime / (rx * rx) + y_prime * y_prime / (ry * ry)
    if radius_scale > 1.0:
        scale = math.sqrt(radius_scale)
        rx *= scale
        ry *= scale

    numerator = max(0.0, rx * rx * ry * ry - rx * rx * y_prime * y_prime - ry * ry * x_prime * x_prime)
    denominator = rx * rx * y_prime * y_prime + ry * ry * x_prime * x_prime
    factor = 0.0 if denominator == 0.0 else math.sqrt(numerator / denominator)
    if large_arc == sweep:
        factor = -factor
    cx_prime = factor * rx * y_prime / ry
    cy_prime = factor * -ry * x_prime / rx
    center_x = cos_phi * cx_prime - sin_phi * cy_prime + (start[0] + end[0]) / 2.0
    center_y = sin_phi * cx_prime + cos_phi * cy_prime + (start[1] + end[1]) / 2.0

    def vector_angle(ux, uy, vx, vy):
        return math.atan2(ux * vy - uy * vx, ux * vx + uy * vy)

    ux = (x_prime - cx_prime) / rx
    uy = (y_prime - cy_prime) / ry
    vx = (-x_prime - cx_prime) / rx
    vy = (-y_prime - cy_prime) / ry
    theta_start = math.atan2(uy, ux)
    delta = vector_angle(ux, uy, vx, vy)
    if not sweep and delta > 0.0:
        delta -= 2.0 * math.pi
    elif sweep and delta < 0.0:
        delta += 2.0 * math.pi

    sample_count = max(4, math.ceil(abs(delta) / (2.0 * math.pi) * steps))
    points = []
    for index in range(1, sample_count + 1):
        theta = theta_start + delta * index / sample_count
        cos_theta, sin_theta = math.cos(theta), math.sin(theta)
        points.append((
            center_x + cos_phi * rx * cos_theta - sin_phi * ry * sin_theta,
            center_y + sin_phi * rx * cos_theta + cos_phi * ry * sin_theta,
        ))
    points[-1] = end
    return points


def path_subpaths(d: str, steps=64):
    tokens = re.findall(r"[AaCcHhLlMmVvZz]|" + NUM, d)
    subpaths = []
    current = (0.0, 0.0)
    start = (0.0, 0.0)
    loop = []
    index = 0
    command = None

    def number():
        nonlocal index
        value = float(tokens[index])
        index += 1
        return value

    while index < len(tokens):
        if tokens[index].isalpha():
            command = tokens[index]
            index += 1
        if command is None:
            raise BakeError("path data is missing a command")

        if command in ("M", "m"):
            x, y = number(), number()
            if command == "m":
                x, y = current[0] + x, current[1] + y
            if loop:
                subpaths.append((loop, False))
            current = start = (x, y)
            loop = [current]
            command = "l" if command == "m" else "L"
        elif command in ("L", "l"):
            x, y = number(), number()
            if command == "l":
                x, y = current[0] + x, current[1] + y
            current = (x, y)
            loop.append(current)
        elif command in ("H", "h"):
            x = number()
            if command == "h":
                x += current[0]
            current = (x, current[1])
            loop.append(current)
        elif command in ("V", "v"):
            y = number()
            if command == "v":
                y += current[1]
            current = (current[0], y)
            loop.append(current)
        elif command in ("C", "c"):
            x1, y1, x2, y2, x3, y3 = (number() for _ in range(6))
            if command == "c":
                x1, y1 = current[0] + x1, current[1] + y1
                x2, y2 = current[0] + x2, current[1] + y2
                x3, y3 = current[0] + x3, current[1] + y3
            for step in range(1, steps + 1):
                t = step / steps
                u = 1.0 - t
                loop.append((
                    u ** 3 * current[0] + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t ** 3 * x3,
                    u ** 3 * current[1] + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t ** 3 * y3,
                ))
            current = (x3, y3)
        elif command in ("A", "a"):
            rx, ry, rotation = number(), number(), number()
            large_arc, sweep = int(number()), int(number())
            x, y = number(), number()
            if command == "a":
                x, y = current[0] + x, current[1] + y
            end = (x, y)
            loop.extend(append_arc_points(current, rx, ry, rotation, large_arc, sweep, end, steps))
            current = end
        elif command in ("Z", "z"):
            if loop:
                subpaths.append((loop, True))
                loop = []
            current = start
            command = None
        else:
            raise BakeError(f"unsupported path command {command!r}")

    if loop:
        subpaths.append((loop, False))
    return subpaths


def path_loops(d: str, steps=64):
    return [points for points, _closed in path_subpaths(d, steps)]


def element_loops(tag, attrs):
    if tag == "rect":
        return [rect_polygon(
            float(attrs.get("x", 0)), float(attrs.get("y", 0)),
            float(attrs["width"]), float(attrs["height"]), float(attrs.get("rx", 0)))]
    if tag == "circle":
        r = float(attrs["r"])
        return [ellipse_loop(float(attrs["cx"]), float(attrs["cy"]), r, r)]
    if tag == "ellipse":
        rotate = 0.0
        match = re.match(
            r"rotate\(\s*(" + NUM + r")\s+" + NUM + r"\s+" + NUM + r"\s*\)",
            attrs.get("transform", ""))
        if match:
            rotate = float(match.group(1))
        return [ellipse_loop(
            float(attrs["cx"]), float(attrs["cy"]),
            float(attrs["rx"]), float(attrs["ry"]), rotate)]
    if tag == "polygon":
        values = [float(v) for v in re.findall(NUM, attrs["points"])]
        return [list(zip(values[0::2], values[1::2]))]
    if tag == "path":
        return path_loops(attrs["d"])
    raise BakeError(f"unsupported element {tag!r}")


def fill_loops(canvas, loops, color):
    red, green, blue, source_alpha = color
    height = len(canvas[0])
    width = len(canvas)
    edges = []
    min_y = height
    max_y = 0
    for loop in loops:
        points = [(x * SS, y * SS) for x, y in loop]
        for i, (xa, ya) in enumerate(points):
            xb, yb = points[(i + 1) % len(points)]
            if ya != yb:
                if ya > yb:
                    xa, ya, xb, yb = xb, yb, xa, ya
                edges.append((xa, ya, xb, yb))
                min_y = min(min_y, int(ya))
                max_y = max(max_y, int(math.ceil(yb)))
    for y in range(max(0, min_y), min(height, max_y)):
        yc = y + 0.5
        intersections = []
        for (xa, ya, xb, yb) in edges:
            if ya <= yc < yb:
                intersections.append(xa + (yc - ya) / (yb - ya) * (xb - xa))
        intersections.sort()
        for i in range(0, len(intersections) - 1, 2):
            x_start = max(0, int(math.ceil(intersections[i] - 0.5)))
            x_end = min(width, int(math.ceil(intersections[i + 1] - 0.5)))
            for x in range(x_start, x_end):
                if source_alpha == 255:
                    canvas[x][y] = (red, green, blue, 255)
                    continue
                if source_alpha == 0:
                    continue
                dest_red, dest_green, dest_blue, dest_alpha = canvas[x][y]
                out_alpha_scaled = source_alpha * 255 + dest_alpha * (255 - source_alpha)
                out_alpha = (out_alpha_scaled + 127) // 255
                if out_alpha == 0:
                    canvas[x][y] = (0, 0, 0, 0)
                    continue
                dest_scale = dest_alpha * (255 - source_alpha)
                canvas[x][y] = (
                    (red * source_alpha * 255 + dest_red * dest_scale + out_alpha_scaled // 2) // out_alpha_scaled,
                    (green * source_alpha * 255 + dest_green * dest_scale + out_alpha_scaled // 2) // out_alpha_scaled,
                    (blue * source_alpha * 255 + dest_blue * dest_scale + out_alpha_scaled // 2) // out_alpha_scaled,
                    out_alpha,
                )


def blend_pixel(canvas, x, y, color):
    red, green, blue, source_alpha = color
    if source_alpha == 255:
        canvas[x][y] = (red, green, blue, 255)
        return
    if source_alpha == 0:
        return
    dest_red, dest_green, dest_blue, dest_alpha = canvas[x][y]
    out_alpha_scaled = source_alpha * 255 + dest_alpha * (255 - source_alpha)
    out_alpha = (out_alpha_scaled + 127) // 255
    if out_alpha == 0:
        canvas[x][y] = (0, 0, 0, 0)
        return
    dest_scale = dest_alpha * (255 - source_alpha)
    canvas[x][y] = (
        (red * source_alpha * 255 + dest_red * dest_scale + out_alpha_scaled // 2) // out_alpha_scaled,
        (green * source_alpha * 255 + dest_green * dest_scale + out_alpha_scaled // 2) // out_alpha_scaled,
        (blue * source_alpha * 255 + dest_blue * dest_scale + out_alpha_scaled // 2) // out_alpha_scaled,
        out_alpha,
    )


def stroke_subpaths(canvas, subpaths, color, width, linecap, linejoin):
    if width <= 0.0:
        raise BakeError("stroke-width must be positive")
    if linecap not in {"round", "butt"} or linejoin != "round":
        raise BakeError("the built-in rasterizer supports round joins and round/butt caps")

    radius = width * SS / 2.0
    canvas_width = len(canvas)
    canvas_height = len(canvas[0])

    def draw_disc(cx, cy):
        x0 = max(0, int(math.floor(cx - radius)))
        x1 = min(canvas_width - 1, int(math.ceil(cx + radius)))
        y0 = max(0, int(math.floor(cy - radius)))
        y1 = min(canvas_height - 1, int(math.ceil(cy + radius)))
        radius_squared = radius * radius
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                dx = x + 0.5 - cx
                dy = y + 0.5 - cy
                if dx * dx + dy * dy <= radius_squared:
                    blend_pixel(canvas, x, y, color)

    for points, closed in subpaths:
        scaled = [(x * SS, y * SS) for x, y in points]
        if len(scaled) < 2:
            if scaled and linecap == "round":
                draw_disc(*scaled[0])
            continue

        segments = list(zip(scaled, scaled[1:]))
        if closed:
            segments.append((scaled[-1], scaled[0]))

        for (ax, ay), (bx, by) in segments:
            dx = bx - ax
            dy = by - ay
            length_squared = dx * dx + dy * dy
            if length_squared == 0.0:
                continue
            x0 = max(0, int(math.floor(min(ax, bx) - radius)))
            x1 = min(canvas_width - 1, int(math.ceil(max(ax, bx) + radius)))
            y0 = max(0, int(math.floor(min(ay, by) - radius)))
            y1 = min(canvas_height - 1, int(math.ceil(max(ay, by) + radius)))
            for y in range(y0, y1 + 1):
                py = y + 0.5
                for x in range(x0, x1 + 1):
                    px = x + 0.5
                    projection = ((px - ax) * dx + (py - ay) * dy) / length_squared
                    if linecap == "butt" and not closed and (projection < 0.0 or projection > 1.0):
                        continue
                    projection = min(1.0, max(0.0, projection))
                    distance_x = px - (ax + projection * dx)
                    distance_y = py - (ay + projection * dy)
                    if distance_x * distance_x + distance_y * distance_y <= radius * radius:
                        blend_pixel(canvas, x, y, color)

        # Round joins are circles at vertices. End caps are handled by the segment
        # capsules above, so only interior vertices need an additional disc.
        join_points = scaled if closed else scaled[1:-1]
        for point in join_points:
            draw_disc(*point)


def rasterize(svg: str, width: int, height: int):
    svg = re.sub(r"<!--.*?-->", "", svg, flags=re.S)
    if "<text" in svg or "<linearGradient" in svg:
        raise BakeError("SVG uses text/gradient; the built-in rasterizer only supports flat shapes")
    if "stroke-dasharray=" in svg or "stroke-dashoffset=" in svg:
        raise BakeError("the built-in rasterizer does not support dashed strokes")

    svg_element = re.search(r"<svg\b([^>]*)>", svg)
    root_attrs = dict(ATTR_RE.findall(svg_element.group(1))) if svg_element else {}

    view_box = re.search(r'viewBox="([^"]+)"', svg)
    if view_box:
        values = [float(v) for v in re.findall(NUM, view_box.group(1))]
        if len(values) != 4:
            raise BakeError("invalid viewBox")
        scale_x = width / values[2]
        scale_y = height / values[3]
    else:
        scale_x = scale_y = 1.0

    canvas = [[(0, 0, 0, 0) for _ in range(height * SS)] for _ in range(width * SS)]
    for tag, attr_text in ELEM_RE.findall(svg):
        attrs = dict(ATTR_RE.findall(attr_text))
        fill = attrs.get("fill", root_attrs.get("fill"))
        if fill is not None and fill != "none":
            try:
                fill_opacity = float(attrs.get("fill-opacity", root_attrs.get("fill-opacity", "1")))
            except ValueError as error:
                raise BakeError("invalid fill-opacity") from error
            if not math.isfinite(fill_opacity) or fill_opacity < 0.0 or fill_opacity > 1.0:
                raise BakeError("fill-opacity must be between 0 and 1")
            alpha = round(fill_opacity * 255)
            loops = [
                [(x * scale_x, y * scale_y) for x, y in loop]
                for loop in element_loops(tag, attrs)
            ]
            fill_loops(canvas, loops, (*parse_color(fill), alpha))

        stroke = attrs.get("stroke", root_attrs.get("stroke"))
        if stroke is not None and stroke != "none":
            stroke_width = float(attrs.get("stroke-width", root_attrs.get("stroke-width", "1")))
            stroke_width *= (scale_x + scale_y) / 2.0
            try:
                stroke_opacity = float(attrs.get("stroke-opacity", root_attrs.get("stroke-opacity", "1")))
            except ValueError as error:
                raise BakeError("invalid stroke-opacity") from error
            if not math.isfinite(stroke_opacity) or stroke_opacity < 0.0 or stroke_opacity > 1.0:
                raise BakeError("stroke-opacity must be between 0 and 1")
            linecap = attrs.get("stroke-linecap", root_attrs.get("stroke-linecap", "butt"))
            linejoin = attrs.get("stroke-linejoin", root_attrs.get("stroke-linejoin", "miter"))
            subpaths = [
                ([(x * scale_x, y * scale_y) for x, y in points], closed)
                for points, closed in (path_subpaths(attrs["d"]) if tag == "path"
                                       else [(loop, True) for loop in element_loops(tag, attrs)])
            ]
            stroke_subpaths(canvas, subpaths,
                (*parse_color(stroke), round(stroke_opacity * 255)),
                stroke_width, linecap, linejoin)

    pixels = bytearray()
    for y in range(height):
        for x in range(width):
            red = green = blue = alpha = 0
            for dy in range(SS):
                sy = y * SS + dy
                for dx in range(SS):
                    sx = x * SS + dx
                    r, g, b, a = canvas[sx][sy]
                    if a:
                        red += r * a
                        green += g * a
                        blue += b * a
                        alpha += a
            count = SS * SS
            if alpha == 0:
                pixels += b"\x00\x00\x00\x00"
            else:
                pixels.append(red // alpha)
                pixels.append(green // alpha)
                pixels.append(blue // alpha)
                pixels.append(alpha // count)
    return bytes(pixels)


def encode_png(rgba: bytes, width: int, height: int) -> bytes:
    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data +
                struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF))

    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    scanlines = bytearray()
    stride = width * 4
    for y in range(height):
        scanlines.append(0)  # PNG filter: none
        scanlines += rgba[y * stride:(y + 1) * stride]
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(bytes(scanlines), 9)) + chunk(b"IEND", b""))


def decode_png(data: bytes) -> tuple[int, int, bytes]:
    signature = b"\x89PNG\r\n\x1a\n"
    if not data.startswith(signature):
        raise BakeError("generated icon is not a PNG")

    width = height = 0
    compressed = bytearray()
    offset = len(signature)
    while offset + 12 <= len(data):
        length = struct.unpack_from(">I", data, offset)[0]
        kind = data[offset + 4:offset + 8]
        payload_start = offset + 8
        payload_end = payload_start + length
        if payload_end + 4 > len(data):
            raise BakeError("truncated PNG chunk")
        payload = data[payload_start:payload_end]
        if kind == b"IHDR":
            width, height, bit_depth, color_type, compression, filtering, interlace = struct.unpack(">IIBBBBB", payload)
            if (bit_depth, color_type, compression, filtering, interlace) != (8, 6, 0, 0, 0):
                raise BakeError("unsupported generated PNG format")
        elif kind == b"IDAT":
            compressed.extend(payload)
        elif kind == b"IEND":
            break
        offset = payload_end + 4

    if width <= 0 or height <= 0:
        raise BakeError("PNG is missing a valid header")
    scanlines = zlib.decompress(bytes(compressed))
    stride = width * 4
    if len(scanlines) != height * (stride + 1):
        raise BakeError("PNG has an invalid scanline length")

    rgba = bytearray()
    for y in range(height):
        row_start = y * (stride + 1)
        if scanlines[row_start] != 0:
            raise BakeError("unsupported generated PNG filter")
        rgba.extend(scanlines[row_start + 1:row_start + 1 + stride])
    return width, height, bytes(rgba)


def write_bytes_if_changed(path: Path, data: bytes) -> bool:
    if path.is_file() and path.read_bytes() == data:
        return False
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return True


def write_text_if_changed(path: Path, text: str) -> bool:
    return write_bytes_if_changed(path, text.encode("utf-8"))


def blit_frame(page, page_size, x, y, size, rgba):
    """Copies one RGBA frame into the page and bleeds its edges by 1 px."""
    for row in range(size):
        src = rgba[row * size * 4:(row + 1) * size * 4]
        dst = ((y + row) * page_size + x) * 4
        page[dst:dst + size * 4] = src
    for row in range(size):
        src = rgba[(row * size) * 4:(row * size + 1) * 4]
        if x > 0:
            dst = ((y + row) * page_size + x - 1) * 4
            page[dst:dst + 4] = src
        src = rgba[(row * size + size - 1) * 4:(row * size + size) * 4]
        if x + size < page_size:
            dst = ((y + row) * page_size + x + size) * 4
            page[dst:dst + 4] = src
    for col in range(size):
        src = rgba[col * 4:col * 4 + 4]
        if y > 0:
            dst = ((y - 1) * page_size + x + col) * 4
            page[dst:dst + 4] = src
        src = rgba[((size - 1) * size + col) * 4:((size - 1) * size + col) * 4 + 4]
        if y + size < page_size:
            dst = ((y + size) * page_size + x + col) * 4
            page[dst:dst + 4] = src


def build_atlas(manifest, output_root: Path):
    config = manifest.get("atlas", {})
    if not config.get("enabled", False):
        return {"pages": [], "frames": [], "pageSize": 0}

    page_size = int(config.get("pageSize", 512))
    padding = int(config.get("padding", 1))

    items = []
    for icon in manifest["icons"]:
        if icon.get("module", "editor") != "editor":
            continue
        if icon["kind"] not in {"monochrome", "color"}:
            continue
        # Scene billboards are sampled by the renderer as standalone textures.
        if "scene" in icon.get("targets", ["ui"]):
            continue
        for size in icon["sizes"]:
            size = int(size)
            png_path = output_root / f"{icon_file_stem(icon['id'])}@{size}.png"
            width, height, rgba = decode_png(png_path.read_bytes())
            if width != size or height != size:
                raise BakeError(f"invalid generated icon dimensions in {png_path}")
            items.append((size, icon["id"], rgba))

    items.sort(key=lambda item: (-item[0], item[1]))

    pages = []
    frames = []
    page = bytearray(page_size * page_size * 4)
    x = y = row_height = 0
    page_index = 0
    for size, icon_id, rgba in items:
        if x + size + padding > page_size:
            x = 0
            y += row_height + padding
            row_height = 0
        if y + size + padding > page_size:
            pages.append(bytes(page))
            page = bytearray(page_size * page_size * 4)
            page_index += 1
            x = y = row_height = 0

        blit_frame(page, page_size, x, y, size, rgba)
        frames.append({
            "id": icon_id,
            "size": size,
            "page": page_index,
            "pageSize": page_size,
            "u0": x / page_size,
            "v0": y / page_size,
            "u1": (x + size) / page_size,
            "v1": (y + size) / page_size,
        })
        x += size + padding
        row_height = max(row_height, size)

    if items:
        pages.append(bytes(page))

    page_names = []
    for index, data in enumerate(pages):
        name = f"editor-icons-atlas-{index}.png"
        write_bytes_if_changed(output_root / name, encode_png(data, page_size, page_size))
        page_names.append(name)

    return {"pages": page_names, "frames": frames, "pageSize": page_size}


def icon_file_stem(icon_id: str) -> str:
    if icon_id.startswith("editor.icon."):
        return icon_id[len("editor.icon."):].replace(".", "-")
    if icon_id.startswith("launcher.icon."):
        return "launcher-" + icon_id[len("launcher.icon."):].replace(".", "-")
    raise BakeError(f"unsupported icon id {icon_id!r}")


def atlas_page_count(manifest) -> int:
    config = manifest.get("atlas", {})
    if not config.get("enabled", False):
        return 0

    page_size = int(config.get("pageSize", 512))
    padding = int(config.get("padding", 1))
    items = []
    for icon in manifest["icons"]:
        if icon.get("module", "editor") != "editor":
            continue
        if icon["kind"] not in {"monochrome", "color"}:
            continue
        if "scene" in icon.get("targets", ["ui"]):
            continue
        for size in icon["sizes"]:
            items.append((int(size), icon["id"]))

    items.sort(key=lambda item: (-item[0], item[1]))
    if not items:
        return 0

    page_index = 0
    x = y = row_height = 0
    for size, _icon_id in items:
        if x + size + padding > page_size:
            x = 0
            y += row_height + padding
            row_height = 0
        if y + size + padding > page_size:
            page_index += 1
            x = y = row_height = 0
        x += size + padding
        row_height = max(row_height, size)
    return page_index + 1


def cpp_identifier(icon_id: str) -> str:
    parts = re.split(r"[.\-]", icon_id[len("editor.icon."):])
    return "".join(part[:1].upper() + part[1:] for part in parts if part)


def cpp_string(value: str) -> str:
    return json.dumps(value)


def load_manifest():
    with MANIFEST.open("r", encoding="utf-8") as handle:
        manifest = json.load(handle)
    if manifest.get("schemaVersion") != 2:
        raise BakeError("manifest schemaVersion must be 2")

    ids = set()
    names = set()
    for icon in manifest["icons"]:
        icon_id = icon["id"]
        module = icon.get("module", "editor")
        prefix = {"editor": "editor.icon.", "launcher": "launcher.icon."}.get(module)
        if prefix is None or not icon_id.startswith(prefix):
            raise BakeError(f"invalid id {icon_id!r} for module {module!r}")
        if icon_id in ids:
            raise BakeError(f"duplicate icon id {icon_id}")
        ids.add(icon_id)
        names.add(icon_id)
        for alias in icon.get("aliases", []):
            if alias in names:
                raise BakeError(f"alias {alias!r} clashes")
            names.add(alias)
        if "license" not in icon:
            raise BakeError(f"missing license for {icon_id}")
        if icon.get("kind") not in {"monochrome", "color", "glyph", "generated", "raster"}:
            raise BakeError(f"invalid kind for {icon_id}")
        if icon["kind"] in {"monochrome", "color", "raster"}:
            if not icon.get("source"):
                raise BakeError(f"missing source for {icon_id}")
            if not icon.get("sizes"):
                raise BakeError(f"missing sizes for {icon_id}")
    return manifest


def build_pngs(manifest, output_root: Path, cache_path: Path | None = None):
    previous = {}
    if cache_path is not None and cache_path.is_file():
        try:
            cache_document = json.loads(cache_path.read_text(encoding="utf-8"))
            if cache_document.get("version") == 1 and isinstance(cache_document.get("icons"), dict):
                previous = cache_document["icons"]
        except (OSError, ValueError, AttributeError):
            pass

    updated = {}
    for icon in manifest["icons"]:
        if icon["kind"] not in {"monochrome", "color"}:
            continue
        source = (SOURCE_ROOT / icon["source"]).resolve()
        if not source.is_file():
            raise BakeError(f"missing SVG source {source}")
        source_bytes = source.read_bytes()
        svg = source_bytes.decode("utf-8")
        signature_data = json.dumps(icon, ensure_ascii=False, sort_keys=True, separators=(",", ":")).encode("utf-8")
        signature = hashlib.sha256(signature_data + b"\0" + source_bytes).hexdigest()
        output_names = [f"{icon_file_stem(icon['id'])}@{size}.png" for size in icon["sizes"]]

        cached = previous.get(icon["id"], {})
        cached_outputs = cached.get("outputs", {}) if isinstance(cached, dict) else {}
        outputs_match = (
            isinstance(cached, dict)
            and isinstance(cached_outputs, dict)
            and cached.get("signature") == signature
            and all(
                (output_root / name).is_file()
                and hashlib.sha256((output_root / name).read_bytes()).hexdigest() == cached_outputs.get(name)
                for name in output_names
            )
        )
        if outputs_match:
            updated[icon["id"]] = cached
            continue

        output_hashes = {}
        for size in icon["sizes"]:
            size = int(size)
            rgba = rasterize(svg, size, size)
            name = f"{icon_file_stem(icon['id'])}@{size}.png"
            encoded = encode_png(rgba, size, size)
            write_bytes_if_changed(output_root / name, encoded)
            output_hashes[name] = hashlib.sha256(encoded).hexdigest()
        updated[icon["id"]] = {"signature": signature, "outputs": output_hashes}

    if cache_path is not None:
        cache_path.parent.mkdir(parents=True, exist_ok=True)
        cache_text = json.dumps({"version": 1, "icons": updated}, ensure_ascii=False, indent=2, sort_keys=True) + "\n"
        write_text_if_changed(cache_path, cache_text)


def build_generated(manifest, output_root: Path, atlas):
    output_root.mkdir(parents=True, exist_ok=True)
    editor_icons = [icon for icon in manifest["icons"] if icon.get("module", "editor") == "editor"]

    lines = [
        "// Generated by Tools/Icons/iconbaker.py. Do not edit.",
        "#pragma once",
        "",
        '#include "Icons/EditorIconCatalog.h"',
        "",
        "namespace NLS::Editor",
        "{",
    ]
    for icon in editor_icons:
        lines.append(f'    inline constexpr IconId {cpp_identifier(icon["id"])} {{ {cpp_string(icon["id"])} }};')
    lines += ["}", ""]
    write_text_if_changed(output_root / "IconIds.generated.h", "\n".join(lines))

    catalog = [
        "// Generated by Tools/Icons/iconbaker.py. Do not edit.",
        '#include "Icons/Generated/IconCatalogGenerated.h"',
        "",
        '#include "Icons/EditorIconCatalog.h"',
        "",
        "namespace NLS::Editor",
        "{",
        "const std::vector<IconDefinition>& GeneratedIconDefinitions()",
        "{",
        "    static const std::vector<IconDefinition> definitions {",
    ]
    kind_map = {
        "monochrome": "IconKind::Monochrome",
        "color": "IconKind::Color",
        "glyph": "IconKind::Glyph",
        "generated": "IconKind::Generated",
        "raster": "IconKind::Raster",
    }
    for icon in editor_icons:
        aliases = ", ".join(cpp_string(alias) for alias in icon.get("aliases", []))
        tags = ", ".join(cpp_string(tag) for tag in icon.get("tags", []))
        tiers = ", ".join(str(size) for size in icon.get("sizes", []))
        glyph = icon.get("codepoint", "0")
        catalog += [
            "        [] {",
            "            IconDefinition definition;",
            f"            definition.id = {cpp_string(icon['id'])};",
            f"            definition.kind = {kind_map[icon['kind']]};",
            f"            definition.defaultToken = IconToken::{icon.get('defaultToken', 'Small')};",
            f"            definition.themeable = {'true' if icon.get('themeable', False) else 'false'};",
            f"            definition.module = {cpp_string(icon.get('module', 'editor'))};",
            f"            definition.glyph = {glyph};",
            f"            definition.aliases = {{ {aliases} }};",
            f"            definition.tags = {{ {tags} }};",
            f"            definition.tiers = {{ {tiers} }};",
            f"            definition.deprecatedBy = {cpp_string(icon.get('deprecatedBy', ''))};",
            "            return definition;",
            "        }(),",
        ]
    catalog += [
        "    };",
        "    return definitions;",
        "}",
        "}",
        "",
    ]
    write_text_if_changed(output_root / "IconCatalog.generated.cpp", "\n".join(catalog))

    resources = [
        "// Generated by Tools/Icons/iconbaker.py. Do not edit.",
        '#include "Icons/Generated/IconCatalogGenerated.h"',
        "",
        '#include "Core/EditorResourceCatalog.h"',
        "",
        "namespace NLS::Editor",
        "{",
        "std::vector<EditorResourceRecord> GeneratedIconRecords()",
        "{",
        "    return {",
    ]
    for icon in editor_icons:
        if icon["kind"] in {"glyph", "generated"}:
            continue
        stem = icon_file_stem(icon["id"])
        size = max(int(s) for s in icon["sizes"])
        resource_type = "SceneTexture" if "scene" in icon.get("targets", ["ui"]) else "Icon"
        resources += [
            "        {",
            f"            {cpp_string(icon['id'])},",
            f"            EditorResourceType::{resource_type},",
            "            EditorResourceScope::Editor,",
            f"            {cpp_string(f'Editor/Icons/{stem}@{size}.png')},",
            f"            {cpp_string(f'editor/icons/{stem}@{size}.png')},",
            "        },",
        ]
    for index, _ in enumerate(atlas.get("pages", [])):
        resources += [
            "        {",
            f"            {cpp_string(f'editor.icon.atlas.page{index}')},",
            "            EditorResourceType::Texture,",
            "            EditorResourceScope::Editor,",
            f"            {cpp_string(f'Editor/Icons/editor-icons-atlas-{index}.png')},",
            f"            {cpp_string(f'editor/icons/editor-icons-atlas-{index}.png')},",
            "        },",
        ]
    resources += ["    };", "}", "}", ""]
    write_text_if_changed(output_root / "IconResources.generated.cpp", "\n".join(resources))

    atlas_header = [
        "// Generated by Tools/Icons/iconbaker.py. Do not edit.",
        "#pragma once",
        "",
        '#include "Icons/IconService.h"',
        "",
        "namespace NLS::Editor",
        "{",
        "const std::vector<IconAtlasEntry>& GeneratedIconAtlasEntries();",
        "}",
        "",
    ]
    write_text_if_changed(output_root / "IconAtlas.generated.h", "\n".join(atlas_header))

    atlas_cpp = [
        "// Generated by Tools/Icons/iconbaker.py. Do not edit.",
        '#include "Icons/Generated/IconAtlas.generated.h"',
        "",
        "namespace NLS::Editor",
        "{",
        "const std::vector<IconAtlasEntry>& GeneratedIconAtlasEntries()",
        "{",
        "    static const std::vector<IconAtlasEntry> entries {",
    ]
    for frame in atlas.get("frames", []):
        page_id = f"editor.icon.atlas.page{frame['page']}"
        atlas_cpp += [
            "        {",
            f"            {cpp_string(frame['id'])}, {frame['size']},",
            f"            {{ {cpp_string(page_id)}, {frame['pageSize']}, "
            f"{frame['u0']:.8f}f, {frame['v0']:.8f}f, {frame['u1']:.8f}f, {frame['v1']:.8f}f }},",
            "        },",
        ]
    atlas_cpp += ["    };", "    return entries;", "}", "}", ""]
    write_text_if_changed(output_root / "IconAtlas.generated.cpp", "\n".join(atlas_cpp))


def launcher_cpp_identifier(icon_id: str) -> str:
    suffix = icon_id[len("launcher.icon."):]
    return "kLauncherIcon" + "".join(part[:1].upper() + part[1:] for part in re.split(r"[.\-]", suffix))


def build_launcher_generated(manifest, output_root: Path):
    output_root.mkdir(parents=True, exist_ok=True)
    lines = [
        "// Generated by Tools/Icons/iconbaker.py. Do not edit.",
        "#pragma once",
        "",
        "#include <string_view>",
        "",
        "namespace NLS",
        "{",
    ]
    for icon in manifest["icons"]:
        if icon.get("module", "editor") != "launcher":
            continue
        size = max(int(value) for value in icon["sizes"])
        file_name = f"{icon_file_stem(icon['id'])}@{size}.png"
        lines.append(f"// {icon['id']}")
        lines.append(f"inline constexpr std::string_view {launcher_cpp_identifier(icon['id'])} = {cpp_string(file_name)};")
    lines.extend(["}", ""])
    write_text_if_changed(output_root / "LauncherIconIds.generated.h", "\n".join(lines))


def write_handwritten_header(output_root: Path):
    output_root.mkdir(parents=True, exist_ok=True)
    header = output_root / "IconCatalogGenerated.h"
    write_text_if_changed(header,
        "// Hand-written declarations for IconBaker-generated tables.\n"
        "#pragma once\n\n"
        "#include <vector>\n\n"
        '#include "Core/EditorResourceCatalog.h"\n'
        '#include "Icons/EditorIconCatalog.h"\n\n'
        "namespace NLS::Editor\n"
        "{\n"
        "    const std::vector<IconDefinition>& GeneratedIconDefinitions();\n"
        "    std::vector<EditorResourceRecord> GeneratedIconRecords();\n"
        "}\n")


def run(output_root: Path, generated_root: Path, launcher_generated_root: Path,
        cache_path: Path | None = None):
    manifest = load_manifest()
    build_pngs(manifest, output_root, cache_path)
    atlas = build_atlas(manifest, output_root)
    write_handwritten_header(generated_root)
    build_generated(manifest, generated_root, atlas)
    build_launcher_generated(manifest, launcher_generated_root)
    return manifest, atlas


def files_equal(left: Path, right: Path) -> bool:
    if not left.is_file() or not right.is_file():
        return False
    return left.read_bytes() == right.read_bytes()


def check() -> int:
    with tempfile.TemporaryDirectory(prefix="nullus-iconbaker-") as temp:
        temp_root = Path(temp)
        assets = temp_root / "assets"
        generated = temp_root / "generated"
        launcher_generated = temp_root / "launcher-generated"
        run(assets, generated, launcher_generated)

        differences = []
        for source_dir, target_dir in (
            (assets, ASSET_OUT),
            (generated, GENERATED_OUT),
        ):
            if not source_dir.is_dir():
                continue
            for path in source_dir.iterdir():
                target = target_dir / path.name
                if not files_equal(path, target):
                    differences.append(str(target.relative_to(ROOT)))
        if differences:
            print("iconbaker: generated files are stale:", file=sys.stderr)
            for difference in differences:
                print(f"  {difference}", file=sys.stderr)
            print("Run: python Tools/Icons/iconbaker.py", file=sys.stderr)
            return 1
        print("iconbaker: generated assets and code are up to date")
        return 0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--check", action="store_true")
    parser.add_argument("--atlas-page-count", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()
    try:
        if args.check:
            return check()
        if args.atlas_page_count:
            print(atlas_page_count(load_manifest()))
            return 0

        manifest, atlas = run(ASSET_OUT, GENERATED_OUT, LAUNCHER_GENERATED_OUT, ICON_CACHE)
        expected_pngs = set(atlas.get("pages", []))
        for icon in manifest["icons"]:
            if icon["kind"] not in {"monochrome", "color"}:
                continue
            stem = icon_file_stem(icon["id"])
            expected_pngs.update(f"{stem}@{size}.png" for size in icon["sizes"])
        for path in ASSET_OUT.glob("*.png"):
            if path.name not in expected_pngs:
                path.unlink()
        print(f"iconbaker: synchronized {len(list(ASSET_OUT.glob('*.png')))} PNGs and generated C++")
        return 0
    except BakeError as error:
        print(f"iconbaker: error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
