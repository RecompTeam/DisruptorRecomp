"""Restore the three authored Jupiter Station towers from an original sky dump (requires Pillow)."""

import argparse
import collections
import struct
from pathlib import Path

from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT, PERIOD = 1280, 240, 320
SOURCE_HASH = 0xD45C4422C609AD02
EXTENSION_ROWS = 408
CROP = (48, 56, 576, 164)
SCALE = 3
# Source bounds and the beginning of the atmospheric fade for each tower.
TOWERS = ((55, 85, 106, 156, 122), (275, 58, 357, 164, 125), (510, 85, 563, 156, 122))
NEIGHBOURS = ((-1, 0), (1, 0), (0, -1), (0, 1), (-1, -1), (-1, 1), (1, -1), (1, 1))


def indices_hash(indices: bytes) -> int:
    value = 14695981039346656037
    for index in indices:
        value = ((value ^ index) * 1099511628211) & ((1 << 64) - 1)
    return value


def visible_rgba_hash(image):
    rgba = image.tobytes()
    visible = bytearray()
    for offset in range(0, len(rgba), 4):
        alpha = rgba[offset + 3]
        visible.append(alpha)
        if alpha:
            visible.extend(rgba[offset : offset + 3])
    return indices_hash(visible)


def read_dump(path: Path) -> tuple[bytes, tuple[tuple[int, int, int], ...]]:
    data = path.read_bytes()
    if data[:8] != b"DSKYDMP1":
        raise ValueError("Not an original sky dump")
    width, height, rows, columns, _ = struct.unpack_from("<5I", data, 8)
    if (width, height, rows, columns) != (WIDTH, HEIGHT, 4, 20):
        raise ValueError("Unexpected Jupiter panorama dimensions")
    offset = 28 + rows * columns * 8
    palette = struct.unpack_from("<256H", data, offset)
    indices = data[offset + 512 :]
    if len(indices) != WIDTH * HEIGHT or indices_hash(indices) != SOURCE_HASH:
        raise ValueError("The authored tower source hash does not match")
    colors = tuple(tuple(((value >> shift) & 31) * 255 / 31 for shift in (0, 5, 10)) for value in palette)
    return indices, tuple(tuple(round(channel) for channel in color) for color in colors)


def repeated_background(indices, colors, x, y):
    repeats = [colors[indices[y * WIDTH + (x + step * PERIOD) % WIDTH]] for step in (1, 2, 3)]
    return collections.Counter(repeats).most_common(1)[0][0], repeats


def connected_parts(pixels):
    remaining = set(pixels)
    parts = []
    while remaining:
        seed = remaining.pop()
        part, pending = {seed}, [seed]
        for x, y in pending:
            for dx, dy in NEIGHBOURS:
                position = (x + dx, y + dy)
                if position in remaining:
                    remaining.remove(position)
                    part.add(position)
                    pending.append(position)
        parts.append(part)
    return parts


def fill_enclosed_facade(mask, bounds):
    left, top, right, bottom, _ = bounds
    remaining = {(x, y) for y in range(top, bottom) for x in range(left, right)} - mask
    for component in connected_parts(remaining):
        if any(x in (left, right - 1) or y in (top, bottom - 1) for x, y in component):
            continue
        mask.update(component)
    return mask


def smoothstep(start, end, value):
    share = max(0.0, min(1.0, (value - start) / (end - start)))
    return share * share * (3.0 - 2.0 * share)


def matte(color, background, natural_opacity):
    differences = tuple(1.15 * (channel - backdrop) for channel, backdrop in zip(color, background, strict=True))
    minimum = max(
        (difference / max(1, 255 - backdrop) if difference > 0 else -difference / max(1, backdrop))
        for difference, backdrop in zip(differences, background, strict=True)
    )
    opacity = min(1.0, max(minimum, natural_opacity))
    if opacity <= 0.0:
        return (0, 0, 0, 0)
    restored = tuple(
        max(0.0, min(255.0, backdrop + difference / opacity))
        for backdrop, difference in zip(background, differences, strict=True)
    )
    grey = 0.2126 * restored[0] + 0.7152 * restored[1] + 0.0722 * restored[2]
    return (*[round(channel * 0.94 + grey * 0.06) for channel in restored], round(opacity * 255))


def restore_towers(indices, colors):
    outside = collections.Counter(
        indices[y * WIDTH + x]
        for y in range(HEIGHT)
        for x in range(WIDTH)
        if not any(left <= x < right and top <= y < bottom for left, top, right, bottom, _ in TOWERS)
    )
    source = Image.new("RGBA", (WIDTH, HEIGHT))
    pixels = source.load()
    for bounds in TOWERS:
        left, top, right, bottom, fade = bounds
        core = {(x, y) for y in range(top, bottom) for x in range(left, right) if outside[indices[y * WIDTH + x]] <= 20}
        support = set(core)
        for y in range(top, bottom):
            for x in range(left, right):
                if (x, y) in support:
                    continue
                color = colors[indices[y * WIDTH + x]]
                _, repeated = repeated_background(indices, colors, x, y)
                if color not in repeated and any((x + dx, y + dy) in core for dx, dy in NEIGHBOURS):
                    support.add((x, y))
        support = set().union(*(part for part in connected_parts(support) if len(part) >= 3))
        support = fill_enclosed_facade(support, bounds)
        for x, y in support:
            color = colors[indices[y * WIDTH + x]]
            background, _ = repeated_background(indices, colors, x, y)
            opacity = 0.92 * (1.0 - smoothstep(fade, bottom, y))
            pixels[x, y] = matte(color, background, opacity)
    cropped = source.crop(CROP)
    restored = cropped.resize((cropped.width * SCALE, cropped.height * SCALE), Image.Resampling.LANCZOS)
    alpha = restored.getchannel("A")
    rgb = restored.convert("RGB")
    sharpened = rgb.filter(ImageFilter.UnsharpMask(radius=1.0, percent=55, threshold=2))
    detail = alpha.point(lambda value: round(255 * smoothstep(128, 224, value)))
    restored = Image.composite(sharpened, rgb, detail).convert("RGBA")
    restored.putalpha(alpha)
    return restored


def pack_atlas(towers, extension):
    if len(extension) != WIDTH * EXTENSION_ROWS:
        raise ValueError("Unexpected indexed Jupiter extension size")
    indexed = Image.frombytes("L", (WIDTH, EXTENSION_ROWS), extension)
    zero = Image.new("L", indexed.size)
    opaque = Image.new("L", indexed.size, 255)
    atlas = Image.new("RGBA", (towers.width, EXTENSION_ROWS + towers.height))
    atlas.paste(Image.merge("RGBA", (indexed, zero, zero, opaque)), (0, 0))
    atlas.paste(towers, (0, EXTENSION_ROWS))
    return atlas


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dump", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--preview", type=Path)
    args = parser.parse_args()
    indices, colors = read_dump(args.dump)
    towers = restore_towers(indices, colors)
    extension = (ROOT / "src/game/render/assets/sky-rooftop.idx").read_bytes()
    atlas = pack_atlas(towers, extension)
    atlas.save(args.out, format="WEBP", lossless=True, quality=100, method=6, exact=True)
    decoded = Image.open(args.out).convert("RGBA")
    if decoded.size != atlas.size or decoded.crop((0, 0, WIDTH, EXTENSION_ROWS)).getchannel("R").tobytes() != extension:
        raise RuntimeError("Packed indexed extension was not preserved exactly")
    if (
        decoded.crop((0, EXTENSION_ROWS, atlas.width, atlas.height)).getchannel("A").tobytes()
        != towers.getchannel("A").tobytes()
    ):
        raise RuntimeError("Tower transparency was not preserved exactly")
    if args.preview:
        preview = Image.new("RGBA", towers.size, (165, 116, 157, 255))
        preview.alpha_composite(towers)
        preview.save(args.preview)
    print(
        f"{atlas.width}x{atlas.height} packed atlas, {args.out.stat().st_size:,} bytes; indexed sky and alpha verified"
    )
    print(f"Visible RGBA hash: {visible_rgba_hash(towers):016x}")


if __name__ == "__main__":
    main()
