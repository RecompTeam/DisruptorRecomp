"""Generate the periodic, original cloud density field embedded by the renderer."""

import random
import subprocess
import tempfile
from math import sqrt
from pathlib import Path

SIZE = 1024
OUTPUT = Path(__file__).resolve().parents[1] / "src/game/render/assets/sky-cloud-field.webp"


def octave(frequency: int, seed: int) -> list[float]:
    rng = random.Random(seed)
    grid = [[rng.random() for _ in range(frequency)] for _ in range(frequency)]
    positions = []
    for pixel in range(SIZE):
        position = pixel * frequency / SIZE
        cell = int(position)
        fraction = position - cell
        weight = fraction * fraction * (3 - 2 * fraction)
        positions.append((cell, (cell + 1) % frequency, weight))
    field = []
    for top, bottom, vertical in positions:
        for left, right, horizontal in positions:
            upper = grid[top][left] * (1 - horizontal) + grid[top][right] * horizontal
            lower = grid[bottom][left] * (1 - horizontal) + grid[bottom][right] * horizontal
            field.append(upper * (1 - vertical) + lower * vertical)
    return field


def channel(seed: int, frequencies: tuple[int, ...], weights: tuple[float, ...]) -> list[int]:
    density = [0.0] * (SIZE * SIZE)
    for index, (frequency, weight) in enumerate(zip(frequencies, weights, strict=True)):
        for pixel, value in enumerate(octave(frequency, seed + index * 173)):
            density[pixel] += weight * value
    return [round(255 * max(0.0, min(1.0, 0.5 + 1.65 * (value - 0.5)))) for value in density]


def billows(frequency: int, seed: int) -> list[float]:
    rng = random.Random(seed)
    points = [[(rng.random(), rng.random()) for _ in range(frequency)] for _ in range(frequency)]
    neighbours = [
        [
            [
                (
                    column + points[(row + dy) % frequency][(column + dx) % frequency][0] + dx,
                    row + points[(row + dy) % frequency][(column + dx) % frequency][1] + dy,
                )
                for dy in (-1, 0, 1)
                for dx in (-1, 0, 1)
            ]
            for column in range(frequency)
        ]
        for row in range(frequency)
    ]
    positions = [pixel * frequency / SIZE for pixel in range(SIZE)]
    field = []
    for vertical in positions:
        row = neighbours[int(vertical)]
        for horizontal in positions:
            nearest = min(
                (horizontal - point_x) ** 2 + (vertical - point_y) ** 2 for point_x, point_y in row[int(horizontal)]
            )
            field.append(max(0.0, 1.0 - sqrt(nearest)))
    return field


def main() -> None:
    macro = channel(4821, (5, 11, 23, 47, 97, 197), (0.42, 0.24, 0.15, 0.10, 0.06, 0.03))
    fine = channel(6929, (17, 37, 73, 149, 307), (0.35, 0.27, 0.19, 0.12, 0.07))
    medium_billows = billows(23, 8429)
    small_billows = billows(61, 9817)
    detail = [
        round(0.40 * value + 255 * (0.38 * medium + 0.22 * small))
        for value, medium, small in zip(fine, medium_billows, small_billows, strict=True)
    ]
    high = channel(8293, (7, 15, 31, 67, 137, 277), (0.42, 0.25, 0.15, 0.09, 0.06, 0.03))
    lower = [round(0.82 * density + 0.18 * edge) for density, edge in zip(macro, detail, strict=True)]
    pixels = bytearray(SIZE * SIZE * 4)
    for row in range(SIZE):
        above, below = (row - 7) % SIZE * SIZE, (row + 7) % SIZE * SIZE
        line = row * SIZE
        for column in range(SIZE):
            index = line + column
            gradient_x = lower[line + (column + 7) % SIZE] - lower[line + (column - 7) % SIZE]
            gradient_y = lower[below + column] - lower[above + column]
            pixels[4 * index : 4 * index + 4] = bytes(
                (lower[index], round(127.5 + 0.5 * gradient_x), round(127.5 + 0.5 * gradient_y), max(1, high[index]))
            )
    with tempfile.TemporaryDirectory() as directory:
        source = Path(directory) / "field.pam"
        header = f"P7\nWIDTH {SIZE}\nHEIGHT {SIZE}\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n"
        source.write_bytes(header.encode("ascii") + pixels)
        subprocess.run(
            [
                "ffmpeg",
                "-hide_banner",
                "-loglevel",
                "error",
                "-y",
                "-i",
                str(source),
                "-c:v",
                "libwebp",
                "-lossless",
                "1",
                "-compression_level",
                "6",
                "-pix_fmt",
                "bgra",
                str(OUTPUT),
            ],
            check=True,
        )
        decoded = subprocess.run(
            [
                "ffmpeg",
                "-hide_banner",
                "-loglevel",
                "error",
                "-i",
                str(OUTPUT),
                "-f",
                "rawvideo",
                "-pix_fmt",
                "rgba",
                "pipe:1",
            ],
            check=True,
            capture_output=True,
        ).stdout
        if decoded != pixels:
            raise RuntimeError("Cloud field did not survive lossless encoding in all four channels")
        print(f"Verified {len(decoded):,} RGBA bytes")


if __name__ == "__main__":
    main()
