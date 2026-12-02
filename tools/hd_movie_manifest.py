"""Inventory an explicitly prepared, authorized HD media folder without encoding or publishing its contents."""

import argparse
import hashlib
import json
import re
import struct
import subprocess
import tomllib
from fractions import Fraction
from pathlib import Path

ASSET_NAME = re.compile(r"(intro|movie)-(English|French|German|Japanese|all)-(\d+)\.(png|mp4)")


def digest(path: Path) -> str:
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def picture(path: Path) -> dict[str, int]:
    with path.open("rb") as source:
        header = source.read(24)
    if len(header) != 24 or header[:16] != b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR":
        raise ValueError(f"{path.name}: expected a PNG")
    width, height = struct.unpack(">II", header[16:24])
    if not 240 <= height <= 2160 or width * 3 != height * 4:
        raise ValueError(f"{path.name}: expected a 4:3 still 240–2160 pixels high")
    return {"width": width, "height": height}


def frame_tick(index: int, fps: int, time_base: Fraction) -> int:
    ticks = Fraction(index, fps) / time_base
    return (2 * ticks.numerator + ticks.denominator) // (2 * ticks.denominator)


def frame_time_base_valid(fps: int, time_base: Fraction) -> bool:
    return 0 < time_base <= Fraction(1, fps)


def video(path: Path, first_frame: int) -> dict[str, int | str]:
    probe = subprocess.run(
        ["ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", str(path)],
        capture_output=True,
        text=True,
        timeout=60,
        check=True,
    )
    probed = json.loads(probe.stdout)
    streams = probed["streams"]
    if len(streams) != 1 or streams[0]["codec_type"] != "video":
        raise ValueError(f"{path.name}: expected exactly one video stream and no audio")
    stream = streams[0]
    width, height = stream["width"], stream["height"]
    fps = {"25/1": 25, "30/1": 30}.get(stream.get("avg_frame_rate"))
    frames = int(stream.get("nb_frames", "0"))
    codec = stream["codec_name"]
    if (
        not 320 <= width <= 1920
        or not 180 <= height <= 1440
        or width % 4
        or height % 2
        or width * 3 < height * 4
        or not fps
        or not 1 <= frames <= 54000
        or codec not in {"av1", "h264"}
        or stream.get("pix_fmt") not in {"yuv420p", "yuv420p10le", "yuvj420p"}
        or stream.get("sample_aspect_ratio") not in {None, "N/A", "0:1", "1:1"}
        or any(item.get("side_data_type") == "Display Matrix" for item in stream.get("side_data_list", []))
        or "rotate" in stream.get("tags", {})
        or not 0 <= first_frame <= 1000
    ):
        raise ValueError(f"{path.name}: unsupported dimensions, codec, frame rate or timeline")
    timestamps = sorted(int(packet["pts"]) for packet in probed["packets"])
    time_base = Fraction(stream["time_base"])
    if (
        not frame_time_base_valid(fps, time_base)
        or len(timestamps) != frames
        or not timestamps
        or timestamps[0] != int(stream.get("start_pts", 0))
        or any(
            timestamp - timestamps[0] != frame_tick(index, fps, time_base) for index, timestamp in enumerate(timestamps)
        )
    ):
        raise ValueError(f"{path.name}: variable frame rate or discontinuous presentation timestamps")
    return {"width": width, "height": height, "fps": fps, "frames": frames, "codec": codec, "first_frame": first_frame}


def make_manifest(directory: Path, version: str, timeline: dict[str, int]) -> str:
    if not re.fullmatch(r"(?:0|[1-9]\d{0,8})\.(?:0|[1-9]\d{0,8})\.(?:0|[1-9]\d{0,8})", version):
        raise ValueError("Use a numeric version such as 1.0.0")
    lines = ["schema = 1", f'version = "{version}"']
    seen_timeline = set()
    total = 0
    count = 0
    for path in sorted(directory.iterdir()):
        if path.suffix not in {".mp4", ".png"}:
            continue
        match = ASSET_NAME.fullmatch(path.name)
        if not match or not path.is_file() or path.is_symlink():
            raise ValueError(f"Unexpected media filename: {path.name}")
        kind, language, number, extension = match.groups()
        asset_id = int(number)
        if str(asset_id) != number or asset_id > (2 if kind == "intro" else 19):
            raise ValueError(f"Invalid media ID: {path.name}")
        if kind == "intro" and extension == "png":
            properties = picture(path)
        elif kind == "movie" and extension == "mp4" and language != "all":
            if path.name not in timeline or type(timeline[path.name]) is not int:
                raise ValueError(f"Supply the first native frame number for {path.name}")
            properties = video(path, timeline[path.name])
            seen_timeline.add(path.name)
        else:
            raise ValueError(f"Invalid media type or language: {path.name}")
        size = path.stat().st_size
        if not 0 < size <= (64 << 20 if kind == "intro" else 1 << 30):
            raise ValueError(f"Invalid media file size: {path.name}")
        total += size
        count += 1
        properties = dict(kind=kind, id=asset_id, language=language, bytes=size, sha256=digest(path), **properties)
        lines.extend(("", "[[asset]]"))
        lines.extend(f"{key} = {json.dumps(value)}" for key, value in properties.items())
    if not count or count > 100 or total > 8 << 30 or seen_timeline != set(timeline):
        raise ValueError("Invalid asset count, total size or unused native frame mapping")
    return "\n".join(lines) + "\n"


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="folder of authorized, video-only MP4 and PNG replacements")
    parser.add_argument("version")
    parser.add_argument("--timeline", type=Path, required=True, help="TOML file with the [first_frame] mapping")
    args = parser.parse_args()
    with args.timeline.open("rb") as source:
        timeline = tomllib.load(source)["first_frame"]
    manifest = make_manifest(args.directory, args.version, timeline)
    destination = args.directory / "manifest.toml"
    temporary = destination.with_suffix(".toml.tmp")
    temporary.write_text(manifest, encoding="utf-8", newline="\n")
    temporary.replace(destination)
    print(destination)


if __name__ == "__main__":
    main()
