"""Compile the shared lighting shader sources for Vulkan and describe their descriptor and uniform layouts."""

import argparse
import ast
import operator
import re
import struct
import subprocess
import tempfile
from pathlib import Path

PROGRAMS = {
    "trace": ("DDGI_VS", "DDGI_TRACE_FS"),
    "update": ("DDGI_VS", "DDGI_UPDATE_FS"),
    "classify": ("DDGI_VS", "DDGI_CLASSIFY_FS"),
    "sunmap": ("DDGI_SUNMAP_VS", "DDGI_SUNMAP_FS"),
    "air": ("DDGI_VS", "DDGI_AIR_FS"),
    "mix": ("PRESENT_VS", "DDGI_MIX_FS"),
    "lamp": ("DDGI_VS", "DDGI_LAMP_FS"),
    "mix_single": ("PRESENT_VS", "DDGI_MIX_FS"),
    "copy": ("DDGI_COPY_VS", "DDGI_COPY_FS"),
    "flat": ("DDGI_VS", "DDGI_FLAT_FS"),
}
UNIFORM = re.compile(r"\buniform\s+(\w+)\s+([^;]+);")
TOKEN = re.compile(r'/\*[\s\S]*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"|;')
OPERATIONS = {ast.Add: operator.add, ast.Sub: operator.sub, ast.Mult: operator.mul, ast.Div: operator.floordiv}


def shader_definitions(text, names):
    definitions = {}
    for match in re.finditer(r"\bstatic\s+const\s+char\s*\*\s*(\w+)\s*=", text):
        name = match[1]
        if name in names:
            stop = next(token.end() for token in TOKEN.finditer(text, match.end()) if token[0] == ";")
            definitions[name] = text[match.start() : stop]
    return definitions


def original_sources(root, compiler, temporary, sky):
    gl = (root / "src/gpu_gl_renderer.c").read_text(encoding="utf-8")
    ddgi = (root / "src/gpu_gl_ddgi.c.inc").read_text(encoding="utf-8")
    header = (root / "include/gpu_ddgi.h").read_text(encoding="utf-8")
    header += "\n" + (root / "include/gpu_view_projection.h").read_text(encoding="utf-8")
    for dependency in re.findall(r'^#include "(gpu_ddgi_\w+.h)"', ddgi, re.MULTILINE):
        header += "\n" + (root / "include" / dependency).read_text(encoding="utf-8")
    if sky:
        header += "\n" + sky.read_text(encoding="utf-8")
        for source_name in (
            "blast_animation_glsl.h",
            "hud_widgets_glsl.h",
            "archive_terminal.h",
            "archive_terminal_gl.inc",
        ):
            header += "\n" + (sky.parent / source_name).read_text(encoding="utf-8")
    header += "\n" + (root / "src/gpu_gl_factory_water.c.inc").read_text(encoding="utf-8")
    macros = []
    for line in (header + "\n" + gl + "\n" + ddgi).replace("\\\n", " ").splitlines():
        if (
            re.match(
                r"^#define (?:DDGI_|GPU_DDGI_|PSX_CAMERA_|PSX_DYNAMIC_SKY_GLSL|PSX_BLAST_|PSX_ZODIAC_|PSX_SHOCK_TAG|PSX_PANEL_BACKING|ARCHIVE_(?:STRING|TERMINAL_(?:SAMPLE|FRAGMENT))|\w+_ARCHIVE_GLASS_|FACTORY_(?:WATER|SIGN)_FRAGMENT|PSX_DDGI_|SSAO_|SHADE_ADD_|PRESENT_UI_SAMPLE\b)",
                line,
            )
            and line.split() != ["#define", "ARCHIVE_TERMINAL_FRAGMENT"]
            and not line.rstrip().endswith(' ""')
        ):
            macros.append(line)
    names = {stage for pair in PROGRAMS.values() for stage in pair}
    declarations = shader_definitions(gl + "\n" + ddgi, names)
    names.update(("camera", "atmosphere", "retail", "ambient"))
    declarations["camera"] = "static const char *camera = PSX_CAMERA_RAY_GLSL;"
    declarations["atmosphere"] = "static const char *atmosphere = PSX_DYNAMIC_SKY_GLSL;"
    declarations["ambient"] = shader_definitions(gl, {"SSAO_MIX_FS"})["SSAO_MIX_FS"].replace(
        "SSAO_MIX_FS", "ambient", 1
    )
    first = gl.index('    "int sky_texel(int u, int v, bool grown)')
    begin_glyph = gl.index('    "const vec2 kAround[8]', first)
    end_glyph = gl.index('    "void main(){', begin_glyph)
    declarations["retail"] = "#define PSX_HAS_GAME_HOST 1\nstatic const char *retail =\n" + gl[first:begin_glyph] + ";"
    # Repeating the generic material shader at every glyph tap makes cold pipeline compilation exceed 30 s.
    glyph = gl[begin_glyph:end_glyph]
    glyph = glyph[: glyph.index('    "bool sample_texture(')] + glyph[glyph.index('    "bool texel_in(') :]

    names.add("effects")
    begin_filter = gl.index('    "vec4 filter_tap(')
    end_filter = gl.index("    FACTORY_WATER_FRAGMENT", begin_filter)
    begin_sample = gl.index('    "bool sample_texture(vec2 sample_uv')
    end_sample = gl.index('    "int sky_texel(', begin_sample)
    sample = gl[begin_sample:end_sample].replace(
        "PSX_SPECIAL_MATERIAL_SAMPLE",
        'PSX_ZODIAC_SAMPLE PSX_PANEL_BACKING "if(v_material_animation.x<=-1048577.){" PSX_BLAST_SAMPLE "}"'
        ' "else if(v_material_animation.x<0. && archive_size.x>0){" ARCHIVE_TERMINAL_SAMPLE "}"',
    )
    if not sky:
        declarations["atmosphere"] = 'static const char *atmosphere = "";'
        sample = gl[begin_sample:end_sample].replace("PSX_SPECIAL_MATERIAL_SAMPLE", "")
    materials = "PSX_BLAST_GLSL PSX_ZODIAC_GLSL ARCHIVE_TERMINAL_FRAGMENT" if sky else ""
    declarations["effects"] = (
        "static const char *effects =\n"
        + gl[begin_filter:end_filter]
        + f"FACTORY_WATER_FRAGMENT FACTORY_SIGN_FRAGMENT {materials}\n"
        + sample
        + glyph.replace("sample_texture(", "nearest_texel(")
        + ";"
    )
    if declarations.keys() != names:
        raise ValueError(f"Missing lighting programs: {names - declarations.keys()}")
    source = temporary / "shared_lighting.c"
    source.write_text("\n".join(macros + list(declarations.values())), encoding="utf-8")
    flags = (
        ["/nologo", "/EP", "/TC", "/utf-8"] if compiler.stem.lower() in {"cl", "clang-cl"} else ["-E", "-P", "-x", "c"]
    )
    expanded = subprocess.check_output([compiler, *flags, source], encoding="utf-8")
    shaders = {}
    for name, declaration in shader_definitions(expanded, names).items():
        literals = [token[0] for token in TOKEN.finditer(declaration) if token[0].startswith('"')]
        unresolved = TOKEN.sub("", declaration.split("=", 1)[1]).strip()
        if unresolved:
            raise ValueError(f"{name} contains unexpanded shader tokens: {unresolved}")
        shaders[name] = "".join(ast.literal_eval(literal) for literal in literals)
    return shaders


def array_count(expression, constants):
    def value(node):
        if isinstance(node, ast.Constant) and type(node.value) is int:
            return node.value
        if isinstance(node, ast.BinOp) and type(node.op) in OPERATIONS:
            return OPERATIONS[type(node.op)](value(node.left), value(node.right))
        if isinstance(node, ast.Name):
            return array_count(constants[node.id], constants)
        raise ValueError(f"Unsupported shader array dimension {expression!r}")

    return value(ast.parse(expression.strip(), mode="eval").body)


def uniforms(stages):
    constants = dict(re.findall(r"^#define\s+(\w+)[ \t]+([^\n]+)", "\n".join(stages), re.MULTILINE))
    entries = {}
    for stage in stages:
        clean = re.sub(r"/\*[\s\S]*?\*/|//[^\n]*", " ", stage)
        for match in UNIFORM.finditer(clean):
            kind = match[1]
            for declaration in match[2].split(","):
                entry = re.fullmatch(r"\s*(\w+)(?:\s*\[([^\]]+)\])?\s*", declaration)
                if not entry:
                    raise ValueError(f"Unsupported shader uniform: {declaration}")
                name, length = entry.groups()
                field = (kind, array_count(length, constants) if length else 1)
                if name in entries and entries[name] != field:
                    raise ValueError(f"Conflicting definitions of {name}")
                entries[name] = field
    return entries


def core_texture_gather(source):
    source = re.sub(r"#ifdef GL_ARB_texture_gather\n#extension[^#]+#endif", "", source)
    return source.replace("#ifdef GL_ARB_texture_gather", "#if 1")


def vulkan_stage(source, entries, stage, sunmap):
    source = re.sub(r"/\*[\s\S]*?\*/|//[^\n]*", " ", source)
    source = re.sub(r"^#version[^\n]*\n", "", source)
    source = re.sub(r"\bhalf\b", "probe_half", source)
    source = core_texture_gather(source)
    source = UNIFORM.sub("", source)
    block, textures = [], []
    offset, binding = 0, 1
    table = []
    for name, (kind, count) in entries.items():
        if "sampler" in kind:
            textures.append(f"layout(set=0,binding={binding}) uniform {kind} {name};")
            table.append((name, -1, binding, count, 2 if kind == "usampler2D" else 3 if kind == "sampler2DMS" else 1))
            binding += 1
        else:
            if kind not in {"vec4", "float", "int", "ivec4", "vec2", "vec3", "ivec2"}:
                raise ValueError(f"Unsupported UBO member type: {kind}")
            block.append(f"layout(offset={offset}) {kind} {name}" + (f"[{count}]" if count > 1 else "") + ";")
            table.append((name, offset, 0, count, 0))
            offset += count * 16
    head = "#version 450\n" + "\n".join(textures) + "\n"
    if block:
        head += "layout(std140,set=0,binding=0) uniform LightParams {\n" + "\n".join(block) + "\n};\n"
    locations = {"v_uv": 0, "v_mat": 1, "frag": 0, "geo": 1, "air": 2}
    source = re.sub(
        r"(?<!\))\b((?:flat )?(?:in|out) (?:[iu]?vec[234]|float) (\w+)\s*;)",
        lambda m: (
            f"layout(location={locations[m[2]]}) {m[1]}"
            if m[2] in locations
            and not re.search(r"layout\s*\([^)]*\)\s*$", source[max(0, m.start() - 36) : m.start()])
            else m[0]
        ),
        source,
    )
    source = source.replace("gl_VertexID", "gl_VertexIndex").replace("1.0-p.y", "p.y")
    if stage == "vert" and sunmap:
        source = source.replace("void main()", "void project_sun()")
        source += "\nvoid main(){ project_sun(); gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5; }\n"
    return head + source, table, max(offset, 16), binding - 1


def generate(args):
    with tempfile.TemporaryDirectory(prefix="psx-vk-light-") as directory:
        temporary = Path(directory)
        originals = original_sources(args.runtime, args.compiler, temporary, args.sky)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        for key in ("camera", "atmosphere", "retail", "effects"):
            body = originals[key]
            if key == "effects":
                body = body.replace("uniform sampler2D u_archive_terminal;", "")
                body = body.replace("textureSize(u_archive_terminal, 0)", "archive_size")
                body = body.replace(
                    "texelFetch(u_archive_terminal, pixel, 0)",
                    "unpackUnorm4x8(archive_pixels[pixel.y*archive_size.x+pixel.x])",
                )
                body = body.replace(
                    "texelFetch(u_fortress_water_patch, ivec2(across,stripe), 0).r", "water_patch[stripe*96+across]"
                )
                body = body.replace("uniform float u_blast_before;", "")
                body = body.replace("uniform float u_factory_water_tick;", "")
                body = body.replace("uniform usampler2D u_fortress_water_patch;", "")
                body = body.replace("uniform bool u_fortress_water_patch_ready;", "")
                ambient = core_texture_gather(originals["ambient"])
                ambient = UNIFORM.sub("", ambient).replace("#version 330\n", "")
                ambient = ambient.replace("in vec2 v_uv; out vec4 frag;", "")
                ambient = ambient.replace("texture(u_depth, uv).r", "AO_DEPTH(uv)")
                body = f"#ifdef VK_AMBIENT_MIX\n{ambient}\n#else\n{body}\n#endif\n"
            if key == "atmosphere" and not args.sky:
                body = "#define PSX_NO_DYNAMIC_SKY\n#undef DYNAMIC_FIELD\n"
            if key == "atmosphere":
                body = body.replace(
                    "uniform sampler2D u_cloud_field;",
                    "layout(set=FIELD_SET,binding=1) uniform sampler2D u_cloud_field;",
                )
                body = body.replace(
                    "uniform vec4 u_cloud_frame",
                    "layout(set=FIELD_SET,binding=0,std140) uniform Atmosphere { vec4 u_cloud_frame",
                )
                body = body.replace("uniform vec4 ", "vec4 ").replace(
                    "vec4 u_deck_eye;", "vec4 u_deck_eye; vec4 u_cloud_clear; };"
                )
            (args.output.parent / f"{key}_shared.glsl").write_text(body, encoding="utf-8")
        output = ["/* Generated from the renderer's shared lighting shaders. */", "#include <stdint.h>"]
        programs = []
        for program, pair in PROGRAMS.items():
            stages = [originals[name] for name in pair]
            if program == "mix_single":
                stages = [
                    raw.replace("sampler2DMS u_glow_ms", "sampler2D u_glow_ms").replace(
                        "textureSize(u_glow_ms)", "textureSize(u_glow_ms, 0)"
                    )
                    for raw in stages
                ]
            entries = uniforms(stages)
            active = 0
            for ext, raw in zip(("vert", "frag"), stages, strict=True):
                source, table, size, samplers = vulkan_stage(raw, entries, ext, program == "sunmap")
                if program in {"mix", "mix_single"} and ext == "frag":
                    source = source.replace("in vec2 v_uv;", "in vec2 screen_uv; vec2 v_uv;")
                    source = source.replace("void main()", "void shade_present()")
                    source += """
void main() {
    vec2 half_texel = 0.5 / vec2(textureSize(u_tex, 0));
    v_uv = clamp(screen_uv, u_uv_rect.xy + half_texel, u_uv_rect.zw - half_texel);
    shade_present();
    frag.a = 1.0;
}
"""
                path = temporary / f"{program}.{ext}"
                path.write_text(source, encoding="utf-8")
                spv = path.with_suffix("." + ext + ".spv")
                result = subprocess.run(
                    [args.glslc, "--target-env=vulkan1.1", "-O", path, "-o", spv],
                    capture_output=True,
                    text=True,
                    check=False,
                )
                if result.returncode:
                    line = re.search(r":(\d+): error:", result.stderr)
                    excerpt = ""
                    if line:
                        rows = source.splitlines()
                        where = int(line[1])
                        excerpt = "\n".join(
                            f"{i + 1}: {rows[i]}" for i in range(max(0, where - 3), min(len(rows), where + 2))
                        )
                    raise RuntimeError(f"{path.name}: {result.stderr}\n{excerpt}")
                binary = spv.read_bytes()
                words = struct.unpack(f"<{len(binary) // 4}I", binary)
                at = 5
                while at < len(words):
                    length, opcode = words[at] >> 16, words[at] & 65535
                    if not length:
                        raise ValueError(f"{path.name}: invalid SPIR-V instruction")
                    if opcode == 71 and length == 4 and words[at + 2] == 33:
                        active |= 1 << words[at + 3]
                    at += length
                output.append(f"static const uint32_t fx_{program}_{ext}[] = {{")
                output.extend(" ".join(f"0x{v:08x}," for v in words[i : i + 8]) for i in range(0, len(words), 8))
                output.append("};")
            output.append(f"static const VkLightUniform fx_{program}_uniforms[] = {{")
            output.extend(f'{{"{name}",{off},{bind},{count},{kind}}},' for name, off, bind, count, kind in table)
            output.append("};")
            programs.append(
                f'{{"{program}",fx_{program}_vert,sizeof(fx_{program}_vert),fx_{program}_frag,sizeof(fx_{program}_frag),fx_{program}_uniforms,{len(table)},{size},{samplers},{active}u}},'
            )
        output.extend(["static const VkLightProgramInfo fx_programs[] = {", *programs, "};"])
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text("\n".join(output) + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("runtime", "compiler", "glslc", "output"):
        parser.add_argument("--" + option, type=Path, required=True)
    parser.add_argument("--sky", type=Path)
    generate(parser.parse_args())
