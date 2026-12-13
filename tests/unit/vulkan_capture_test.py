"""Verify the synthetic host overlays on two images submitted to the swapchain."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="vulkan-capture-") as directory:
        folder = Path(directory)
        environment = dict(
            os.environ,
            PSX_GL_SHOWN_DUMP=directory,
            PSX_GL_SHOWN_DUMP_SKIP="0",
            PSX_GL_SHOWN_DUMP_COUNT="2",
            PSX_GL_SHOWN_DUMP_WIDTH="320",
        )
        test = subprocess.run(
            [sys.argv[1], "pixels"],
            cwd=folder,
            env=environment,
            capture_output=True,
            text=True,
            timeout=30,
            check=False,
        )
        if test.returncode:
            print(test.stdout, test.stderr, file=sys.stderr)
            return test.returncode
        drawable = next(line for line in test.stdout.splitlines() if line.startswith("test drawable "))
        width, height = map(int, drawable.split()[2:])
        rewind_x = max(0, (width - 128) // 2)
        volume_x = width - 264 if width > 264 else 8
        menu_x = max(0, (width - 80) // 2)
        menu_y = max(0, (height - 32) // 2)
        # Each point lies inside a solid panel. Two are on overlaps, including the clipped rewind panel.
        top_rewind_sample = max(0, height - 272) + 4

        def rewind_color(y: int) -> bytes:
            return b"\xff\x00\xff" if y - (height - 272) < 32 else b"\x00\x00\xff"

        samples = {
            (12, 14): b"\xff\x00\x00",
            (volume_x + 14, menu_y + 11): b"\x00\xff\x00",
            (rewind_x + 4, top_rewind_sample): rewind_color(top_rewind_sample),
            (rewind_x + 4, menu_y + 11): rewind_color(menu_y + 11),
            (menu_x + 5, menu_y + 11): b"\xff\xff\x00",
        }
        for index in range(2):
            file = folder / f"shown_{index:04d}.ppm"
            magic, dimensions, maximum, rgb = file.read_bytes().split(b"\n", 3)
            out_width, out_height = map(int, dimensions.split())
            if magic != b"P6" or maximum != b"255" or len(rgb) != out_width * out_height * 3:
                raise ValueError(f"Invalid frame {index}")
            for (x, y), expected in samples.items():
                dest_x = x * out_width // width
                dest_y = y * out_height // height
                offset = 3 * (dest_y * out_width + dest_x)
                if rgb[offset : offset + 3] != expected:
                    actual = rgb[offset : offset + 3].hex()
                    raise ValueError(f"Frame {index}, pixel {x},{y}: expected {expected.hex()}, got {actual}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
