#!/usr/bin/env python3
"""Audit structural invariants in PSXRecomp's generated game code."""

from __future__ import annotations

import re
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GENERATED = ROOT / "generated"
CODE_START = 0x80011200
CODE_END = 0x80056938
EXPECTED_SHARDS = 25
EXPECTED_FUNCTIONS = 579
EXPECTED_DISPATCH_ENTRIES = 12_797
EXPECTED_FUSED_STEPS = 13_105  # The visible-list address hooks remove one fused run.
COMBAT_SITES = {
    0x8003CE3C: 0x00071880,
    0x8002DFE0: 0x00021040,
    0x8002E128: 0x00021040,
    0x8002E31C: 0x00021040,
    0x8002E48C: 0x00021040,
    0x8002EB58: 0x00431023,
    0x80022918: 0x0082102A,
    0x80022934: 0x0044102A,
}
COMBAT_OPERATIONS = {
    0x00071880: "cpu->gpr[3] = cpu->gpr[7] << 2;",
    0x00021040: "cpu->gpr[2] = cpu->gpr[2] << 1;",
    0x00431023: "cpu->gpr[2] = cpu->gpr[2] - cpu->gpr[3];",
    0x0082102A: "cpu->gpr[2] = ((int32_t)cpu->gpr[4] < (int32_t)cpu->gpr[2]) ? 1 : 0;",
    0x0044102A: "cpu->gpr[2] = ((int32_t)cpu->gpr[2] < (int32_t)cpu->gpr[4]) ? 1 : 0;",
}
FINITE_SKYLINE_RENDERER = 0x8003A0F0

FUNCTION_DEFINITION = re.compile(r"^void func_([0-9A-F]{8})\(CPUState\* cpu\)$", re.MULTILINE)
DIRECT_CALL = re.compile(r"\bfunc_([0-9A-F]{8})\(cpu\);")
DISPATCH_ENTRY = re.compile(
    r"\{0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, \d+u, \d+u, "
    r"func_([0-9A-F]{8})\}"
)
CPS_STATIC_TARGET = re.compile(
    r"cpu->pc = 0x([0-9A-F]{8})u; return;\s+"
    r"/\* CPS (?:jal|j) -> 0x[0-9A-F]{8} \*/"
)

UNSIGNED_PORTAL_LEFT = re.compile(
    r"cpu->gpr\[2\] = psx_cyc_load_half\("
    r"cpu, cpu->gpr\[17\], 2, 0x20000u\);\s+(?:PGXP_LOAD\(0x96220000u, _pgxa, cpu->gpr\[2\]\); \}\s+)?"
    r"/\* 0x80041184: 0x96220000 \*/"
)
UNSIGNED_PORTAL_RIGHT = re.compile(
    r"cpu->gpr\[2\] = psx_cyc_load_half\("
    r"cpu, cpu->gpr\[17\] \+ 2, 2, 0x20000u\);\s+(?:PGXP_LOAD\(0x96220002u, _pgxa, cpu->gpr\[2\]\); \}\s+)?"
    r"/\* 0x80041178: 0x96220002 \*/"
)

CPU_PROJECTED_X_SITES = {
    "0x8003A578": "0x244400A0",
    "0x8003A650": "0x244300A2",
    "0x8003B244": "0x244200A0",
    "0x8003B2A0": "0x244200A0",
    "0x8003B988": "0x244200A0",
    "0x8003BD9C": "0x244200A0",
    "0x8003C4AC": "0x244200A0",
    "0x8003D074": "0x244200A0",
    "0x8003F6B4": "0x248700A0",
}

YAW_CONE_SITES = {
    "0x80040FE8": ("0x24710020", "32"),
    "0x80040FF0": ("0x2472FFE0", "-32"),
}

HORIZONTAL_SIDE_PLANE_SITES = {
    "0x8003B8EC": "0x0067102A",
    "0x8003B8F8": "0x0062102A",
    "0x8003BD00": "0x0067102A",
    "0x8003BD0C": "0x0062102A",
    "0x8003C194": "0x02A9102A",
    "0x8003C1A0": "0x02A2102A",
    "0x8003CDA4": "0x0068102A",
    "0x8003CDB0": "0x0062102A",
}

SCREEN_RIGHT_BOUND_SITES = {
    "0x8003D0F8": "0x28E2012C",
    "0x8003D110": "0x2842012C",
}

SCREEN_LEFT_BOUND_SITES = {
    "0x8003D108": "0x28420015",
    "0x8003D118": "0x28E20015",
}

PRECISION_MFC2_SITES = {
    0x8004633C: 0x480A7000,
    0x8004795C: 0x480A7000,
}

PRECISION_STORE_SITES = {
    0x8004641C: 0xACAA0004,
    0x800464BC: 0xACAA0004,
    0x80046524: 0xACAA0004,
    0x80046540: 0xACAA0004,
    0x80046594: 0xACAA0004,
    0x800465D8: 0xACAA0004,
}

PRECISION_COPY_LOAD_SITES = {
    0x80046C4C: (0x8D0C0004, 12),
    0x80046C50: (0x8D2D0004, 13),
    0x80046C54: (0x8D4E0004, 14),
    0x80046C60: (0x8D6F0004, 15),
    0x80047A80: (0x8CA80084, 8),
    0x80047A84: (0x8CA900A4, 9),
    0x80047A88: (0x8CAA00C4, 10),
    0x80047A8C: (0x8CAB00BC, 11),
    0x80047B40: (0x8CA800A4, 8),
    0x80047B44: (0x8CA9008C, 9),
    0x80047B48: (0x8CAA00AC, 10),
    0x80047B4C: (0x8CAB00C4, 11),
    0x80047C00: (0x8CA800C4, 8),
    0x80047C04: (0x8CA900AC, 9),
    0x80047C08: (0x8CAA0094, 10),
    0x80047C0C: (0x8CAB00B4, 11),
    0x80047CC4: (0x8CA800BC, 8),
    0x80047CC8: (0x8CA900C4, 9),
    0x80047CCC: (0x8CAA00B4, 10),
    0x80047CD0: (0x8CAB009C, 11),
    0x80047D6C: (0x8CA80084, 8),
    0x80047D70: (0x8CA9008C, 9),
    0x80047D74: (0x8CAA0094, 10),
    0x80047D78: (0x8CAB009C, 11),
}

PRECISION_COPY_STORE_SITES = {
    0x80046D04: (0xAF2C0008, 12),
    0x80046D08: (0xAF2D0014, 13),
    0x80046D10: (0xAF2E002C, 14),
    0x80046D0C: (0xAF2F0020, 15),
    0x80047A90: (0xAF280008, 8),
    0x80047A94: (0xAF290014, 9),
    0x80047A9C: (0xAF2A002C, 10),
    0x80047A98: (0xAF2B0020, 11),
    0x80047B50: (0xAF280008, 8),
    0x80047B54: (0xAF290014, 9),
    0x80047B5C: (0xAF2A002C, 10),
    0x80047B58: (0xAF2B0020, 11),
    0x80047C10: (0xAF280008, 8),
    0x80047C14: (0xAF290014, 9),
    0x80047C1C: (0xAF2A002C, 10),
    0x80047C18: (0xAF2B0020, 11),
    0x80047CD4: (0xAF280008, 8),
    0x80047CD8: (0xAF290014, 9),
    0x80047CE0: (0xAF2A002C, 10),
    0x80047CDC: (0xAF2B0020, 11),
    0x80047D7C: (0xAF280008, 8),
    0x80047D80: (0xAF290014, 9),
    0x80047D88: (0xAF2A002C, 10),
    0x80047D84: (0xAF2B0020, 11),
}

PRECISION_SCRATCH_STORE_SITES = {
    0x80047A0C: 0xACAA0004,
}

VERTICAL_CAMERA_SITES = {
    0x8003AD54: 0x34020078,
    0x8003ADE4: 0x34020078,
    0x8003B140: 0x34020078,
    0x8003B1EC: 0x34020078,
    0x8003B764: 0x34020078,
    0x8003B990: 0x34020078,
    0x8003BDA4: 0x34020078,
    0x8003C4B4: 0x34020078,
    0x8003C99C: 0x34020078,
    0x8003D07C: 0x34020078,
    0x8003D398: 0x34030078,
    0x8003F6B0: 0x34020078,
    0x8003B900: 0x0205102A,
    0x8003B90C: 0x0202102A,
    0x8003BD14: 0x0206102A,
    0x8003BD20: 0x0202102A,
    0x8003CDB8: 0x0065102A,
    0x8003CDC4: 0x0062102A,
    0x8003D128: 0x28C200DC,
    0x8003D138: 0x28420015,
    0x8003D140: 0x284200DC,
    0x8003D148: 0x28C20015,
    0x8002E4B8: 0x92640022,
    0x8002EAF0: 0x92430020,
    0x8004279C: 0x8FBF016C,
}

FAR_RENDERING_SITES = {
    0x80040FD4: 0x24429D18,
    0x8003A498: 0x00230821,
    0x8003A7A4: 0x00230821,
    0x8003A858: 0x00230821,
    0x8003A6C8: 0x24639D18,
    0x8003A7BC: 0x24639D18,
    0x8003A870: 0x24639D18,
    0x80041100: 0x26319D18,
    0x800240CC: 0x24A59D18,
    0x8002DAE8: 0x25299D18,
    0x8003A0F8: 0x93B300C0,
    0x8003A390: 0xA082001F,
    0x8003A92C: 0x00005812,
    0x8003A964: 0x00681021,
    0x8003AA74: 0x00AC1021,
    0x8003A914: 0x8F8C04A0,
    0x8003B8C8: 0x8F8304A0,
    0x8003BCE0: 0x8F8204A0,
    0x8003C168: 0x8F8304A0,
    0x8003CD64: 0x8F8304A0,
    0x8003B8D8: 0x0072182A,
    0x8003BCEC: 0x0053102A,
    0x8003C178: 0x0077182A,
    0x8003CD70: 0x0077182A,
    0x8003B2CC: 0x8F820494,
    0x8003BA30: 0x8F820494,
    0x8003BE40: 0x8F820494,
    0x8003C628: 0x8F820494,
    0x8003C878: 0x8F820494,
    0x8003D28C: 0x8F820494,
    0x8003FB0C: 0x8F840494,
    0x80043184: 0x8F820494,
    0x800410E0: 0x93830310,
    0x800410F8: 0x8F820680,
    0x800411D8: 0x8F8301D4,
    0x80046370: 0x21EEFD00,
    0x80046C18: 0x3021003F,
    0x800462B0: 0x8FDE0000,
    0x80046B80: 0x8FFF0000,
    0x800479FC: 0x8D6B0000,
    0x8004791C: 0xACAD0004,
    0x80047A50: 0x3108003F,
    0x80047B10: 0x3108003F,
    0x80047BD0: 0x3108003F,
    0x80047C94: 0x3108003F,
    0x80047AD0: 0xAF290030,
    0x80047B90: 0xAF290030,
    0x80047D18: 0xAF290030,
    0x8004279C: 0x8FBF016C,
}

BACKDROP_TILE_SITES = {
    0x8003B328: 0x8FB80040,
    0x8003B338: 0x00621821,
    0x8003B348: 0x8FB80028,
    0x8003B5A8: 0x8F8205B8,
    0x8003B638: 0x8FB80040,
}

SPRITE_DEPTH_SITES = {
    0x8003B98C: 0xAFA20010,
    0x8003BDA0: 0xAFA20010,
    0x8003C4B0: 0xAFA20010,
    0x8003D078: 0xAFA20010,
    0x8003D1B4: 0xA4379EA0,
}

INTRO_SKIP_SITES = {
    0x800147B0: 0x2A820003,
    0x80020A80: 0x2A02005E,
    0x80048678: 0x30420940,
}

WEAPON_LIST_SITES = {
    0x8003D840: 0x93840310,
    0x8003E014: 0x8C637670,
    0x8003E098: 0x8C427670,
    0x8003E0F8: 0x93830310,
    0x8003E8C8: 0x8FBF00DC,
    0x8003E7B8: 0x8C637670,
    0x8003E84C: 0x8C427670,
}

BILLBOARD_ASPECT_SITES = {
    0x8003BB88: 0xA6030016,
    0x8003BFB0: 0xA6030016,
    0x8003C848: 0xA6030016,
    0x8003CAD4: 0xA6020016,
    0x8003D488: 0xA2060025,
    0x800433A0: 0x02A02821,
}

# Code that runs from RAM gets the same calls from one function of the dispatch file.
INTERPRETED_HOOKS = {
    "disruptor_vertical_camera_instruction_hook": VERTICAL_CAMERA_SITES,
    "disruptor_far_rendering_instruction_hook": FAR_RENDERING_SITES,
    "disruptor_billboard_aspect_instruction_hook": BILLBOARD_ASPECT_SITES,
    "disruptor_backdrop_tiles_instruction_hook": BACKDROP_TILE_SITES,
    "disruptor_sprite_depth_instruction_hook": SPRITE_DEPTH_SITES,
    "disruptor_intro_skip_instruction_hook": INTRO_SKIP_SITES,
    "disruptor_weapon_list_instruction_hook": WEAPON_LIST_SITES,
}
INTERPRETED_CASE = re.compile(
    r"    case 0x([0-9A-F]{8})u:\n((?:        if \(instruction == 0x[0-9A-F]{8}u\) \w+\(cpu, address, instruction, 1\);\n)+)"
    r"        break;\n"
)
INTERPRETED_CALL = re.compile(
    r"        if \(instruction == 0x([0-9A-F]{8})u\) (\w+)\(cpu, address, instruction, 1\);\n"
)

# Tests 4-6 widened Disruptor's portal spans into negative X.  Its static-world
# renderer was authored around unsigned 0..320 spans, and yaw-dependent portal
# selection became unstable.  Test 7 instead keeps every portal/outcode bound
# vanilla and squashes the final CPU projection at the exact sites above.
VANILLA_PORTAL_AND_POINT_SITES = (
    "cpu->gpr[2] = 0x0140;  /* 0x8003A430: 0x34020140 */",
    "cpu->write_word(cpu->gpr[29] + 44, cpu->gpr[0]);  /* 0x8003A434: 0xAFA0002C */",
    "cpu->gpr[2] = ((int32_t)cpu->gpr[4] < 321) ? 1 : 0;  /* 0x8003A580: 0x28820141 */",
    "cpu->gpr[4] = cpu->gpr[0];  /* move */  /* 0x8003A584: 0x00002021 */",
    "cpu->gpr[2] = ((int32_t)cpu->gpr[4] < 320) ? 1 : 0;  /* 0x8003A69C: 0x28820140 */",
    "cpu->gpr[2] = (cpu->gpr[6] < (uint32_t)321) ? 1 : 0;  /* 0x8003B6E8: 0x2CC20141 */",
    "cpu->gpr[2] = ((int32_t)cpu->gpr[7] < -160) ? 1 : 0;  /* 0x8003F6C0: 0x28E2FF60 */",
    "cpu->gpr[7] = -160;  /* 0x8003F6D0: 0x2407FF60 */",
    "cpu->gpr[2] = ((int32_t)cpu->gpr[7] < 480) ? 1 : 0;  /* 0x8003F6DC: 0x28E201E0 */",
    "cpu->gpr[7] = 0x01E0;  /* 0x8003F6E8: 0x340701E0 */",
)


def billboard_seam_precedes_texture_stores(shard_text: str) -> bool:
    """Whether the 0x8003D488 hook precedes its CLUT and page stores."""
    seam = shard_text.find("disruptor_billboard_aspect_instruction_hook(cpu, 0x8003D488u, ")
    late = ["/* 0x8003D4A0: 0xA602000E */", "/* 0x8003D4A8: 0xA6020016 */"]
    if seam < 0 or any(shard_text.count(comment) != 1 for comment in late):
        return False
    return seam < shard_text.index(late[0]) < shard_text.index(late[1])


def interpreted_hooks(dispatch_text: str) -> dict[str, dict[int, int]] | None:
    """The calls the dispatch file makes after an instruction that ran from RAM, or None when it has no such list."""
    opening = "void psx_game_instruction_ran(CPUState* cpu, uint32_t address, uint32_t instruction) {\n    switch (address) {\n"
    closing = "    default:\n        break;\n    }\n}\n"
    if dispatch_text.count(opening) != 1:
        return None
    body = dispatch_text[dispatch_text.index(opening) + len(opening) :]
    if closing not in body:
        return None
    body = body[: body.index(closing)]
    cases = INTERPRETED_CASE.findall(body)
    if "".join(f"    case 0x{address}u:\n{calls}        break;\n" for address, calls in cases) != body:
        return None
    hooks: dict[str, dict[int, int]] = {}
    for address, calls in cases:
        called = [callback for _, callback in INTERPRETED_CALL.findall(calls)]
        if called != [callback for callback in INTERPRETED_HOOKS if callback in called]:
            return None
        for word, callback in INTERPRETED_CALL.findall(calls):
            if int(address, 16) in hooks.setdefault(callback, {}):
                return None
            hooks[callback][int(address, 16)] = int(word, 16)
    return hooks


def emitted_instruction_count(shard_text: str, site: str) -> int:
    """How often `statement  /* address */` is emitted as one instruction: on one line, or as the PGXP wrapper's
    `{ uint32_t _pgxN = ...; statement` line followed by its `PGXP_...(...); }  /* address */` line."""
    cut = site.rindex("  /* 0x")
    statement, comment = site[:cut], site[cut + 2 :]
    lines = shard_text.split("\n")
    count = 0
    for index, line in enumerate(lines):
        if not line.endswith(comment):
            continue
        before = line[: -len(comment)].strip()
        if before == statement or (
            index > 0
            and before.startswith("PGXP_")
            and before.endswith("); }")
            and lines[index - 1].strip().startswith("{ uint32_t _pgx")
            and lines[index - 1].strip().endswith("; " + statement)
        ):
            count += 1
    return count


def format_addresses(addresses: set[int]) -> str:
    values = sorted(addresses)
    shown = ", ".join(f"0x{value:08X}" for value in values[:12])
    if len(values) > 12:
        shown += f", ... ({len(values)} total)"
    return shown


def generated_function_body(source: str, address: int) -> str | None:
    start_match = re.search(
        rf"^void func_{address:08X}\(CPUState\* cpu\)\s*\{{",
        source,
        re.MULTILINE,
    )
    if start_match is None:
        return None
    next_match = re.search(
        r"^void func_[0-9A-F]{8}\(CPUState\* cpu\)\s*\{",
        source[start_match.end() :],
        re.MULTILINE,
    )
    end = start_match.end() + next_match.start() if next_match is not None else len(source)
    return source[start_match.start() : end]


FUSED_HEAD = re.compile(r"^    psx_cyc_step([234])\(cpu, ((?:0x[0-9A-F]+u, )*0x[0-9A-F]+u)\);$")
SINGLE_STEP = re.compile(r"^    psx_cyc_step\(cpu, (0x[0-9A-F]+u)\);$")
REGISTER_ASSIGNMENT = re.compile(
    r"^(?:(?:uint32_t|int) )?(cpu->gpr\[\d+\]|_jt_[0-9A-F]{8}|_bc_[0-9A-F]{8}) = ([^;{}\"']*);$"
)
GENERAL_REGISTER = re.compile(r"cpu->gpr\[(\d+)\]")
# The PGXP shadow wrapper of a register instruction: the operands kept for the host-only shadow, then the instruction.
PGXP_SHADOW = re.compile(r"^\{ ((?:uint32_t _pgx\d+ = cpu->gpr\[\d+\]; )+)(.+)$")
PGXP_ALU_LINE = re.compile(
    r"^PGXP_ALU\((?:0x[0-9A-F]+u|\d+u|cpu->gpr\[\d+\]|cpu->hi|cpu->lo|_pgx\d+)(?:, (?:0x[0-9A-F]+u|\d+u|cpu->gpr\[\d+\]|cpu->hi|cpu->lo|_pgx\d+))*\);(?: \})?$"
)
CAST_TYPES = {"uint32_t", "int32_t", "uint16_t", "int16_t", "uint8_t", "int8_t", "uint64_t", "int64_t"}
REGISTER_MARKS = set(" ()+-<>|^~!=?:&_@")


def plain_register(digits: str) -> bool:
    return digits == str(int(digits)) and int(digits) <= 31


def closes_cast(before: str) -> bool:
    """Whether the text, ending in a closing parenthesis, ends with a cast to an integer type."""
    return before[before.rfind("(") + 1 : -1].strip() in CAST_TYPES


def register_only(line: str) -> bool:
    """A line that writes a general register or a branch latch from general registers, constants and casts alone."""
    if not line.isascii():
        return False
    text = re.sub(r"/\*.*?\*/", "", line).strip()
    if "/*" in text or "*/" in text:
        return False
    if not text:
        return True
    if PGXP_ALU_LINE.match(text):
        return all(plain_register(digits) for digits in GENERAL_REGISTER.findall(text))
    shadow = PGXP_SHADOW.match(text)
    if shadow is not None:
        return all(plain_register(digits) for digits in GENERAL_REGISTER.findall(shadow.group(1))) and register_only(
            shadow.group(2)
        )
    match = REGISTER_ASSIGNMENT.match(text)
    if match is None or "@" in match.group(2):
        return False
    target = GENERAL_REGISTER.fullmatch(match.group(1))
    if target is not None and not plain_register(target.group(1)):
        return False
    value = match.group(2)
    if value.count("cpu->gpr[") != len(GENERAL_REGISTER.findall(value)):
        return False
    if not all(plain_register(digits) for digits in GENERAL_REGISTER.findall(value)):
        return False
    value = GENERAL_REGISTER.sub("@", value)
    if any(not (c.isalnum() or c in REGISTER_MARKS) for c in value) or "->" in value:
        return False
    for found in re.finditer(r"\(", value):
        before = value[: found.start()].rstrip()
        if before and (before[-1].isalnum() or before[-1] in "_@"):
            return False
        if before.endswith(")") and not closes_cast(before):
            return False
    for found in re.finditer(r"(?<!&)&(?!&)", value):
        before = value[: found.start()].rstrip()
        if not before or not (before[-1].isalnum() or before[-1] in "_@)"):
            return False
        if before.endswith(")") and closes_cast(before):
            return False
    return set(re.findall(r"\b[A-Za-z_]\w*", value)) <= CAST_TYPES


def fused_step_violations(shard_text: str) -> tuple[int, list[str]]:
    """Every psx_cyc_stepN of the step fusion against the per-instruction steps it stands for, read back from the output."""
    lines = shard_text.split("\n")
    heads = 0
    members_seen = 0
    members_owed = 0
    violations: list[str] = []
    for index, line in enumerate(lines):
        if line == "#if defined(PSX_ENABLE_BLOCK_CYCLES) && defined(PSX_COSIM)":
            members_seen += 1
        head = FUSED_HEAD.match(line)
        if head is None:
            continue
        heads += 1
        masks = head.group(2).split(", ")
        where = f"fused step at shard line {index + 1}"
        if int(head.group(1)) != len(masks):
            violations.append(f"{where}: psx_cyc_step{head.group(1)} with {len(masks)} masks")
            continue
        single = SINGLE_STEP.match(lines[index + 2]) if index + 3 < len(lines) else None
        if (
            lines[index - 1] != "#if defined(PSX_ENABLE_BLOCK_CYCLES) && !defined(PSX_COSIM)"
            or lines[index + 1] != "#elif defined(PSX_ENABLE_BLOCK_CYCLES)"
            or single is None
            or single.group(1) != masks[0]
            or lines[index + 3] != "#endif"
        ):
            violations.append(f"{where}: the co-simulation build does not keep the first step")
            continue
        members_owed += len(masks) - 1
        cursor = index + 4
        for mask in masks[1:]:
            while cursor < len(lines) and lines[cursor] != "#if defined(PSX_ENABLE_BLOCK_CYCLES) && defined(PSX_COSIM)":
                if (
                    lines[cursor] == "#ifdef PSX_COSIM"
                    and cursor + 2 < len(lines)
                    and lines[cursor + 1].startswith("    cosim_instr(")
                    and lines[cursor + 2] == "#endif"
                ):
                    cursor += 3
                    continue
                if not register_only(lines[cursor]):
                    violations.append(f"{where}: {lines[cursor].strip()[:60]!r} lies between its steps")
                    break
                cursor += 1
            else:
                member = SINGLE_STEP.match(lines[cursor + 1]) if cursor + 2 < len(lines) else None
                if member is None or member.group(1) != mask or lines[cursor + 2] != "#endif":
                    violations.append(f"{where}: its step {mask} is not the next one the block takes")
                    break
                cursor += 3
                continue
            break
    if members_seen != members_owed:
        violations.append(f"{members_seen} co-simulation steps stand for {members_owed} fused ones")
    return heads, violations


def main() -> int:
    shards = sorted(GENERATED.glob("SLUS_002.24.code_full_*.c"))
    dispatch_path = GENERATED / "SLUS_002.24.code_dispatch.c"
    failures: list[str] = []

    if len(shards) != EXPECTED_SHARDS:
        failures.append(f"expected {EXPECTED_SHARDS} generated shards, found {len(shards)}")
    if not dispatch_path.is_file():
        failures.append(f"missing {dispatch_path}")
    if failures:
        for failure in failures:
            print(f"error: {failure}")
        return 1

    shard_text = "\n".join(path.read_text(encoding="utf-8") for path in shards)
    dispatch_text = dispatch_path.read_text(encoding="utf-8")

    combat_source = shard_text.replace("\\\n", "")
    combat_calls = re.finditer(
        r'//[^\n]*|/\*(?s:.*?)\*/|"(?:\\.|[^"\\])*"|'
        r"\bpsx_mod_instruction\s*\(\s*cpu\s*,\s*0x([0-9A-Fa-f]{8})u\s*,\s*0x([0-9A-Fa-f]{8})u\s*\)\s*;",
        combat_source,
    )
    trivia = re.compile(r"(?:\s+|//[^\n]*|/\*(?s:.*?)\*/)*")
    seen: set[int] = set()
    for call in combat_calls:
        if call.lastindex is None:
            continue
        address, opcode = (int(value, 16) for value in call.groups())
        if address not in COMBAT_SITES:
            continue
        after_call = trivia.match(combat_source, call.end())
        assert after_call is not None
        emitted = combat_source[after_call.end() : after_call.end() + 600].splitlines()[:2]
        expected = COMBAT_SITES[address]
        shift = expected & 63 == 0
        left = (expected >> (16 if shift else 21)) & 31
        right = (expected >> 16) & 31
        dest = (expected >> 11) & 31
        operands = f"uint32_t _pgx1 = cpu->gpr[{left}];"
        if not shift:
            operands += f" uint32_t _pgx2 = cpu->gpr[{right}];"
        second = f"{(expected >> 6) & 31}u" if shift else "_pgx2"
        if (
            address in seen
            or opcode != expected
            or emitted
            != [
                f"{{ {operands} {COMBAT_OPERATIONS[expected]}",
                f"    PGXP_ALU(0x{expected:08X}u, cpu->gpr[{dest}], _pgx1, {second}); }}  /* 0x{address:08X}: 0x{expected:08X} */",
            ]
        ):
            failures.append(f"invalid combat hook before 0x{address:08X}")
        seen.add(address)
    if seen != COMBAT_SITES.keys():
        failures.append("missing combat hooks: " + format_addresses(COMBAT_SITES.keys() - seen))

    fused_heads, fusion_violations = fused_step_violations(shard_text)
    failures.extend(fusion_violations[:10])
    if fused_heads != EXPECTED_FUSED_STEPS:
        failures.append(f"expected {EXPECTED_FUSED_STEPS} fused step runs, found {fused_heads}")

    skyline_body = generated_function_body(shard_text, FINITE_SKYLINE_RENDERER)
    if skyline_body is None:
        failures.append(f"missing finite-skyline renderer 0x{FINITE_SKYLINE_RENDERER:08X}")
    else:
        enable = "gte_ws_set_suppress(1);"
        disable = "gte_ws_set_suppress(0);"
        if skyline_body.count(enable) != 1 or skyline_body.count(disable) != 1:
            failures.append("finite-skyline renderer lost its single balanced GTE unsquash scope")
        elif skyline_body.index(enable) > skyline_body.index(disable):
            failures.append("finite-skyline GTE unsquash scope closes before it opens")

    definition_matches = FUNCTION_DEFINITION.findall(shard_text)
    definitions = {int(value, 16) for value in definition_matches}
    if len(definition_matches) != len(definitions):
        failures.append("duplicate generated function definitions")
    if len(definitions) != EXPECTED_FUNCTIONS:
        failures.append(f"expected {EXPECTED_FUNCTIONS} functions, found {len(definitions)}")

    direct_calls = {int(value, 16) for value in DIRECT_CALL.findall(shard_text)}
    missing_direct_calls = direct_calls - definitions
    if missing_direct_calls:
        failures.append("direct calls without definitions: " + format_addresses(missing_direct_calls))

    dispatch_matches = DISPATCH_ENTRY.findall(dispatch_text)
    if len(dispatch_matches) != EXPECTED_DISPATCH_ENTRIES:
        failures.append(f"expected {EXPECTED_DISPATCH_ENTRIES} dispatch entries, found {len(dispatch_matches)}")

    dispatch_addresses = {int(address, 16) for address, _, _ in dispatch_matches}
    dispatch_functions = {int(function, 16) for _, _, function in dispatch_matches}
    missing_dispatch_functions = dispatch_functions - definitions
    if missing_dispatch_functions:
        failures.append("dispatch rows reference missing functions: " + format_addresses(missing_dispatch_functions))

    function_entries = {
        int(address, 16)
        for address, resume, function in dispatch_matches
        if int(resume, 16) == 0 and address == function
    }
    missing_function_entries = definitions - function_entries
    extra_function_entries = function_entries - definitions
    if missing_function_entries:
        failures.append("functions without primary dispatch entries: " + format_addresses(missing_function_entries))
    if extra_function_entries:
        failures.append("primary dispatch entries without functions: " + format_addresses(extra_function_entries))

    static_targets = {int(value, 16) for value in CPS_STATIC_TARGET.findall(shard_text)}
    resident_targets = {value for value in static_targets if CODE_START <= value < CODE_END}
    missing_static_targets = resident_targets - dispatch_addresses
    if missing_static_targets:
        failures.append("resident CPS targets without dispatch entries: " + format_addresses(missing_static_targets))

    # Both halves keep the retail unsigned portal representation, so both stay LHU.
    if not UNSIGNED_PORTAL_LEFT.search(shard_text):
        failures.append("portal left edge is not the retail unsigned load at 0x80041184")
    if not UNSIGNED_PORTAL_RIGHT.search(shard_text):
        failures.append("portal right edge load changed unexpectedly at 0x80041178")

    projection_tags = re.findall(
        r"/\* ws CPU-projected screen-x \*/\s*"
        r"/\* (0x[0-9A-F]{8}): (0x[0-9A-F]{8}) \*/",
        shard_text,
    )
    projected_sites = {address: word for address, word in projection_tags}
    if projected_sites != CPU_PROJECTED_X_SITES:
        failures.append(
            "CPU-projected widescreen sites differ: expected "
            + str(CPU_PROJECTED_X_SITES)
            + ", found "
            + str(projected_sites)
        )
    if shard_text.count("psx_ws_project_x(") != len(CPU_PROJECTED_X_SITES):
        failures.append("unexpected CPU-projection helper call count")

    yaw_tags = re.findall(
        r"psx_ws_yaw_cone_offset\((-?\d+), 256u\);\s*"
        r"/\* aspect-scaled wrapping yaw half-FOV \*/\s*"
        r"/\* (0x[0-9A-F]{8}): (0x[0-9A-F]{8}) \*/",
        shard_text,
    )
    generated_yaw_sites = {address: (word, offset) for offset, address, word in yaw_tags}
    if generated_yaw_sites != YAW_CONE_SITES:
        failures.append(
            "yaw-cone sites differ: expected " + str(YAW_CONE_SITES) + ", found " + str(generated_yaw_sites)
        )
    if shard_text.count("psx_ws_yaw_cone_offset(") != len(YAW_CONE_SITES):
        failures.append("unexpected yaw-cone helper call count")

    side_plane_tags = re.findall(
        r"psx_ws_horizontal_slt\([^;]+;\s*"
        r"/\* aspect-scaled camera-horizontal side plane \*/\s*"
        r"/\* (0x[0-9A-F]{8}): (0x[0-9A-F]{8}) \*/",
        shard_text,
    )
    generated_side_plane_sites = {address: word for address, word in side_plane_tags}
    if generated_side_plane_sites != HORIZONTAL_SIDE_PLANE_SITES:
        failures.append(
            "horizontal side-plane sites differ: expected "
            + str(HORIZONTAL_SIDE_PLANE_SITES)
            + ", found "
            + str(generated_side_plane_sites)
        )
    if shard_text.count("psx_ws_horizontal_slt(") != len(HORIZONTAL_SIDE_PLANE_SITES):
        failures.append("unexpected horizontal side-plane helper call count")

    for helper, note, expected, name in (
        ("psx_ws_cull_slti", "ws cull slti site (right edge)", SCREEN_RIGHT_BOUND_SITES, "screen right-bound"),
        ("psx_ws_cull_slti_lower", "ws cull slti lower site", SCREEN_LEFT_BOUND_SITES, "screen left-bound"),
    ):
        bound_tags = re.findall(
            helper + r"\([^;]+;\s*/\* " + re.escape(note) + r" \*/\s*/\* (0x[0-9A-F]{8}): (0x[0-9A-F]{8}) \*/",
            shard_text,
        )
        if dict(bound_tags) != expected:
            failures.append(f"{name} sites differ: expected {expected}, found {dict(bound_tags)}")
        if shard_text.count(helper + "(") != len(expected):
            failures.append(f"unexpected {name} helper call count")

    vertical_camera_matches = re.findall(
        r"disruptor_vertical_camera_instruction_hook\(cpu, "
        r"0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 1\)",
        shard_text,
    )
    generated_vertical_camera_sites = {int(address, 16): int(word, 16) for address, word in vertical_camera_matches}
    if generated_vertical_camera_sites != VERTICAL_CAMERA_SITES or len(vertical_camera_matches) != len(
        VERTICAL_CAMERA_SITES
    ):
        failures.append(
            "reviewed vertical-camera hooks differ: expected "
            + str(VERTICAL_CAMERA_SITES)
            + ", found "
            + str(generated_vertical_camera_sites)
        )
    renderer_entry_hook = "psx_mod_function_entry(cpu, 0x80040E68u)"
    if shard_text.count(renderer_entry_hook) != 1:
        failures.append("expected exactly one reviewed renderer function-entry hook")

    far_rendering_raw_matches = re.findall(
        r"disruptor_far_rendering_instruction_hook\(cpu, "
        r"0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 1\)",
        shard_text,
    )
    far_rendering_matches = re.findall(
        r"(?m)^[ \t]+disruptor_far_rendering_instruction_hook\(cpu, "
        r"0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 1\);"
        r"(?:[ \t]+/\*[^\r\n]*\*/)?[ \t]*$",
        shard_text,
    )
    far_rendering_directive_lines = re.findall(
        r"(?m)^[ \t]*#[^\r\n]*"
        r"disruptor_far_rendering_instruction_hook\(",
        shard_text,
    )
    generated_far_rendering_sites = {int(address, 16): int(word, 16) for address, word in far_rendering_matches}
    if far_rendering_directive_lines:
        failures.append("far-rendering hook shares a preprocessor-directive line")
    if len(far_rendering_raw_matches) != len(far_rendering_matches):
        failures.append("far-rendering hooks must be separate generated statements")
    if generated_far_rendering_sites != FAR_RENDERING_SITES or len(far_rendering_matches) != len(FAR_RENDERING_SITES):
        failures.append(
            "reviewed far-rendering hooks differ: expected "
            + str(FAR_RENDERING_SITES)
            + ", found "
            + str(generated_far_rendering_sites)
        )

    billboard_aspect_matches = re.findall(
        r"disruptor_billboard_aspect_instruction_hook\(cpu, "
        r"0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 1\)",
        shard_text,
    )
    generated_billboard_aspect_sites = {int(address, 16): int(word, 16) for address, word in billboard_aspect_matches}
    if generated_billboard_aspect_sites != BILLBOARD_ASPECT_SITES or len(billboard_aspect_matches) != len(
        BILLBOARD_ASPECT_SITES
    ):
        failures.append(
            "reviewed billboard-aspect hooks differ: expected "
            + str(BILLBOARD_ASPECT_SITES)
            + ", found "
            + str(generated_billboard_aspect_sites)
        )
    if not billboard_seam_precedes_texture_stores(shard_text):
        failures.append("the 0x8003D488 billboard seam must precede its packet's CLUT and texture page stores")

    backdrop_tile_matches = re.findall(
        r"disruptor_backdrop_tiles_instruction_hook\(cpu, "
        r"0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 1\)",
        shard_text,
    )
    generated_backdrop_tile_sites = {int(address, 16): int(word, 16) for address, word in backdrop_tile_matches}
    if generated_backdrop_tile_sites != BACKDROP_TILE_SITES or len(backdrop_tile_matches) != len(BACKDROP_TILE_SITES):
        failures.append(
            "reviewed backdrop-tile hooks differ: expected "
            + str(BACKDROP_TILE_SITES)
            + ", found "
            + str(generated_backdrop_tile_sites)
        )

    backdrop_tile_matches = re.findall(
        r"disruptor_backdrop_tiles_instruction_hook\(cpu, "
        r"0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 1\)",
        shard_text,
    )
    generated_backdrop_tile_sites = {int(address, 16): int(word, 16) for address, word in backdrop_tile_matches}
    if generated_backdrop_tile_sites != BACKDROP_TILE_SITES or len(backdrop_tile_matches) != len(BACKDROP_TILE_SITES):
        failures.append(
            "reviewed backdrop-tile hooks differ: expected "
            + str(BACKDROP_TILE_SITES)
            + ", found "
            + str(generated_backdrop_tile_sites)
        )

    sprite_depth_matches = re.findall(
        r"disruptor_sprite_depth_instruction_hook\(cpu, "
        r"0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 1\)",
        shard_text,
    )
    generated_sprite_depth_sites = {int(address, 16): int(word, 16) for address, word in sprite_depth_matches}
    if generated_sprite_depth_sites != SPRITE_DEPTH_SITES or len(sprite_depth_matches) != len(SPRITE_DEPTH_SITES):
        failures.append(
            "reviewed sprite-depth hooks differ: expected "
            + str(SPRITE_DEPTH_SITES)
            + ", found "
            + str(generated_sprite_depth_sites)
        )

    for pin in (
        "cpu->gpr[11] = -256;  /* 0x8004798C: 0x200BFF00 */",
        "cpu->gpr[11] = 576;  /* 0x800479A8: 0x200B0240 */",
        "cpu->gpr[12] = -256;  /* 0x800479C4: 0x200CFF00 */",
        "cpu->gpr[12] = 496;  /* 0x800479E0: 0x200C01F0 */",
    ):
        if emitted_instruction_count(shard_text, pin) != 1:
            failures.append("the guard band before the 0x80047A0C scratch store changed: " + pin)

    intro_skip_matches = re.findall(
        r"disruptor_intro_skip_instruction_hook\(cpu, "
        r"0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 1\)",
        shard_text,
    )
    generated_intro_skip_sites = {int(address, 16): int(word, 16) for address, word in intro_skip_matches}
    if generated_intro_skip_sites != INTRO_SKIP_SITES or len(intro_skip_matches) != len(INTRO_SKIP_SITES):
        failures.append(
            "reviewed intro-skip hooks differ: expected "
            + str(INTRO_SKIP_SITES)
            + ", found "
            + str(generated_intro_skip_sites)
        )

    weapon_list_matches = re.findall(
        r"disruptor_weapon_list_instruction_hook\(cpu, 0x([0-9A-F]{8})u, 0x([0-9A-F]{8})u, 1\)",
        shard_text,
    )
    generated_weapon_list_sites = {int(address, 16): int(word, 16) for address, word in weapon_list_matches}
    if generated_weapon_list_sites != WEAPON_LIST_SITES or len(weapon_list_matches) != len(WEAPON_LIST_SITES):
        failures.append(
            "reviewed weapon-list hooks differ: expected "
            + str(WEAPON_LIST_SITES)
            + ", found "
            + str(generated_weapon_list_sites)
        )

    precision_mfc2_matches = re.findall(
        r"gte_precision_mfc2_pc_read\(0x([0-9A-F]{8})u, "
        r"0x([0-9A-F]{8})u, 14,",
        shard_text,
    )
    generated_precision_mfc2 = {int(address, 16): int(word, 16) for address, word in precision_mfc2_matches}
    if generated_precision_mfc2 != PRECISION_MFC2_SITES or len(precision_mfc2_matches) != len(PRECISION_MFC2_SITES):
        failures.append(
            "reviewed precision MFC2 hooks differ: expected "
            + str(PRECISION_MFC2_SITES)
            + ", found "
            + str(generated_precision_mfc2)
        )

    precision_store_matches = re.findall(
        r"gte_precision_store_pc_word\(0x([0-9A-F]{8})u, "
        r"0x([0-9A-F]{8})u,",
        shard_text,
    )
    generated_precision_stores = {int(address, 16): int(word, 16) for address, word in precision_store_matches}
    if generated_precision_stores != PRECISION_STORE_SITES or len(precision_store_matches) != len(
        PRECISION_STORE_SITES
    ):
        failures.append(
            "reviewed precision SW hooks differ: expected "
            + str(PRECISION_STORE_SITES)
            + ", found "
            + str(generated_precision_stores)
        )

    precision_scratch_store_matches = re.findall(
        r"gte_precision_scratch_store_pc_word\(0x([0-9A-F]{8})u, "
        r"0x([0-9A-F]{8})u,",
        shard_text,
    )
    generated_precision_scratch_stores = {
        int(address, 16): int(word, 16) for address, word in precision_scratch_store_matches
    }
    if generated_precision_scratch_stores != PRECISION_SCRATCH_STORE_SITES or len(
        precision_scratch_store_matches
    ) != len(PRECISION_SCRATCH_STORE_SITES):
        failures.append(
            "reviewed precision scratchpad SW hooks differ: expected "
            + str(PRECISION_SCRATCH_STORE_SITES)
            + ", found "
            + str(generated_precision_scratch_stores)
        )

    precision_copy_load_matches = re.findall(
        r"gte_precision_copy_pc_read\(0x([0-9A-F]{8})u,\s*"
        r"0x([0-9A-F]{8})u,\s*(\d+),",
        shard_text,
    )
    generated_precision_copy_loads = {
        int(address, 16): (int(word, 16), int(gpr)) for address, word, gpr in precision_copy_load_matches
    }
    if generated_precision_copy_loads != PRECISION_COPY_LOAD_SITES or len(precision_copy_load_matches) != len(
        PRECISION_COPY_LOAD_SITES
    ):
        failures.append(
            "reviewed precision packet-copy LW hooks differ: expected "
            + str(PRECISION_COPY_LOAD_SITES)
            + ", found "
            + str(generated_precision_copy_loads)
        )

    precision_copy_store_matches = re.findall(
        r"gte_precision_copy_pc_word\(0x([0-9A-F]{8})u,\s*"
        r"0x([0-9A-F]{8})u,\s*(\d+),",
        shard_text,
    )
    generated_precision_copy_stores = {
        int(address, 16): (int(word, 16), int(gpr)) for address, word, gpr in precision_copy_store_matches
    }
    if generated_precision_copy_stores != PRECISION_COPY_STORE_SITES or len(precision_copy_store_matches) != len(
        PRECISION_COPY_STORE_SITES
    ):
        failures.append(
            "reviewed precision packet-copy SW hooks differ: expected "
            + str(PRECISION_COPY_STORE_SITES)
            + ", found "
            + str(generated_precision_copy_stores)
        )

    if interpreted_hooks(dispatch_text) != INTERPRETED_HOOKS:
        failures.append(
            "the dispatch file must give code that runs from RAM the calls native code has: "
            + str(interpreted_hooks(dispatch_text))
        )

    for site in VANILLA_PORTAL_AND_POINT_SITES:
        if emitted_instruction_count(shard_text, site) < 1:
            failures.append("retail portal/outcode invariant changed unexpectedly: " + site)
    for tag in (
        "/* ws manual lower",
        "/* ws manual upper",
        "/* ws manual packed",
        "/* ws explicit screen-x cull */",
    ):
        if tag in shard_text:
            failures.append("unsafe native-wide portal emit remains: " + tag)

    print(f"Generated shards:       {len(shards)}")
    print(f"Compiled functions:     {len(definitions)}")
    print(f"Dispatch addresses:     {len(dispatch_addresses)}")
    print(f"Static resident targets:{len(resident_targets):6d}")
    print(f"Fused step runs:        {fused_heads}")
    if failures:
        for failure in failures:
            print(f"error: {failure}")
        return 1
    print("Code-generation audit: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
