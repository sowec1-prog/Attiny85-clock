#!/usr/bin/env python3
"""Downsample the existing worker poses to 20x20 U8g2 XBM frames."""

from __future__ import annotations

import argparse
import importlib.util
import sys
from pathlib import Path

sys.dont_write_bytecode = True


WIDTH = 20
HEIGHT = 20
ROW_BYTES = (WIDTH + 7) // 8


def load_source(path: Path):
    spec = importlib.util.spec_from_file_location("worker_source", path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Cannot load worker generator: {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def scale_frame(source: list[list[int]]) -> list[list[int]]:
    return [
        [source[(y * 32) // HEIGHT][(x * 32) // WIDTH] for x in range(WIDTH)]
        for y in range(HEIGHT)
    ]


def mirror(frame: list[list[int]]) -> list[list[int]]:
    return [list(reversed(row)) for row in frame]


def pack_xbm(frame: list[list[int]]) -> list[int]:
    packed: list[int] = []
    for row in frame:
        for byte_index in range(ROW_BYTES):
            value = 0
            for bit in range(8):
                x = byte_index * 8 + bit
                if x < WIDTH and row[x]:
                    value |= 1 << bit
            packed.append(value)
    return packed


def make_header(source_module) -> str:
    poses = [scale_frame(source_module.draw_worker(i)) for i in range(8)]
    frames = poses[:4] + [mirror(frame) for frame in poses[:4]] + poses[4:]
    packed = [pack_xbm(frame) for frame in frames]
    lines = [
        "// Generated from the Litvinov worker poses; XBM, 20x20, LSB-first.",
        "#pragma once",
        "#include <Arduino.h>",
        "#include <avr/pgmspace.h>",
        f"#define WORKER_WIDTH {WIDTH}",
        f"#define WORKER_HEIGHT {HEIGHT}",
        f"#define WORKER_ROW_BYTES {ROW_BYTES}",
        f"#define WORKER_FRAME_BYTES {ROW_BYTES * HEIGHT}",
        "#define WORKER_WALK_RIGHT_BASE 0",
        "#define WORKER_WALK_LEFT_BASE 4",
        "#define WORKER_WORK_BASE 8",
        "#define WORKER_FRAME_COUNT 12",
        "#define WORKER_FRAME_MS 140",
        "static const uint8_t workerFrames[WORKER_FRAME_COUNT][WORKER_FRAME_BYTES] PROGMEM = {",
    ]
    for frame in packed:
        values = ", ".join(f"0x{value:02X}" for value in frame)
        lines.append(f"  {{{values}}},")
    lines.append("};")
    lines.append("")
    return "\n".join(lines)


def main() -> None:
    parser = argparse.ArgumentParser()
    default_source = (
        Path(__file__).resolve().parents[2]
        / "AIasysten"
        / "litvinov-oled"
        / "tools"
        / "generate_worker_frames.py"
    )
    parser.add_argument("--source", type=Path, default=default_source)
    parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parents[1] / "worker_frames_20.h")
    args = parser.parse_args()
    module = load_source(args.source)
    content = make_header(module)
    args.output.write_text(content, encoding="utf-8")
    print(f"wrote {args.output}; frames=12, bytes_per_frame={ROW_BYTES * HEIGHT}, total_bitmap_bytes={12 * ROW_BYTES * HEIGHT}")


if __name__ == "__main__":
    main()
