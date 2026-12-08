"""Pack NASA Blue Marble colour and cloud cover into the orbital sky texture (requires Pillow and NumPy)."""

import argparse
import hashlib
from pathlib import Path

import numpy as np
from PIL import Image

SIZE = (4096, 2048)
SURFACE_SHA256 = "85a24885616097b5e06532b7d8e30fa5d749a782e70ea55971dd8539a0899206"
CLOUDS_SHA256 = "daddaad84d7a33bbbc86cdda3f591099f57cee8607b7bcf3b67eb7e4f7a1c793"
OCEAN_SHA256 = "d4dc80a6ef571939d0abe04a9bed3d3d1e6cd63e59514be1c5e43a6b069e6f1e"
OUTPUT = Path(__file__).resolve().parents[1] / "src/game/render/assets/sky-orbit-earth.webp"


def verified_image(path: Path, expected_hash: str, size: tuple[int, int], mode: str) -> Image.Image:
    with path.open("rb") as source:
        if hashlib.file_digest(source, "sha256").hexdigest() != expected_hash:
            raise ValueError(f"Unexpected NASA source file: {path}")
    with Image.open(path) as source:
        if source.size != size:
            raise ValueError(f"Unexpected NASA image dimensions: {source.size}")
        return source.convert(mode).resize(SIZE, Image.Resampling.LANCZOS)


def smoothstep(low: float, high: float, values: np.ndarray) -> np.ndarray:
    share = np.clip((values - low) / (high - low), 0.0, 1.0)
    return share * share * (3.0 - 2.0 * share)


def grade_surface(surface: Image.Image, ocean_colour: Image.Image) -> Image.Image:
    colours = np.asarray(surface, dtype=np.float32) / 255.0
    red, green, blue = np.moveaxis(colours, 2, 0)
    ocean = (1.0 - smoothstep(0.025, 0.13, np.maximum(red, green))) * smoothstep(0.004, 0.04, blue - red)
    graded = np.clip(colours + ocean[..., None] * np.array([0.018, 0.071, 0.175], dtype=np.float32), 0.0, 1.0)
    water = np.asarray(ocean_colour, dtype=np.float32) / 255.0
    water_red, _, water_blue = np.moveaxis(water, 2, 0)
    water_valid = smoothstep(0.015, 0.065, water_blue - water_red) * (1.0 - smoothstep(0.15, 0.4, water_red))
    water_grade = np.clip(water * 0.86 + np.array([0.014, 0.046, 0.135], dtype=np.float32), 0.0, 1.0)
    share = (ocean * water_valid * 0.9)[..., None]
    graded = graded * (1.0 - share) + water_grade * share
    return Image.fromarray(np.rint(255.0 * graded**0.85).astype(np.uint8))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("surface", type=Path)
    parser.add_argument("clouds", type=Path)
    parser.add_argument("ocean", type=Path)
    parser.add_argument("--out", type=Path, default=OUTPUT)
    arguments = parser.parse_args()
    surface = grade_surface(
        verified_image(arguments.surface, SURFACE_SHA256, (5400, 2700), "RGB"),
        verified_image(arguments.ocean, OCEAN_SHA256, (2048, 1024), "RGB"),
    )
    clouds = verified_image(arguments.clouds, CLOUDS_SHA256, (2048, 1024), "L")
    surface.putalpha(clouds)
    surface.save(arguments.out, "WEBP", quality=86, alpha_quality=72, method=6, exact=True)
    print(f"{arguments.out}: {SIZE[0]}x{SIZE[1]}, {arguments.out.stat().st_size} bytes")


if __name__ == "__main__":
    main()
