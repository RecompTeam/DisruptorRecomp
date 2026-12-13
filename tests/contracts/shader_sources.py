"""Source view of the adjacent C strings that make up an OpenGL program."""

import json
from pathlib import Path


def renderer_with_shader_includes(root: Path) -> str:
    """Expand shared GLSL includes at their use sites, keeping one C literal per source line."""
    runtime = root / "psxrecomp" / "runtime"
    source = (runtime / "src" / "gpu_gl_renderer.c").read_text(encoding="utf-8")
    for name in ("retail_sky", "texture_filters"):
        marker = f'#include "{name}.inc"'
        if marker not in source:
            raise AssertionError(f"OpenGL does not include {name}")
        shader = (runtime / "shaders" / f"{name}.glsl").read_text(encoding="utf-8")
        literals = "\n".join(f"    {json.dumps(line)}" for line in shader.splitlines(keepends=True))
        source = source.replace(marker, literals)
    return source
