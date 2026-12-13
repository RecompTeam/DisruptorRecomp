#!/usr/bin/env python3
"""Replay a capsule the game recorded, without a window or sound, and say whether it stayed in step.

A capsule is a folder under `capsules/` beside the game: a save state, the input of every
frame after it, the settings and the build it was made with. Ctrl+F12 in the game starts a
recording and ends it.

Returns 0 when the game confirms the replay stayed in step, 3 when it diverges and
2 when the capsule could not be played or the game exits without a verdict. Other game errors pass through.
"""

from __future__ import annotations

import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib
from contextlib import nullcontext
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def build_directory() -> Path:
    return ROOT / os.environ.get("DISRUPTOR_BUILD_DIRECTORY", "build")


def find_game(build: Path) -> Path:
    for candidate in (
        build / "DisruptorRecompiled.exe",
        build / "Release" / "DisruptorRecompiled.exe",
        build / "DisruptorRecompiled",
    ):
        if candidate.is_file():
            return candidate
    raise SystemExit(f"No game executable in {build}. Build first, or pass --game.")


def bitmap_to_png(source: Path) -> Path:
    data = source.read_bytes()
    (start,) = struct.unpack_from("<I", data, 10)
    width, height = struct.unpack_from("<ii", data, 18)
    row = (width * 3 + 3) & ~3
    lines = bytearray()
    for y in range(height - 1, -1, -1):
        line = data[start + y * row : start + y * row + width * 3]
        lines.append(0)
        for at in range(0, len(line), 3):
            lines += bytes((line[at + 2], line[at + 1], line[at]))

    def chunk(tag: bytes, body: bytes) -> bytes:
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(bytes(lines)))
        + chunk(b"IEND", b"")
    )
    destination = source.with_suffix(".png")
    destination.write_bytes(png)
    source.unlink()
    return destination


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("capsule", type=Path, help="the capsule's folder")
    parser.add_argument("--exact", action="store_true", help="require every recorded RAM digest to match")
    parser.add_argument("--pictures", type=Path, help="write every replayed frame here as a PNG, with memory.txt")
    parser.add_argument("--game", type=Path, help="the game executable (default: the build directory's)")
    parser.add_argument("--pose", type=Path, help="write the camera's place and heading at every frame here as CSV")
    parser.add_argument(
        "--disc", type=Path, default=ROOT / "input" / "Disruptor (USA).cue", help="the US disc's cue sheet"
    )
    args = parser.parse_args()

    capsule = args.capsule.resolve()
    if not (capsule / "input.bin").is_file():
        parser.error(f"not a capsule: {capsule}")
    game = (args.game or find_game(build_directory())).resolve()
    theirs, ours = capsule / "settings.toml", game.parent / "settings.toml"
    if not args.exact and theirs.is_file() and (not ours.is_file() or theirs.read_bytes() != ours.read_bytes()):
        print(
            f"note: {ours} is not the capsule's settings.toml. Copy the capsule's there if the replay leaves the recording."
        )

    environment = dict(os.environ)
    environment["PSX_DISRUPTOR_CAPSULE_REPLAY"] = str(capsule)
    for name in (
        "PSX_LOAD_SLOT",
        "PSX_DISRUPTOR_CAPSULE_RECORD",
        "PSX_DISRUPTOR_CAPSULE_FRAMES",
        "PSX_DISRUPTOR_CAPSULE_POSE",
        "PSX_DISRUPTOR_CAPSULE_AS_SHOWN",
    ):
        environment.pop(name, None)
    if args.pose:
        environment["PSX_DISRUPTOR_CAPSULE_POSE"] = str(args.pose.resolve())
    if args.pictures:
        args.pictures.mkdir(parents=True, exist_ok=True)
    command = [str(game), "--no-launcher", "--game", "game.toml", "--disc", str(args.disc.resolve())]
    with (
        tempfile.TemporaryDirectory() if args.exact else nullcontext() as profile,
        tempfile.TemporaryDirectory(dir=args.pictures) if args.pictures else nullcontext() as temporary,
    ):
        if profile:
            if not theirs.is_file():
                parser.error("Exact playback needs the recorded settings.toml")
            directory = Path(profile).resolve()
            (directory / "settings.toml").write_bytes(theirs.read_bytes())
            saves = directory / "saves"
            saves.mkdir()
            command.extend(["--memcard-dir", str(saves)])
            environment.update(
                PSX_USER_DIR=str(directory),
                PSX_HIDDEN_WINDOW="1",
                PSX_LOW_LATENCY_INPUT="0",
                SDL_AUDIODRIVER="dummy",
                SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN="1",
                SDL_WINDOW_ACTIVATE_WHEN_SHOWN="0",
            )
        else:
            command.insert(1, "--headless")
        if temporary is not None:
            environment["PSX_DISRUPTOR_CAPSULE_FRAMES"] = str(Path(temporary).resolve())
        finished = subprocess.run(
            command,
            cwd=game.parent,
            env=environment,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.PIPE,
            text=True,
            errors="replace",
            check=False,
        )
        if temporary is not None:
            captured = Path(temporary)
            for bitmap in sorted(captured.glob("*.bmp")):
                png = bitmap_to_png(bitmap)
                png.replace(args.pictures / png.name)
            memory = captured / "memory.txt"
            if memory.is_file():
                memory.replace(args.pictures / memory.name)
    said = [line for line in finished.stderr.splitlines() if "capsule:" in line]
    print("\n".join(said) if said else f"The game said nothing of the capsule. Its exit code is {finished.returncode}.")
    confirmed = any("capsule: replayed " in line and "stayed in step with the recording" in line for line in said)
    if finished.returncode == 0 and not confirmed:
        print("The game exited before confirming replay equivalence.", file=sys.stderr)
        return 2
    if args.exact and finished.returncode == 0 and "disruptor: capsule: RAM exact, 0 mismatches" not in said:
        print("The replay did not confirm every RAM digest.", file=sys.stderr)
        return 3
    return finished.returncode


if __name__ == "__main__":
    sys.exit(main())
