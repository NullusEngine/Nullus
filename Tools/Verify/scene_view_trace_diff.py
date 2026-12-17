#!/usr/bin/env python3
"""Compare reference and Nullus Scene View traces and screenshots."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
from typing import Any


def _number(value: Any, default: float = 0.0) -> float:
    try:
        return float(value)
    except (TypeError, ValueError):
        return default


def _vec_error(left: Any, right: Any) -> float:
    if not isinstance(left, list) or not isinstance(right, list) or len(left) != len(right):
        return math.inf
    return math.sqrt(sum((_number(a) - _number(b)) ** 2 for a, b in zip(left, right)))


def compare_trace(reference: dict[str, Any], candidate: dict[str, Any], angle_limit: float, value_limit: float) -> list[str]:
    failures: list[str] = []
    ref_events = reference.get("events", [])
    got_events = candidate.get("events", [])
    if len(ref_events) != len(got_events):
        failures.append(f"event count {len(got_events)} != {len(ref_events)}")
    for index, (expected, actual) in enumerate(zip(ref_events, got_events)):
        for field in ("owner", "control", "phase", "action"):
            if expected.get(field) != actual.get(field):
                failures.append(f"event[{index}].{field}: {actual.get(field)!r} != {expected.get(field)!r}")
        for field in ("position", "rotation", "scale", "cameraPosition", "sceneSize"):
            if field in expected and field in actual:
                error = _vec_error(expected[field], actual[field]) if isinstance(expected[field], list) else abs(_number(expected[field]) - _number(actual[field]))
                if error > value_limit:
                    failures.append(f"event[{index}].{field} error {error:g} > {value_limit:g}")
        if "angle" in expected and "angle" in actual:
            error = abs(_number(expected["angle"]) - _number(actual["angle"]))
            error = min(error, abs(error - 360.0))
            if error > angle_limit:
                failures.append(f"event[{index}].angle error {error:g} > {angle_limit:g}")
    return failures


def compare_dpi(reference: dict[str, Any], candidate: dict[str, Any], point_limit: float) -> list[str]:
    failures: list[str] = []
    ref_frames = reference.get("frames", [])
    got_frames = candidate.get("frames", [])
    if len(ref_frames) != len(got_frames):
        failures.append(f"DPI frame count {len(got_frames)} != {len(ref_frames)}")
    for index, (expected, actual) in enumerate(zip(ref_frames, got_frames)):
        dpi = _number(expected.get("dpi"), 96.0)
        logical = expected.get("logicalRect")
        physical = actual.get("physicalRect")
        if not isinstance(logical, list) or not isinstance(physical, list) or len(logical) != 4 or len(physical) != 4:
            failures.append(f"DPI frame[{index}] requires logicalRect/physicalRect")
            continue
        scale = dpi / 96.0
        for component, (want, got) in enumerate(zip(logical, physical)):
            error = abs(_number(want) * scale - _number(got))
            if error > point_limit:
                failures.append(f"DPI frame[{index}] component[{component}] error {error:g} > {point_limit:g}")
    return failures


def compare_images(reference_path: Path, candidate_path: Path, pixel_limit: float) -> tuple[int, float]:
    try:
        from PIL import Image, ImageChops
    except ImportError as error:
        raise SystemExit("Pillow is required for screenshot comparison") from error
    reference = Image.open(reference_path).convert("RGBA")
    candidate = Image.open(candidate_path).convert("RGBA")
    if reference.size != candidate.size:
        return 1, math.inf
    diff = ImageChops.difference(reference, candidate)
    pixels = list(diff.getdata())
    changed = sum(1 for pixel in pixels if max(pixel) > pixel_limit)
    ratio = changed / max(1, len(pixels))
    return changed, ratio


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference-trace", type=Path)
    parser.add_argument("--candidate-trace", type=Path)
    parser.add_argument("--reference-image", type=Path)
    parser.add_argument("--candidate-image", type=Path)
    parser.add_argument("--reference-dpi", type=Path)
    parser.add_argument("--candidate-dpi", type=Path)
    parser.add_argument("--angle-limit", type=float, default=0.1)
    parser.add_argument("--value-limit", type=float, default=0.0001)
    parser.add_argument("--pixel-limit", type=float, default=8.0)
    parser.add_argument("--max-changed-ratio", type=float, default=0.001)
    parser.add_argument("--dpi-point-limit", type=float, default=1.0)
    args = parser.parse_args()
    failures: list[str] = []
    if bool(args.reference_trace) != bool(args.candidate_trace):
        parser.error("--reference-trace and --candidate-trace must be provided together")
    if bool(args.reference_image) != bool(args.candidate_image):
        parser.error("--reference-image and --candidate-image must be provided together")
    if bool(args.reference_dpi) != bool(args.candidate_dpi):
        parser.error("--reference-dpi and --candidate-dpi must be provided together")
    if args.reference_trace:
        failures.extend(compare_trace(json.loads(args.reference_trace.read_text(encoding="utf-8")),
            json.loads(args.candidate_trace.read_text(encoding="utf-8")), args.angle_limit, args.value_limit))
    if args.reference_dpi:
        failures.extend(compare_dpi(json.loads(args.reference_dpi.read_text(encoding="utf-8")),
            json.loads(args.candidate_dpi.read_text(encoding="utf-8")), args.dpi_point_limit))
    if args.reference_image:
        changed, ratio = compare_images(args.reference_image, args.candidate_image, args.pixel_limit)
        print(f"pixels changed={changed} ratio={ratio:.6g}")
        if ratio > args.max_changed_ratio:
            failures.append(f"changed pixel ratio {ratio:g} > {args.max_changed_ratio:g}")
    if failures:
        print("FAIL")
        print("\n".join(failures))
        return 1
    print("PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
