"""Package a release for Windows (Setup.exe and portable ZIP) and Linux (AppImage and tarball),
with the Velopack update packages.

The program's files come from an explicit list and exclude game data. The packages carry the release's section of
CHANGELOG.md as their notes. The GitHub release's text is release/notes/<version>.md when it is written, else that
section, with explicit anchors for its links to its own headings. The previous release on GitHub, when there is one, gives the update a delta package. Nothing is
published unless --publish is given. The players' files are signed with Sigstore first: a browser opens to sign in as
the organisation's account, and each gets a bundle and a line of SLSA provenance. Windows comes first and makes
the release as a draft, Linux adds its files and publishes it, so players never see a release without them.

A release goes in two runs. Without --publish the script packs, from a build whose SOURCE_COMMIT names the
checkout's commit, and records the packages' digests in packed.json. Then tools/release_smoke.py tests the player's
file it names, and the installed launcher's --updates-from <packages folder> rehearses the update. --publish packs
nothing: it signs and uploads that packing, and stops unless it came from a clean checkout of this commit, is
unchanged, passed the smoke test, and the build workflow passed on the commit. --skip-smoke explicitly waives
the smoke test and update rehearsal for a release.
"""

from __future__ import annotations

import argparse
import base64
import datetime
import hashlib
import io
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from collections.abc import Iterator
from contextlib import contextmanager
from dataclasses import dataclass
from pathlib import Path

from release_preflight import check_release_inputs
from release_smoke import LINUX_ARCHIVE, MIN_SECONDS, REQUIRED_CHECKS, WINDOWS_PORTABLE_ENTRY, WINDOWS_PORTABLE_STUB

ROOT = Path(__file__).resolve().parents[1]
REPOSITORY = "https://github.com/RecompTeam/DisruptorRecomp"
PACKAGE_ID = "DisruptorRecomp"
WINDOWS_PORTABLE = f"{PACKAGE_ID}-win-Portable.zip"
WINDOWS_PAYLOAD_MANIFEST = f"{WINDOWS_PORTABLE}.manifest.json"
# The packer must match the Velopack C library the launcher links (src/launcher/CMakeLists.txt).
VPK = "vpk@1.2.161"
APPIMAGE_RUNTIME_SHA256 = "617aa77314d57c8b8e4fae9c3f0b35af7b30d5529cb69e98f64f92510ed98a46"


@dataclass(frozen=True)
class Platform:
    """What a release for one system is packed from and into."""

    name: str
    channel: str  # Velopack's, in the names of its files
    executable_suffix: str
    player_files: tuple[str, ...]
    install: str  # the release text's lines for this system


PLATFORMS = {
    "windows": Platform(
        "windows",
        "win",
        ".exe",
        (f"{PACKAGE_ID}-win-Setup.exe", WINDOWS_PORTABLE),
        "**Windows 10 or 11 x64**\n\n"
        f"- Download **{PACKAGE_ID}-win-Setup.exe** and run it\n"
        "- It installs the game into `%LocalAppData%\\DisruptorRecomp`, with shortcuts on the desktop and in the Start "
        "menu\n"
        "- Your files are kept in `%LocalAppData%\\DisruptorRecompData`\n"
        f"- Or, without installing, unpack **{PACKAGE_ID}-win-Portable.zip** into a folder of its own and run "
        f"`{WINDOWS_PORTABLE_ENTRY}`\n"
        "- Both Windows downloads include the Visual C++ runtime\n"
        "- The portable copy keeps your files in its `data` folder\n"
        f"- The signed **{WINDOWS_PAYLOAD_MANIFEST}** lists every file in the portable ZIP with its SHA-256 and size\n",
    ),
    "linux": Platform(
        "linux",
        "linux",
        "",
        (f"{PACKAGE_ID}.AppImage", LINUX_ARCHIVE),
        "**Linux x64, glibc 2.35 or newer**\n\n"
        f"- Download **{PACKAGE_ID}.AppImage**\n"
        f"- Make it executable with `chmod +x {PACKAGE_ID}.AppImage`\n"
        "- Run it\n"
        "- Your files are kept in `~/.local/share/DisruptorRecompData`\n"
        f"- For the portable archive, unpack **{LINUX_ARCHIVE}** and run `DisruptorRecomp/DisruptorLauncher`\n"
        "- The archive keeps your files in its `data` folder\n",
    ),
}
# The player's file the smoke test starts on each system.
SMOKE_FILES = {"windows": WINDOWS_PORTABLE, "linux": f"{PACKAGE_ID}.AppImage"}
PACKED = "packed.json"
SIGSTORE = "sigstore@4.5.1"
SIGNER = "recomp.team@gmail.com"
SIGNER_ISSUER = "https://accounts.google.com"
SLSA_PROVENANCE = "https://slsa.dev/provenance/v1"
NUGET_CONFIG = """<?xml version="1.0" encoding="utf-8"?>
<configuration>
  <packageSources>
    <clear />
    <add key="nuget.org" value="https://api.nuget.org/v3/index.json" />
  </packageSources>
</configuration>
"""


def release_notes(version: str, root: Path = ROOT) -> str:
    """The `## <version>` section of CHANGELOG.md, without its heading."""
    text = (root / "CHANGELOG.md").read_text(encoding="utf-8").replace("\r\n", "\n")
    match = re.search(rf"^## {re.escape(version)}\n(.*?)(?=^## |\Z)", text, re.MULTILINE | re.DOTALL)
    if not match or not match.group(1).strip():
        raise SystemExit(f"CHANGELOG.md has no section for {version}: add `## {version}` with its changes first")
    return match.group(1).strip() + "\n"


HEADING = re.compile(r"^ {0,3}#{1,6}[ \t]+(.+?)(?:[ \t]+#+)?[ \t]*$")
HEADING_LINK = re.compile(r"\]\(#(?:user-content-)?([^)\s]+)")
REFERENCE_LINK = re.compile(r"^ {0,3}\[[^\]]+\]:[ \t]*#")
ANCHOR = re.compile(r'^<a id="([^"]+)"></a>$')
FENCE = re.compile(r"^ {0,3}(`{3,}|~{3,})")
INSTALL_ANCHOR = "install"


def heading_slug(heading: str) -> str:
    """The id GitHub gives a heading elsewhere: its words in lower case without punctuation, joined by hyphens."""
    return re.sub(r"[^\w\- ]", "", heading.strip().lower()).replace(" ", "-")


def outside_fences(text: str) -> str:
    """Mask fenced examples without changing the offsets of release sections."""
    fence = ""
    lines = []
    for line in text.split("\n"):
        mark = FENCE.match(line)
        lines.append(" " * len(line) if fence or mark else line)
        if mark and not fence:
            fence = mark[1]
        elif mark and mark[1].startswith(fence) and not line[mark.end() :].strip():
            fence = ""
    return "\n".join(lines)


def with_anchors(text: str) -> str:
    """`text` whose links to its own headings work on a release page, which gives headings no ids: each linked
    heading gets an `<a id>` on the line before it, which GitHub prefixes with `user-content-`, and the links name
    that. An anchor already in the text is kept, so a heading reworded after its anchor still has it. Fenced code is
    left alone, `#install` is the section the packager adds, and a link it cannot tie to a heading stops the
    release."""
    lines = text.split("\n")
    shown = outside_fences(text).split("\n")
    if any(REFERENCE_LINK.match(line) for line in shown):
        raise SystemExit("The release text links to a heading by reference: write it as [text](#heading)")
    wanted = {slug for line in shown for slug in HEADING_LINK.findall(line)}
    anchored = {INSTALL_ANCHOR} | {match.group(1) for line in shown if (match := ANCHOR.match(line))}
    out = []
    for line, words in zip(lines, shown, strict=True):
        heading = HEADING.match(words)
        if heading and (slug := heading_slug(heading.group(1))) in wanted - anchored:
            out.append(f'<a id="{slug}"></a>')
            anchored.add(slug)
        out.append(HEADING_LINK.sub(r"](#user-content-\1", line) if words == line else line)
    if missing := sorted(wanted - anchored):
        raise SystemExit(f"The release text links to headings it does not have: {', '.join(missing)}")
    return "\n".join(out)


def release_text(version: str, root: Path = ROOT) -> str:
    """The GitHub release's text above Install: release/notes/<version>.md when it is written, else the
    version's section of CHANGELOG.md, with anchors for its links to its own headings."""
    page = root / "release" / "notes" / f"{version}.md"
    if not page.is_file():
        return with_anchors(release_notes(version, root))
    text = page.read_text(encoding="utf-8").replace("\r\n", "\n").strip()
    if not text:
        raise SystemExit(f"{page.name} is empty: write the release's text or remove the file")
    if re.search(r"^ {0,3}#{1,2}[ \t]+Install(?:[ \t]+#*)?[ \t]*$", outside_fences(text), re.MULTILINE | re.IGNORECASE):
        raise SystemExit(f"{page.name} has an Install heading of its own: the packager writes that section")
    return with_anchors(text) + "\n"


def published_names(channel: str, players: list[str], packed: tuple[str, ...], signed: list[str]) -> set[str]:
    """The files a release carries: the players' files, the update feed, its packages and the players' signatures.
    The Windows payload manifest is signed with the players' files. Velopack's assets list and its legacy RELEASES
    file stay out: no updater reads them."""
    return {*players, f"releases.{channel}.json", *packed, *signed}


ATTACHMENT = r"https://github\.com/user-attachments/assets/[0-9a-f-]{36}"
DOWNLOAD_BANNER = rf'<a id="download"></a><img src="{ATTACHMENT}" alt="Download" width="100%">'
INSTALL_BANNER = rf'<a id="{INSTALL_ANCHOR}"></a><img src="{ATTACHMENT}" alt="Install" width="100%">'
INSTALL = f'<a id="{INSTALL_ANCHOR}"></a>\n## Install\n'


def valid_score(value: object) -> bool:
    if not isinstance(value, str) or not re.fullmatch(r"(0|[1-9]\d*)/[1-9]\d*", value):
        return False
    flagged, total = map(int, value.split("/"))
    return flagged <= total


def download_badges(
    body: str, version: str, digests: dict[str, str], root: Path = ROOT, *, scores: dict[str, str] | None = None
) -> str:
    """Add hash-specific reports to the handwritten Download table."""
    prose = outside_fences(body)
    table = re.search(
        rf"^ {{0,3}}(?:##[ \t]+Download|{DOWNLOAD_BANNER})[ \t]*\n+(?:### Windows[^\n]*\n+)?((?:\|[^\n]*\|\n?)+)"
        r"(?:\n+### Linux[^\n]*\n+((?:\|[^\n]*\|\n?)+))?",
        prose,
        re.MULTILINE,
    )
    names = [name for platform in PLATFORMS.values() for name in platform.player_files]
    if not table and set(names) <= digests.keys():
        if re.search(r'^ {0,3}(?:##[ \t]+Download\b|<a id="download"></a><img )', prose, re.MULTILINE | re.IGNORECASE):
            raise SystemExit("Expected a Download table for the four release files")
        labels = ("Installer", "Portable ZIP", "AppImage", "Portable tar.gz")
        rows = [
            f"| {label} | [{label}]({REPOSITORY}/releases/download/{version}/{name}) |"
            for name, label in zip(names, labels, strict=True)
        ]
        body = "## Download\n\n| System | File |\n| --- | --- |\n" + "\n".join(rows) + "\n\n" + body
        return download_badges(body, version, digests, root, scores=scores)
    if not table:
        return body
    if table.end() < len(body) and body[table.end()] != "\n":
        raise SystemExit("Separate the Download table from the next paragraph with a blank line")
    snapshot = root / "release" / "notes" / f"{version}.virustotal.json"
    if scores is None:
        scores = json.loads(snapshot.read_text(encoding="utf-8")) if snapshot.is_file() else {}
    rows = []
    for group in table.groups():
        if not group:
            continue
        lines = group.splitlines()
        if len(lines) < 3 or not re.fullmatch(r"\|(?:[ \t]*:?-+:?[ \t]*\|){2,4}", lines[1]):
            raise SystemExit("Invalid Download table separator")
        if any(r"\|" in line or line.count("|") != lines[1].count("|") for line in lines):
            raise SystemExit("Inconsistent Download table columns")
        rows.extend(lines[2:])
    if len(rows) != len(names):
        raise SystemExit("Expected four rows in the release Download table")
    result = [table[0].split("\n", 1)[0].strip()]
    headings = {
        PLATFORMS["windows"].player_files[0]: "### Windows 10 or 11 x64",
        PLATFORMS["linux"].player_files[0]: "### Linux x64 (glibc 2.35 or newer)",
    }
    for row, name in zip(rows, names, strict=True):
        if name in headings:
            result.extend(["", headings[name], "", "| ⬇️ Download | 🛡️ VirusTotal |", "| --- | :---: |"])
        cells = row[1:-1].split("|")
        if len(cells) < 2:
            raise SystemExit(f"Missing download column for {name}")
        download = cells[0] if table[2] else cells[1]
        link = re.match(r"\s*\[([^\[\]`]+)\]\(([^)]+)\)", download)
        if not link or not link[1].strip() or link[2] != f"{REPOSITORY}/releases/download/{version}/{name}":
            raise SystemExit(f"Expected a download link to {version}/{name}")
        digest = digests.get(name, "")
        if not re.fullmatch(r"[a-f0-9]{64}", digest):
            raise SystemExit(f"Missing SHA-256 for {name}")
        score = "Report"
        color = "blue"
        if digest in scores:
            score = scores[digest]
            if not valid_score(score):
                raise SystemExit(f"Invalid VirusTotal score for {name}")
            color = "brightgreen" if score.startswith("0/") else "orange"
        badge = f"https://img.shields.io/badge/-{score.replace('/', '%2F')}-{color}"
        report = f"https://www.virustotal.com/gui/file/{digest}/detection"
        result.append(
            f"|{download}| [![VirusTotal {score}]"
            f"({badge}?style=flat-square&logo=virustotal&logoColor=white)]({report}) |"
        )
    return body[: table.start()] + "\n".join(result) + "\n" + body[table.end() :]


def release_body(text: str) -> str:
    """What Windows publishes: the release's text, then how to install it on Windows."""
    prose = outside_fences(text)
    count = sum(line.startswith(f'<a id="{INSTALL_ANCHOR}"></a><img ') for line in prose.splitlines())
    if not count:
        text += "\n" + INSTALL
    elif count != 1 or not re.fullmatch(INSTALL_BANNER, prose.rstrip("\n").rsplit("\n", 1)[-1]):
        raise SystemExit("Use a single Install banner on the last line of the release notes")
    return text + "\nYour own Disruptor (USA, SLUS-00224) disc image is needed\n\n" + PLATFORMS["windows"].install


def with_install(body: str, platform: Platform) -> str:
    """`body` with `platform`'s install lines at the end of its Install section, the last one, and only once."""
    prose = outside_fences(body)
    heading = re.search(rf"\n(?:## Install|{INSTALL_BANNER})\n", prose)
    if not heading:
        raise SystemExit(f"The release text has no Install section for the {platform.name} lines")
    if any(line.startswith("## ") for line in prose[heading.end() :].splitlines()):
        raise SystemExit(f"The release text has a section after Install, where the {platform.name} lines would land")
    return body if platform.install in prose[heading.end() :] else body.rstrip("\n") + "\n\n" + platform.install


def finish_install(body: str, platform: Platform, *, draft: bool = True) -> str:
    """Keep an existing footer on retries. Only drafts pick up a new local version."""
    start, end = "<!-- disruptor-footer -->", "<!-- /disruptor-footer -->"
    content, marker, block = body.partition(start)
    footer = ""
    if marker:
        footer, closing, tail = block.partition(end)
        if not closing or tail.strip() or start in footer or end in content:
            raise SystemExit("Invalid release footer markers")
        footer = footer.strip()
    elif end in body:
        raise SystemExit("Missing release footer start")
    page = ROOT / "release" / "notes" / "footer.md"
    if draft and page.is_file():
        footer = page.read_text(encoding="utf-8").strip()
    else:
        installed = with_install(content, platform)
        if not marker:
            return installed
        if installed != content:
            installed = installed.rstrip("\n") + "\n\n"
        return installed + marker + block
    if not footer.startswith("---\n") or start in footer or end in footer:
        raise SystemExit("Start release/notes/footer.md with a horizontal rule followed by the footer")
    installed = with_install(content.rstrip("\n") + "\n", platform)
    return installed.rstrip("\n") + f"\n\n{start}\n\n{footer}\n\n{end}\n"


def create_command(version: str, repository: str, commit: str, body: Path, uploads: list[str]) -> list[str]:
    """The release Windows makes at `commit`: a draft, not a pre-release. GitHub tags the commit when it is published."""
    return [
        "gh",
        "release",
        "create",
        version,
        "--repo",
        repository,
        "--target",
        commit,
        "--draft",
        "--title",
        version.removeprefix("v"),
        "--notes-file",
        str(body),
        *uploads,
    ]


def finish_command(version: str, repository: str, body: Path, draft: bool) -> list[str]:
    """Linux's edit of the release text. A draft is published with it as a regular release and the latest, a release
    already published keeps its place."""
    publish = ["--draft=false", "--latest"] if draft else []
    return ["gh", "release", "edit", version, "--repo", repository, "--notes-file", str(body), *publish]


def now() -> str:
    """The time of now as RFC 3339 in UTC."""
    return datetime.datetime.now(datetime.UTC).strftime("%Y-%m-%dT%H:%M:%SZ")


def provenance(version: str, commit: str, started: str) -> dict:
    """An SLSA v1 provenance predicate for a build by this script from `commit` on the releasing machine."""
    builder = f"{REPOSITORY}/blob/{commit}/tools/package_release.py"
    return {
        "buildDefinition": {
            "buildType": builder,
            "externalParameters": {"repository": REPOSITORY, "version": version},
            "resolvedDependencies": [{"uri": f"git+{REPOSITORY}@refs/tags/{version}", "digest": {"gitCommit": commit}}],
        },
        "runDetails": {"builder": {"id": builder}, "metadata": {"startedOn": started, "finishedOn": now()}},
    }


def check_attestation(bundle: Path, version: str, commit: str, name: str) -> None:
    try:
        envelope = json.loads(bundle.read_bytes())["dsseEnvelope"]
        statement = json.loads(base64.b64decode(envelope["payload"], validate=True))
        subjects = statement["subject"]
        definition = statement["predicate"]["buildDefinition"]
        source = {"uri": f"git+{REPOSITORY}@refs/tags/{version}", "digest": {"gitCommit": commit}}
        builder = f"{REPOSITORY}/blob/{commit}/tools/package_release.py"
        matches = (
            statement["_type"] == "https://in-toto.io/Statement/v1"
            and statement["predicateType"] == SLSA_PROVENANCE
            and len(subjects) == 1
            and subjects[0]["name"] == name
            and definition["externalParameters"] == {"repository": REPOSITORY, "version": version}
            and definition["resolvedDependencies"] == [source]
            and definition["buildType"] == builder
            and statement["predicate"]["runDetails"]["builder"]["id"] == builder
        )
    except (ValueError, TypeError, KeyError, IndexError) as error:
        raise SystemExit(f"Invalid release provenance in {bundle.name}: {error}") from error
    if not matches:
        raise SystemExit(f"{bundle.name} does not attest {name} in {version} from {commit}")


def verify_signed_file(file: Path | str, bundle: Path, version: str, commit: str, name: str) -> None:
    if not bundle.is_file():
        raise SystemExit(f"Sigstore left no {bundle.name}")
    checked = subprocess.run(
        ["uvx", SIGSTORE, "verify", "identity", "--cert-identity", SIGNER, "--cert-oidc-issuer", SIGNER_ISSUER]
        + ["--bundle", str(bundle), str(file)],
        capture_output=True,
        text=True,
        check=False,
    )
    if checked.returncode != 0:
        raise SystemExit(f"{bundle.name} is not signed by {SIGNER}: sign in with that account\n{checked.stderr}")
    check_attestation(bundle, version, commit, name)


def provenance_statements(bundles: list[Path]) -> str:
    return "".join(
        json.dumps(json.loads(bundle.read_text(encoding="utf-8"))["dsseEnvelope"], separators=(",", ":")) + "\n"
        for bundle in bundles
    )


def sign(work: Path, files: list[Path], version: str, commit: str, started: str, channel: str) -> list[Path]:
    """Attests `files` with Sigstore, checks each bundle names the organisation, and returns the bundles and the
    provenance lines that go with the release."""
    predicate = work / "provenance.json"
    predicate.write_text(json.dumps(provenance(version, commit, started), indent=2), encoding="utf-8")
    subprocess.run(
        ["uvx", SIGSTORE, "attest", "--overwrite", "--predicate", str(predicate), "--predicate-type", SLSA_PROVENANCE]
        + [str(file) for file in files],
        check=True,
    )
    bundles = [file.with_name(f"{file.name}.sigstore.json") for file in files]
    for file, bundle in zip(files, bundles, strict=True):
        verify_signed_file(file, bundle, version, commit, file.name)
    statements = work / "packages" / f"{PACKAGE_ID}-{channel}.intoto.jsonl"
    statements.write_text(provenance_statements(bundles), encoding="utf-8")
    return [*bundles, statements]


def source_commit() -> str:
    """The commit the checkout stands on."""
    return subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()


def checkout_changed() -> bool:
    """Whether tracked files differ from the commit the checkout stands on."""
    return bool(
        subprocess.check_output(["git", "status", "--porcelain", "--untracked-files=no"], cwd=ROOT, text=True).strip()
    )


def build_is_clean(build: Path) -> bool:
    """Stops unless the build's SOURCE_COMMIT names the checkout's commit, and says whether neither the build nor the
    checkout carried uncommitted changes: only such a packing is published."""
    stamp = build / "SOURCE_COMMIT"
    if not stamp.is_file():
        raise SystemExit(f"{stamp} is missing: the build must say which commit it was made from")
    named, head = stamp.read_text(encoding="utf-8").strip(), source_commit()
    if named.removesuffix("-dirty") != head:
        raise SystemExit(f"{build} was built from {named}, not {head}")
    return named == head and not checkout_changed()


def package_digests(packages: Path) -> dict[str, str]:
    return {
        item.name: hashlib.sha256(item.read_bytes()).hexdigest()
        for item in sorted(packages.iterdir())
        if item.is_file()
    }


def windows_payload_manifest(
    archive_path: Path,
    record: dict,
    ci: dict | None,
    expected_manifest: bytes,
    *,
    source_pins: dict[str, str] | None = None,
    manifest_signing_tool: str | None = None,
) -> bytes:
    """Inventory the exact packed ZIP without extracting or executing it, including Velopack's own files."""
    packed = archive_path.read_bytes()
    digest = hashlib.sha256(packed).hexdigest()
    if archive_path.name != WINDOWS_PORTABLE or record["files"].get(archive_path.name) != digest:
        raise SystemExit(f"{archive_path.name} does not match the recorded packing")
    release_assets = {
        name: record["files"][name]
        for name in sorted(content_asset_names(record["version"], PLATFORMS["windows"]))
        if name in record["files"]
    }
    if not required_packed_files(record["version"], PLATFORMS["windows"]) <= release_assets.keys():
        raise SystemExit("The packing is missing Windows release assets")
    entries = {}
    seen = set()
    file_names = set()
    directory_names = set()
    try:
        with zipfile.ZipFile(io.BytesIO(packed)) as archive:
            for member in archive.infolist():
                directory = member.is_dir()
                name = member.filename.removesuffix("/") if directory else member.filename
                parts = name.split("/")
                canonical = name.casefold()
                parents = {"/".join(parts[:index]).casefold() for index in range(1, len(parts))}
                if (
                    member.filename != member.orig_filename
                    or any(not part or part.endswith((".", " ")) for part in parts)
                    or "\\" in name
                    or ":" in name
                    or any(ord(character) < 32 for character in name)
                    or canonical in seen
                    or bool(parents & file_names)
                    or (not directory and canonical in directory_names)
                ):
                    raise ValueError(f"Ambiguous ZIP entry: {name}")
                seen.add(canonical)
                directory_names.update(parents)
                if directory:
                    if member.file_size:
                        raise ValueError(f"ZIP directory contains data: {member.filename}")
                    directory_names.add(canonical)
                    continue
                file_names.add(canonical)
                content = archive.read(member)
                if len(content) != member.file_size:
                    raise ValueError(f"ZIP size does not match {name}")
                entries[name] = {"size_bytes": len(content), "sha256": hashlib.sha256(content).hexdigest()}
            embedded_bytes = archive.read("current/MANIFEST.json")
            if embedded_bytes != expected_manifest:
                raise ValueError("Embedded manifest differs from the staged program's manifest")
            embedded = json.loads(embedded_bytes)
            if not isinstance(embedded, dict) or not isinstance(embedded.get("files"), dict):
                raise TypeError("Invalid embedded manifest")
            if not embedded["files"]:
                raise ValueError("Empty embedded manifest")
            if (embedded.get("version"), embedded.get("source_commit")) != (record["version"], record["commit"]):
                raise ValueError("Embedded manifest names another release or commit")
            for name, expected in embedded["files"].items():
                entry = entries.get(f"current/{name}")
                if (
                    entry is None
                    or not isinstance(expected, str)
                    or not re.fullmatch(r"[0-9a-f]{64}", expected)
                    or entry["sha256"] != expected
                ):
                    raise ValueError(f"Embedded manifest does not match {name}")
    except (ValueError, TypeError, KeyError, RuntimeError, zipfile.BadZipFile) as error:
        raise SystemExit(f"Cannot inventory {archive_path.name}: {error}") from error
    manifest = {
        "schema": 1,
        "version": record["version"],
        "repository": REPOSITORY,
        "source_commit": record["commit"],
        "packaging_started_at": record.get("started"),
        "manifest_generated_at": now(),
        "archive": {"name": archive_path.name, "size_bytes": len(packed), "sha256": digest},
        "files": dict(sorted(entries.items())),
        "release_assets": release_assets,
        "tool_versions": record.get("tool_versions"),
        "source_tool_pins": source_pins if source_pins is not None else record.get("source_tool_pins"),
        "manifest_signing_tool": manifest_signing_tool,
        "ci_verification": ci,
    }
    return (json.dumps(manifest, indent=2) + "\n").encode()


def write_windows_payload_manifest(packages: Path, record: dict, ci: dict | None, expected_manifest: bytes) -> Path:
    destination = packages / WINDOWS_PAYLOAD_MANIFEST
    tool = subprocess.run(["uvx", SIGSTORE, "--version"], capture_output=True, text=True, check=True).stdout.strip()
    content = windows_payload_manifest(
        packages / WINDOWS_PORTABLE, record, ci, expected_manifest, manifest_signing_tool=tool
    )
    with tempfile.TemporaryDirectory(prefix=".payload-manifest-", dir=packages) as folder:
        staged = Path(folder) / destination.name
        staged.write_bytes(content)
        staged.replace(destination)
    return destination


def cmake_tool_versions(build: Path, cache_entries: dict[str, str]) -> dict[str, str | None]:
    parts = [cache_entries.get(f"CMAKE_CACHE_{part}_VERSION", "") for part in ("MAJOR", "MINOR", "PATCH")]
    version = ".".join(parts) if all(parts) else None
    results = {"cmake": version, "c_compiler": None, "cxx_compiler": None}
    if version is None:
        return results
    configurations = [
        directory
        for directory in (build / "CMakeFiles").glob(f"{version}*")
        if directory.name == version or directory.name.startswith(f"{version}-")
    ]
    if len(configurations) != 1:
        return results
    configuration = configurations[0]
    results["cmake"] = configuration.name
    for language in ("C", "CXX"):
        compiler = configuration / f"CMake{language}Compiler.cmake"
        if compiler.is_file():
            text = compiler.read_text(encoding="utf-8")
            identity = re.search(rf'set\(CMAKE_{language}_COMPILER_ID "([^"]+)"\)', text)
            number = re.search(rf'set\(CMAKE_{language}_COMPILER_VERSION "([^"]+)"\)', text)
            if identity and number:
                results[f"{language.lower()}_compiler"] = f"{identity[1]} {number[1]}"
    return results


def windows_tool_versions(build: Path, work: Path, cache_entries: dict[str, str]) -> dict[str, str | None]:
    return {
        **cmake_tool_versions(build, cache_entries),
        "python": sys.version.split()[0],
        "dotnet_sdk": subprocess.check_output(["dotnet", "--version"], cwd=work, text=True).strip(),
    }


def check_packed(work: Path, version: str, platform: Platform, commit: str) -> dict:
    """Stops unless `work` holds a packing of this version from a clean checkout of `commit`, its files unchanged."""
    record_path = work / PACKED
    if not record_path.is_file():
        raise SystemExit(f"{work} holds no packing: pack without --publish first")
    record = json.loads(record_path.read_text(encoding="utf-8"))
    if (record.get("version"), record.get("platform")) != (version, platform.name):
        raise SystemExit(f"{record_path} is a packing of {record.get('version')} for {record.get('platform')}")
    if record.get("commit") != commit or record.get("clean") is not True:
        raise SystemExit(
            f"{record_path} was packed from {record.get('commit')}"
            f"{'' if record.get('clean') is True else ' with uncommitted changes'}: build {commit} and pack again"
        )
    now_digests = package_digests(work / "packages")
    files = record.get("files") or {}
    if not required_packed_files(version, platform) <= files.keys() or any(
        now_digests.get(name) != digest for name, digest in files.items()
    ):
        raise SystemExit(f"{work / 'packages'} changed since it was packed: pack again")
    return record


def smoke_stamp(output: Path, version: str, platform: Platform) -> Path:
    """Where the smoke test's result goes, outside the work folder every packing makes again."""
    return output / version / f"{platform.name}.smoke.json"


def check_smoke(
    stamp: Path, version: str, platform: Platform, manifest: bytes, package_sha256: str, player_file: str = ""
) -> None:
    """Stops unless the smoke test passed this very player's file, with every check its system asks for."""
    player_file = player_file or SMOKE_FILES[platform.name]
    needed = REQUIRED_CHECKS[platform.name]
    if not stamp.is_file():
        raise SystemExit(
            f"No smoke test result at {stamp}: pack without --publish, run tools/release_smoke.py on {player_file}, "
            "then publish"
        )
    verdict = json.loads(stamp.read_text(encoding="utf-8"))
    if (verdict.get("version"), verdict.get("platform")) != (version, platform.name):
        raise SystemExit(f"{stamp} is the smoke test of {verdict.get('version')} for {verdict.get('platform')}")
    if (
        verdict.get("package_sha256") != package_sha256
        or verdict.get("manifest_sha256") != hashlib.sha256(manifest).hexdigest()
    ):
        raise SystemExit(f"{stamp} tested other files than this packing's: run the smoke test on it again")
    checks = {check.get("name"): check for check in verdict.get("checks", [])}
    missing = [name for name in needed if checks.get(name, {}).get("passed") is not True]
    start_seconds = checks.get("start", {}).get("seconds")
    if verdict.get("passed") is not True or missing:
        failed = [name for name, check in checks.items() if check.get("passed") is not True]
        raise SystemExit(f"The smoke test did not pass: failed {failed}, not passed {missing}")
    if not isinstance(start_seconds, (int, float)) or not math.isfinite(start_seconds) or start_seconds < MIN_SECONDS:
        raise SystemExit(f"The smoke test's start ran {start_seconds} s, not {MIN_SECONDS:.0f} or more")


def ci_passed(runs: list[dict]) -> bool:
    """Whether the newest of the build workflow's runs on a commit, reruns counted, finished green."""
    return successful_ci_run(runs) is not None


def successful_ci_run(runs: list[dict]) -> dict | None:
    newest = max(runs, key=lambda run: (run.get("databaseId") or 0, run.get("attempt") or 0), default=None)
    return (
        newest
        if newest is not None and newest.get("status") == "completed" and newest.get("conclusion") == "success"
        else None
    )


def check_ci(repository: str, commit: str) -> dict:
    """Stops unless the build workflow passed on the commit the release names."""
    shown = subprocess.run(
        [
            "gh",
            "run",
            "list",
            "--repo",
            repository,
            "--commit",
            commit,
            "--workflow",
            "build",
            "--json",
            "status,conclusion,databaseId,attempt,headSha",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    if shown.returncode != 0:
        raise SystemExit(f"Cannot read the CI runs of {commit}: {shown.stderr.strip()}")
    run = successful_ci_run(json.loads(shown.stdout))
    if run is None or run.get("headSha") != commit:
        raise SystemExit(f"The build workflow has not passed on {commit}: push it and wait for a green run")
    return {
        "scope": "source_commit_verification",
        "workflow": "build",
        "commit": run["headSha"],
        "run_id": run["databaseId"],
        "attempt": run["attempt"],
        "url": f"https://github.com/{repository}/actions/runs/{run['databaseId']}/attempts/{run['attempt']}",
        "conclusion": run["conclusion"],
    }


def remote_tag_commit(version: str) -> str | None:
    reference = f"refs/tags/{version}"
    peeled = f"{reference}^{{}}"
    shown = subprocess.run(
        ["git", "ls-remote", "--tags", REPOSITORY, reference, peeled],
        capture_output=True,
        text=True,
        check=True,
    )
    tags = {}
    for line in shown.stdout.splitlines():
        values = line.split()
        if len(values) != 2 or values[1] not in (reference, peeled) or values[1] in tags:
            raise SystemExit(f"Cannot determine the remote tag for {version}")
        tags[values[1]] = values[0]
    if not tags:
        return None
    if reference not in tags:
        raise SystemExit(f"Cannot determine the remote tag for {version}")
    return tags.get(peeled, tags[reference])


def check_executable(name: str, binary: bytes, platform: Platform) -> None:
    """Stops unless `binary` is an x64 program for `platform`."""
    if platform.name == "linux":
        if not binary.startswith(b"\x7fELF") or len(binary) < 20 or binary[4] != 2 or binary[18:20] != b"\x3e\x00":
            raise SystemExit(f"Expected an x64 Linux executable: {name}")
        return
    if len(binary) < 64 or not binary.startswith(b"MZ"):
        raise SystemExit(f"Expected a Windows executable: {name}")
    pe = struct.unpack_from("<I", binary, 0x3C)[0]
    if (
        pe + 6 > len(binary)
        or binary[pe : pe + 4] != b"PE\0\0"
        or struct.unpack_from("<H", binary, pe + 4)[0] != 0x8664
    ):
        raise SystemExit(f"Expected an x64 Windows executable: {name}")


def icon_png(size: int = 256) -> bytes:
    """The launcher icon's picture of `size` pixels, a PNG inside app.ico."""
    icon = (ROOT / "src/launcher/assets/app.ico").read_bytes()
    for entry in range(struct.unpack_from("<H", icon, 4)[0]):
        width, length, offset = icon[6 + 16 * entry] or 256, *struct.unpack_from("<II", icon, 6 + 16 * entry + 8)
        if width == size and icon[offset : offset + 4] == b"\x89PNG":
            return icon[offset : offset + length]
    raise SystemExit(f"app.ico has no {size} pixel PNG")


def lzma_license(build: Path) -> Path:
    """The LZMA licence of the libchdr the build fetched, whichever LZMA release that one bundles."""
    found = sorted((build / "_deps/psx_libchdr-src/deps").glob("lzma-*/LICENSE"))
    if len(found) != 1:
        raise SystemExit(f"Expected one LZMA licence in the build's libchdr, found {len(found)}")
    return found[0]


def bundled_mods(build: Path) -> dict[str, Path]:
    """The mod packages the framework stages beside the game, the game's own among them, by their installed place."""
    root = build / "mods/bundled"
    found = {
        f"mods/bundled/{path.relative_to(root).as_posix()}": path for path in sorted(root.rglob("*")) if path.is_file()
    }
    if "mods/bundled/disruptor.game/1.0.0/manifest.toml" not in found:
        raise SystemExit(f"{root} lacks the game's own package: without it the game's enhancements and fixes stay off")
    return found


def hd_codec_source_name(platform: Platform) -> str:
    return f"{PACKAGE_ID}-{platform.channel}-hd-codec-sources.tar"


def hd_codec_files(build: Path, platform: Platform) -> dict[str, Path]:
    """Only the separately built playback libraries and their notices may join the game package."""
    folder = build / "hd-codec"
    if not folder.exists():
        return {}
    binaries = (
        ("DisruptorMovieDecoder.dll", "avcodec-63.dll", "avformat-63.dll", "avutil-61.dll", "swscale-10.dll")
        if platform.name == "windows"
        else (
            "libDisruptorMovieDecoder.so",
            "libavcodec.so.63",
            "libavformat.so.63",
            "libavutil.so.61",
            "libswscale.so.10",
        )
    )
    names = (*binaries, "FFmpeg-LGPL-2.1.txt", "dav1d-LICENSE.txt", "SOURCES.txt")
    if not (build / "hd-codec-sources.tar").is_file():
        raise SystemExit("The HD decoder needs its corresponding source archive. Run tools/build_hd_codec.sh")
    if any(not (folder / name).is_file() for name in names):
        raise SystemExit(f"The {platform.name} HD decoder is incomplete")
    for name in binaries:
        check_executable(name, (folder / name).read_bytes(), platform)
    return {f"hd-codec/{name}": folder / name for name in names}


def payload_of(build: Path, version: str, zstd_license: Path, platform: Platform) -> dict[str, bytes]:
    """The program's files by their place in the installed folder."""
    game, launcher = (f"{name}{platform.executable_suffix}" for name in ("DisruptorRecompiled", "DisruptorLauncher"))
    files = {
        game: build / game,
        launcher: build / launcher,
        "game.toml": ROOT / "game.toml",
        "mouse-aim.ini": ROOT / "mouse-aim.ini",
        "keybinds.ini": ROOT / "config/keybinds-modern.ini",
        "GETTING_STARTED.md": ROOT / "docs/PLAYING.md",
        "CHANGELOG.md": ROOT / "CHANGELOG.md",
        "bios/openbios.bin": build / "bios/openbios.bin",
        "bios/OpenBIOS.LICENSE": build / "bios/OpenBIOS.LICENSE",
        "LICENSE.txt": ROOT / "LICENSE",
        "licenses/PSXRecomp-LICENSE.txt": ROOT / "licenses/PSXRecomp-LICENSE.txt",
        "licenses/Dear-ImGui-LICENSE.txt": ROOT / "licenses/Dear-ImGui-LICENSE.txt",
        "licenses/Velopack-LICENSE.txt": ROOT / "licenses/Velopack-LICENSE.txt",
        "licenses/Inter-LICENSE.txt": ROOT / "licenses/Inter-LICENSE.txt",
        "licenses/Lucide-LICENSE.txt": ROOT / "licenses/Lucide-LICENSE.txt",
        "licenses/FreeType-LICENSE.txt": ROOT / "licenses/FreeType-LICENSE.txt",
        "licenses/SDL-LICENSE.txt": build / "_deps/sdl3-src/LICENSE.txt",
        "licenses/SDL-hidapi-BSD-LICENSE.txt": build / "_deps/sdl3-src/src/hidapi/LICENSE-bsd.txt",
        "licenses/SDL-yuv2rgb-LICENSE.txt": build / "_deps/sdl3-src/src/video/yuv2rgb/LICENSE",
        "licenses/libwebp-COPYING.txt": build / "_deps/psx_libwebp-src/COPYING",
        "licenses/libwebp-PATENTS.txt": build / "_deps/psx_libwebp-src/PATENTS",
        "licenses/rcheevos-LICENSE.txt": build / "_deps/disruptor_rcheevos-src/LICENSE",
        "licenses/libchdr-LICENSE.txt": build / "_deps/psx_libchdr-src/LICENSE.txt",
        "licenses/LZMA-LICENSE.txt": lzma_license(build),
        "licenses/Zstd-LICENSE.txt": zstd_license,
        **bundled_mods(build),
        **hd_codec_files(build, platform),
    }
    payload = {name: path.read_bytes() for name, path in files.items()}
    if len(payload["bios/openbios.bin"]) != 524288:
        raise SystemExit("Expected the bundled 512 KiB OpenBIOS image")
    for name in (game, launcher):
        check_executable(name, payload[name], platform)

    chdr = build / "_deps/psx_libchdr-src"
    notices = set()
    for path in sorted(chdr.rglob("*")):
        if path.suffix not in {".c", ".h"}:
            continue
        for comment in re.findall(r"/\*.*?\*/", path.read_text(errors="replace"), re.DOTALL):
            if re.search(
                r"copyright|copyright-holders|permission is hereby|license:|Redistribution and use",
                comment,
                re.IGNORECASE,
            ):
                notices.add(comment)
    payload["licenses/libchdr-NOTICES.txt"] = (
        "Notices from libchdr and its bundled codecs:\n\n" + "\n\n".join(sorted(notices)) + "\n"
    ).encode("utf-8")
    payload["THIRD_PARTY_NOTICES.md"] = (
        b"# Third-party notices\n\n"
        b"PSXRecomp: copyright Matthew Stan; PolyForm Noncommercial 1.0.0.\n"
        b"Dear ImGui: copyright Omar Cornut and contributors; MIT.\n"
        b"Velopack: copyright Caelan Sayler and Velopack Ltd.; MIT.\n"
        b"Inter typeface: copyright The Inter Project Authors; SIL OFL 1.1.\n"
        b"Lucide icons: copyright Lucide Icons and Contributors; ISC.\n"
        b"FreeType: FreeType License. Portions of this software are copyright\n"
        b"(c) 2026 The FreeType Project (https://freetype.org). All rights reserved.\n"
        b"SDL: copyright Sam Lantinga and contributors; zlib, with bundled\n"
        b"hidapi and YUV conversion notices included.\n"
        b"libwebp: copyright Google Inc. BSD and patent grant included.\n"
        b"rcheevos: copyright RetroAchievements.org. MIT.\n"
        b"libchdr and its codecs: BSD/MIT/public-domain notices included.\n"
        b"Zstandard: copyright Meta Platforms, Inc. and affiliates; BSD.\n"
        b"OpenBIOS/PCSX-Redux and uC-sdk: see bios/OpenBIOS.LICENSE.\n\n"
        b"Earth sky: Blue Marble imagery courtesy of NASA Goddard Space Flight Center, "
        b"Reto Stockli and Robert Simmon. NASA media usage guidelines apply.\n\n"
        b"Full license texts are in licenses/ and bios/. Game assets are not\n"
        b"included; supply your own supported Disruptor disc image.\n"
    )
    if any(name.startswith("hd-codec/") for name in payload):
        payload["THIRD_PARTY_NOTICES.md"] += (
            "\nHD movies use FFmpeg (LGPL 2.1 or later) and dav1d (BSD-2-Clause). "
            "See hd-codec/ for the notices. The exact corresponding source is available as "
            f"{hd_codec_source_name(platform)} alongside this release.\n"
        ).encode()
    commit = source_commit()
    payload["VERSION.txt"] = f"{version}\nSource commit: {commit}\n".encode()
    payload["MANIFEST.json"] = (
        json.dumps(
            {
                "version": version,
                "source_commit": commit,
                "files": {name: hashlib.sha256(data).hexdigest() for name, data in sorted(payload.items())},
            },
            indent=2,
        ).encode()
        + b"\n"
    )
    return payload


def finalize_windows_portable(path: Path) -> str:
    """Use the real launcher as the portable entry while retaining Velopack's layout."""
    expected_root = {".portable", "Update.exe", WINDOWS_PORTABLE_STUB}
    required = {"current/MANIFEST.json", "current/sq.version", WINDOWS_PORTABLE_ENTRY}
    with zipfile.ZipFile(path) as archive:
        members = archive.namelist()
    root = [name for name in members if not name.startswith("current/")]
    if sorted(root) != sorted(expected_root) or not required.issubset(members):
        raise SystemExit(f"Unexpected Velopack layout in {path.name}")
    powershell = shutil.which("pwsh")
    if powershell is None:
        raise SystemExit("Windows portable packaging requires PowerShell 7 (pwsh)")

    # ZipArchive update mode keeps the other members' compressed data intact.
    script = """
$ErrorActionPreference = 'Stop'
if ($PSVersionTable.PSVersion.Major -lt 7) { throw 'Windows portable packaging requires PowerShell 7' }
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [System.IO.Compression.ZipFile]::Open($env:DISRUPTOR_PORTABLE_ZIP, [System.IO.Compression.ZipArchiveMode]::Update)
try {
    $zip.GetEntry($env:DISRUPTOR_PORTABLE_STUB).Delete()
} finally {
    $zip.Dispose()
}
$PSVersionTable.PSVersion.ToString()
"""
    with tempfile.TemporaryDirectory(dir=path.parent) as folder:
        candidate = Path(folder) / path.name
        shutil.copyfile(path, candidate)
        result = subprocess.run(
            [powershell, "-NoLogo", "-NoProfile", "-NonInteractive", "-Command", script],
            env=dict(
                os.environ,
                DISRUPTOR_PORTABLE_ZIP=str(candidate.resolve()),
                DISRUPTOR_PORTABLE_STUB=WINDOWS_PORTABLE_STUB,
            ),
            capture_output=True,
            text=True,
            check=False,
        )
        if result.returncode:
            raise SystemExit(f"Cannot finalize {path.name}: {result.stderr[-2000:]}")
        with zipfile.ZipFile(candidate) as archive:
            if archive.namelist() != [name for name in members if name != WINDOWS_PORTABLE_STUB]:
                raise SystemExit(f"Unexpected portable payload after finalizing {path.name}")
        candidate.replace(path)
    return result.stdout.strip()


def write_linux_archive(destination: Path, payload: dict[str, bytes]) -> None:
    """Pack the standalone Linux programs with their runtime files and portable data marker."""
    entries = payload | {".portable": b""}
    programs = {"DisruptorLauncher", "DisruptorRecompiled"}
    with tarfile.open(destination, "w:gz", compresslevel=6) as archive:
        for name, content in sorted(entries.items()):
            member = tarfile.TarInfo(f"{PACKAGE_ID}/{name}")
            member.size = len(content)
            member.mode = 0o755 if name in programs else 0o644
            archive.addfile(member, io.BytesIO(content))
    with tarfile.open(destination, "r:gz") as archive:
        for name, expected in sorted(entries.items()):
            member = archive.next()
            if member is None or member.name != f"{PACKAGE_ID}/{name}" or not member.isfile():
                raise SystemExit(f"Missing or unexpected member in Linux archive: {name}")
            stream = archive.extractfile(member)
            if stream is None or stream.read() != expected or member.mode != (0o755 if name in programs else 0o644):
                raise SystemExit(f"Invalid content or permissions in Linux archive: {name}")
        if archive.next() is not None:
            raise SystemExit("Unexpected files after the Linux archive payload")


def check_report_revision(commit: str, head: str) -> None:
    """Allow a signed draft to survive fixes confined to the reporting tools."""
    if not all(re.fullmatch("[0-9a-f]{40}", revision) for revision in (commit, head)):
        raise SystemExit("Expected full release and workflow commit IDs")
    if head == commit:
        return
    if subprocess.run(["git", "merge-base", "--is-ancestor", commit, head], cwd=ROOT, check=False).returncode:
        raise SystemExit("The draft is not an ancestor of the reporting workflow")
    allowed = {
        ".github/workflows/virustotal.yml",
        "tools/release_virustotal.py",
        "tools/package_release.py",
        "tests/contracts/test_release_text_contract.py",
    }
    changed = subprocess.check_output(
        ["git", "diff", "--no-renames", "--ignore-submodules=none", "--name-only", "-z", commit, head], cwd=ROOT
    )
    if set(changed.decode().split("\0")) - allowed - {""}:
        raise SystemExit("Files outside the reporting tools differ from the signed release")


def collect_reports(work: Path, repository: str, version: str, commit: str, digests: dict[str, str]) -> dict[str, str]:
    """Run the release workflow and keep its hash-keyed results for previews."""
    downloads = {name: digests[name] for system in PLATFORMS.values() for name in system.player_files}
    snapshot = ROOT / "release" / "notes" / f"{version}.virustotal.json"
    head = subprocess.check_output(["gh", "api", f"repos/{repository}/commits/main", "--jq", ".sha"], text=True).strip()
    if head != source_commit():
        raise SystemExit("The reporting tools must match main before scanning")
    check_report_revision(commit, head)
    dispatch = {
        "ref": "main",
        "return_run_details": True,
        "inputs": {"version": version, "digests": json.dumps(downloads), "revision": head},
    }
    endpoint = f"repos/{repository}/actions/workflows/virustotal.yml/dispatches"
    response = subprocess.check_output(
        ["gh", "api", endpoint, "--method", "POST", "--input", "-"], input=json.dumps(dispatch), encoding="utf-8"
    )
    run = str(int(json.loads(response)["workflow_run_id"]))
    print(f"VirusTotal reports: https://github.com/{repository}/actions/runs/{run}", flush=True)
    actual = subprocess.check_output(
        ["gh", "api", f"repos/{repository}/actions/runs/{run}", "--jq", ".head_sha"], text=True
    )
    if actual.strip() != head:
        raise SystemExit("The scanner workflow ran on a different revision")
    subprocess.run(["gh", "run", "watch", run, "--repo", repository, "--exit-status", "--interval", "15"], check=True)
    with tempfile.TemporaryDirectory(dir=work) as folder:
        subprocess.run(
            ["gh", "run", "download", run, "--repo", repository, "--name", "virustotal", "--dir", folder],
            check=True,
        )
        scores = json.loads((Path(folder) / "virustotal.json").read_text(encoding="utf-8"))
    if (
        not isinstance(scores, dict)
        or set(scores) != set(downloads.values())
        or not all(map(valid_score, scores.values()))
    ):
        raise SystemExit("Expected a valid VirusTotal result for every release hash")
    snapshot.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=snapshot.parent) as folder:
        candidate = Path(folder) / snapshot.name
        candidate.write_text(json.dumps(scores, indent=2) + "\n", encoding="utf-8")
        candidate.replace(snapshot)
    return scores


def add_to_release(
    work: Path,
    repository: str,
    version: str,
    commit: str,
    platform: Platform,
    uploads: list[str],
    linux_digests: dict[str, str],
    *,
    resume: bool = False,
) -> None:
    """Uploads `platform`'s files to the draft Windows made from the same commit, adds its install lines and
    publishes it."""
    shown = subprocess.run(
        ["gh", "release", "view", version, "--repo", repository, "--json", "body,targetCommitish,isDraft,assets"],
        capture_output=True,
        encoding="utf-8",
        check=False,
    )
    if shown.returncode != 0:
        raise SystemExit(f"{version} has no release yet: publish the Windows build first")
    release = json.loads(shown.stdout)
    if release["targetCommitish"] != commit:
        raise SystemExit(f"{version} was made from {release['targetCommitish']}, this build from {commit}")
    expected = verify_windows_draft(work, repository, version, commit, release["assets"]) | linux_digests
    if resume and not release["isDraft"]:
        raise SystemExit("Expected an unpublished draft")
    body = finish_install(release["body"].replace("\r\n", "\n"), platform, draft=release["isDraft"])
    scores = None
    if release["isDraft"]:
        download_badges(body, version, expected, scores={})
        remote = {asset["name"]: asset.get("digest") for asset in release["assets"]}
        if any(name not in expected or digest != f"sha256:{expected[name]}" for name, digest in remote.items()):
            raise SystemExit("The draft contains a different Linux asset. Check the original signed packing.")
        missing = [path for path in uploads if Path(path).name not in remote]
        if missing:
            if resume:
                raise SystemExit("The signed draft is missing Linux assets")
            verify_draft_assets(repository, version, commit, {name: expected[name] for name in remote})
            subprocess.run(["gh", "release", "upload", version, "--repo", repository, *missing], check=True)
        if all(name in expected for system in PLATFORMS.values() for name in system.player_files):
            if remote_tag_commit(version) not in (None, commit):
                raise SystemExit("The release tag points to another commit")
            verify_draft_assets(repository, version, commit, expected)
            scores = collect_reports(work, repository, version, commit, expected)
    body = download_badges(body, version, expected, scores=scores)
    (work / "body.md").write_text(body, encoding="utf-8", newline="\n")
    verify_draft_assets(repository, version, commit, expected, draft=release["isDraft"])
    tag_commit = remote_tag_commit(version)
    if tag_commit != commit and (tag_commit is not None or not release["isDraft"]):
        raise SystemExit(f"{version} does not point to the verified release commit {commit}")
    subprocess.run(finish_command(version, repository, work / "body.md", release["isDraft"]), check=True)


def vpk(work: Path, *arguments: str) -> subprocess.CompletedProcess[str]:
    """Runs the pinned Velopack packer through the .NET SDK's tool runner."""
    if arguments[:2] == ("[linux]", "pack"):
        with tempfile.TemporaryDirectory(dir=work) as folder:
            tool = Path(folder)
            subprocess.run(
                [
                    "dotnet",
                    "tool",
                    "install",
                    "vpk",
                    "--version",
                    VPK.split("@")[1],
                    "--tool-path",
                    str(tool),
                    "--configfile",
                    str(work / "nuget.config"),
                ],
                cwd=work,
                check=True,
            )
            (runtime,) = tool.rglob("appimagekit-runtime-x86_64")
            local = os.environ.get("DISRUPTOR_APPIMAGE_RUNTIME")
            if not local:
                raise SystemExit("Set DISRUPTOR_APPIMAGE_RUNTIME to the pinned runtime-x86_64 file")
            data = Path(local).read_bytes()
            if hashlib.sha256(data).hexdigest() != APPIMAGE_RUNTIME_SHA256:
                raise SystemExit("Unexpected AppImage runtime SHA-256. Supply the pinned DISRUPTOR_APPIMAGE_RUNTIME.")
            runtime.unlink()
            runtime.write_bytes(data)
            runtime.chmod(0o755)
            executable = tool / ("vpk.exe" if os.name == "nt" else "vpk")
            return subprocess.run([executable, *arguments], cwd=work, capture_output=True, text=True, check=False)
    command = [
        "dotnet",
        "dnx",
        VPK,
        "--yes",
        "--allow-roll-forward",
        "--configfile",
        str(work / "nuget.config"),
        "--",
        *arguments,
    ]
    return subprocess.run(command, cwd=work, capture_output=True, text=True, check=False)


def packed_names(version: str, platform: Platform) -> tuple[str, ...]:
    channel_part = "" if platform.channel == "win" else f"-{platform.channel}"
    return tuple(f"{PACKAGE_ID}-{version[1:]}{channel_part}-{kind}.nupkg" for kind in ("full", "delta"))


def required_packed_files(version: str, platform: Platform) -> set[str]:
    return {*platform.player_files, f"releases.{platform.channel}.json", packed_names(version, platform)[0]}


def content_asset_names(version: str, platform: Platform) -> set[str]:
    return published_names(
        platform.channel, [*platform.player_files, hd_codec_source_name(platform)], packed_names(version, platform), []
    )


def linux_asset_names(version: str) -> set[str]:
    platform = PLATFORMS["linux"]
    signed = [f"{name}.sigstore.json" for name in (*platform.player_files, hd_codec_source_name(platform))]
    return content_asset_names(version, platform) | {*signed, f"{PACKAGE_ID}-linux.intoto.jsonl"}


def upload_snapshot(
    platform: Platform,
    directory: Path,
    uploads: list[str],
    players: list[Path],
    expected: dict[str, str],
    version: str,
    commit: str,
) -> tuple[list[str], dict[str, str]]:
    paths = [directory / Path(upload).name for upload in uploads]
    for upload, destination in zip(uploads, paths, strict=True):
        shutil.copyfile(upload, destination)
    digests = package_digests(directory)
    if any(digests.get(name) != digest for name, digest in expected.items()):
        raise SystemExit("A release file changed before upload")
    bundles = [directory / f"{player.name}.sigstore.json" for player in players]
    for player, bundle in zip(players, bundles, strict=True):
        verify_signed_file(directory / player.name, bundle, version, commit, player.name)
    statements = directory / f"{PACKAGE_ID}-{platform.channel}.intoto.jsonl"
    if (
        statements.read_text(encoding="utf-8") != provenance_statements(bundles)
        or package_digests(directory) != digests
    ):
        raise SystemExit("The upload's provenance or bytes changed")
    return [str(path) for path in paths], digests


def verify_draft_assets(
    repository: str, version: str, commit: str, digests: dict[str, str], *, draft: bool = True
) -> None:
    response = subprocess.run(
        ["gh", "release", "view", version, "--repo", repository, "--json", "isDraft,targetCommitish,assets"],
        capture_output=True,
        text=True,
        check=True,
    )
    release = json.loads(response.stdout)
    remote = {asset["name"]: asset.get("digest") for asset in release["assets"]}
    extra = remote.keys() - digests.keys()
    if (
        release["isDraft"] is not draft
        or release.get("targetCommitish") != commit
        or len(remote) != len(release["assets"])
        or extra
        or any(remote.get(name) != f"sha256:{digest}" for name, digest in digests.items())
    ):
        raise SystemExit("The uploaded release does not match the verified snapshot. Do not publish it.")


def verify_windows_draft(work: Path, repository: str, version: str, commit: str, assets: list[dict]) -> dict[str, str]:
    """Verify the Windows release from its signed metadata and GitHub asset digests, without downloading binaries."""
    remote = {asset["name"]: asset for asset in assets}
    platform = PLATFORMS["windows"]
    subjects = [*platform.player_files]
    source = hd_codec_source_name(platform)
    if source in remote:
        subjects.append(source)
    subjects.append(WINDOWS_PAYLOAD_MANIFEST)
    bundle_names = [f"{name}.sigstore.json" for name in subjects]
    statements_name = f"{PACKAGE_ID}-win.intoto.jsonl"
    metadata_names = [WINDOWS_PAYLOAD_MANIFEST, *bundle_names, statements_name]
    if (
        len(remote) != len(assets)
        or not (set(metadata_names) | required_packed_files(version, platform)) <= remote.keys()
    ):
        raise SystemExit("The Windows draft lacks its required release files or signed payload manifest")
    with tempfile.TemporaryDirectory(prefix=".windows-evidence-", dir=work) as folder:
        directory = Path(folder)
        download = ["gh", "release", "download", version, "--repo", repository, "--dir", folder]
        for name in metadata_names:
            download += ["--pattern", name]
        subprocess.run(download, check=True)
        downloaded = package_digests(directory)
        if set(downloaded) != set(metadata_names) or any(
            remote[name].get("digest") != f"sha256:{digest}" for name, digest in downloaded.items()
        ):
            raise SystemExit("The Windows draft's downloaded metadata does not match GitHub")
        manifest_path = directory / WINDOWS_PAYLOAD_MANIFEST
        verify_signed_file(
            manifest_path,
            directory / f"{WINDOWS_PAYLOAD_MANIFEST}.sigstore.json",
            version,
            commit,
            WINDOWS_PAYLOAD_MANIFEST,
        )
        manifest = json.loads(manifest_path.read_bytes())
        if not isinstance(manifest, dict):
            raise TypeError("Invalid signed Windows payload manifest")
        content = manifest.get("release_assets", {})
        archive = manifest.get("archive", {})
        ci = manifest.get("ci_verification", {})
        if not all(isinstance(value, dict) for value in (content, archive, ci)):
            raise TypeError("Invalid signed Windows payload manifest metadata")
        if (
            manifest.get("schema") != 1
            or (manifest.get("repository"), manifest.get("version"), manifest.get("source_commit"))
            != (REPOSITORY, version, commit)
            or not required_packed_files(version, platform) <= content.keys() <= content_asset_names(version, platform)
            or not set(subjects[:-1]) <= content.keys()
            or any(
                not isinstance(digest, str) or not re.fullmatch(r"[0-9a-f]{64}", digest) for digest in content.values()
            )
            or archive.get("name") != WINDOWS_PORTABLE
            or archive.get("sha256") != content.get(WINDOWS_PORTABLE)
            or archive.get("size_bytes") != remote[WINDOWS_PORTABLE].get("size")
            or (ci.get("scope"), ci.get("commit"), ci.get("conclusion"))
            != ("source_commit_verification", commit, "success")
            or any(remote.get(name, {}).get("digest") != f"sha256:{digest}" for name, digest in content.items())
            or (remote.keys() - linux_asset_names(version)) != set(content) | set(metadata_names)
        ):
            raise SystemExit("The signed manifest does not describe this Windows draft")
        for name in subjects[:-1]:
            verify_signed_file(f"sha256:{content[name]}", directory / f"{name}.sigstore.json", version, commit, name)
        bundles = [directory / name for name in bundle_names]
        if (directory / statements_name).read_text(encoding="utf-8") != provenance_statements(
            bundles
        ) or package_digests(directory) != downloaded:
            raise SystemExit("The Windows draft's provenance statements differ from its verified bundles")
        return {**content, **downloaded}


def publish(
    work: Path,
    version: str,
    platform: Platform,
    stamp: Path,
    text: str,
    *,
    skip_smoke: bool = False,
    resume_signed: str | None = None,
) -> None:
    """Signs and uploads the packing in `work` once it is a clean packing of the checkout's commit, unchanged since,
    passed by the smoke test unless explicitly waived, and the build workflow passed on that commit."""
    if checkout_changed():
        raise SystemExit("The checkout has uncommitted changes: a release names its commit")
    commit = source_commit()
    if resume_signed is not None:
        if platform.name != "linux" or skip_smoke:
            raise SystemExit("Resuming a signed draft requires the final Linux step with smoke checks")
        check_report_revision(resume_signed, commit)
        commit = resume_signed
    record = check_packed(work, version, platform, commit)
    player_file = SMOKE_FILES[platform.name]
    if skip_smoke:
        print("Smoke test and update rehearsal skipped by request.")
    else:
        check_smoke(
            stamp,
            version,
            platform,
            (work / "program/MANIFEST.json").read_bytes(),
            record["files"].get(player_file, ""),
        )
        if platform.name == "linux":
            check_smoke(
                stamp.with_name("linux-tar.smoke.json"),
                version,
                platform,
                (work / "program/MANIFEST.json").read_bytes(),
                record["files"][LINUX_ARCHIVE],
                LINUX_ARCHIVE,
            )
    repository = REPOSITORY.removeprefix("https://github.com/")
    ci = check_ci(repository, commit)
    packages = work / "packages"
    players = [packages / name for name in platform.player_files]
    source_name = hd_codec_source_name(platform)
    if source_name in record["files"]:
        players.append(packages / source_name)
    generated = []
    if platform.name == "windows":
        generated.append(
            write_windows_payload_manifest(packages, record, ci, (work / "program/MANIFEST.json").read_bytes())
        )
        players.extend(generated)
    generated_digests = {item.name: hashlib.sha256(item.read_bytes()).hexdigest() for item in generated}
    signed = [packages / f"{item.name}.sigstore.json" for item in players]
    signed.append(packages / f"{PACKAGE_ID}-{platform.channel}.intoto.jsonl")
    if platform.name == "linux" and all(item.is_file() for item in signed):
        print("Reusing the Linux signatures for verification in the upload snapshot")
    elif resume_signed is not None:
        raise SystemExit("Resuming a draft requires all original signatures")
    else:
        if platform.name == "linux":
            prior = subprocess.run(
                ["gh", "release", "view", version, "--repo", repository, "--json", "isDraft,assets"],
                capture_output=True,
                encoding="utf-8",
                check=True,
            )
            release = json.loads(prior.stdout)
            if not release["isDraft"] or any(item["name"] in linux_asset_names(version) for item in release["assets"]):
                raise SystemExit("Restore the original signed Linux packing before retrying this release.")
        signed = sign(work, players, version, commit, record["started"], platform.channel)
    if generated:
        expected = {WINDOWS_PORTABLE: record["files"][WINDOWS_PORTABLE], **generated_digests}
        if any(
            hashlib.sha256((packages / name).read_bytes()).hexdigest() != digest for name, digest in expected.items()
        ):
            raise SystemExit("The Windows portable ZIP or its payload manifest changed while signing")
    print(f"Prepared signatures for {len(players)} files as {SIGNER}")
    ours = published_names(
        platform.channel,
        [item.name for item in players],
        packed_names(version, platform),
        [item.name for item in signed],
    )
    made_now = {item.name for item in [*generated, *signed]}
    uploads = [str(packages / name) for name in sorted(ours) if name in record["files"] or name in made_now]
    expected = record["files"] | generated_digests
    selected = {path.name: expected[path.name] for path in map(Path, uploads) if path.name in expected}
    if platform.name == "linux":
        with tempfile.TemporaryDirectory(prefix=".linux-upload-", dir=work) as folder:
            snapshot, digests = upload_snapshot(platform, Path(folder), uploads, players, selected, version, commit)
            add_to_release(
                work, repository, version, commit, platform, snapshot, digests, resume=resume_signed is not None
            )
        return
    (work / "body.md").write_text(release_body(text), encoding="utf-8", newline="\n")
    if remote_tag_commit(version) is not None:
        raise SystemExit(f"{version} is tagged on GitHub already: the release would not be this build's commit")
    existing = subprocess.run(
        ["gh", "release", "view", version, "--repo", repository], capture_output=True, text=True, check=False
    )
    if existing.returncode == 0:
        raise SystemExit(
            f"{version} has a release or a draft already: delete a draft left by a failed run with "
            f"`gh release delete {version} --repo {repository}`, then run again"
        )
    with tempfile.TemporaryDirectory(prefix=".windows-upload-", dir=work) as folder:
        snapshot, digests = upload_snapshot(platform, Path(folder), uploads, players, selected, version, commit)
        subprocess.run(create_command(version, repository, commit, work / "body.md", snapshot), check=True)
        verify_draft_assets(repository, version, commit, digests)


@contextmanager
def packing_directory(destination: Path) -> Iterator[Path]:
    """Build next to the destination and retain the previous packing if building or publication fails."""
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.is_symlink() or (destination.exists() and not destination.is_dir()):
        raise ValueError(f"Expected a packing directory at {destination}")
    with tempfile.TemporaryDirectory(prefix=f".{destination.name}-", dir=destination.parent) as scratch:
        staging = Path(scratch) / "new"
        staging.mkdir()
        yield staging
        previous = Path(scratch).with_name(Path(scratch).name + "-previous")
        try:
            destination.rename(previous)
        except FileNotFoundError:
            previous = None
        try:
            staging.rename(destination)
        except OSError:
            if previous is not None:
                try:
                    previous.rename(destination)
                except OSError as error:
                    raise RuntimeError(f"Could not restore the previous packing from {previous}") from error
            raise
        if previous is not None:
            shutil.rmtree(previous)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True)
    parser.add_argument("--build", type=Path, default=ROOT / "build")
    parser.add_argument("--output", type=Path, default=ROOT / "build/releases")
    parser.add_argument("--zstd-license", type=Path)
    parser.add_argument("--preview-notes", action="store_true", help="render local notes from both packed releases")
    parser.add_argument("--platform", choices=sorted(PLATFORMS), default="windows", help="the system the build is for")
    parser.add_argument(
        "--no-delta", action="store_true", help="do not fetch the previous release to build a delta package"
    )
    parser.add_argument("--publish", action="store_true", help="create the GitHub release and upload the packages")
    parser.add_argument("--resume-signed", metavar="SHA", help="finish a fully uploaded draft after a reporting fix")
    parser.add_argument("--sign", action="store_true", help="sign the packages without publishing them")
    parser.add_argument(
        "--skip-smoke", action="store_true", help="explicitly waive the smoke test and update rehearsal"
    )
    args = parser.parse_args()
    if args.resume_signed is not None and (not args.publish or args.sign):
        parser.error("--resume-signed requires --publish without --sign")
    if not re.fullmatch(r"v\d+\.\d+\.\d+(?:-[A-Za-z0-9.]+)?", args.version):
        parser.error("version must be a release tag such as v0.3.1")
    if args.preview_notes:
        if args.publish or args.sign:
            parser.error("preview requires a separate run from signing or publishing")
        destination = args.output.resolve() / args.version
        digests = {}
        for system in PLATFORMS.values():
            directory = destination / system.name
            record = json.loads((directory / PACKED).read_text(encoding="utf-8"))
            for name in system.player_files:
                digest = hashlib.sha256((directory / "packages" / name).read_bytes()).hexdigest()
                if record["version"] != args.version or record["files"].get(name) != digest:
                    raise SystemExit(f"Unexpected version or SHA-256 for {name}")
                digests[name] = digest
        body = finish_install(release_body(release_text(args.version)), PLATFORMS["linux"])
        preview = destination / "preview.md"
        preview.write_text(download_badges(body, args.version, digests), encoding="utf-8", newline="\n")
        print(preview)
        return
    if not args.publish and args.zstd_license is None:
        parser.error("--zstd-license is required to pack")
    platform = PLATFORMS[args.platform]
    work = (args.output / args.version).resolve() / platform.name
    stamp = smoke_stamp(args.output.resolve(), args.version, platform)
    if args.publish:
        publish(
            work,
            args.version,
            platform,
            stamp,
            release_text(args.version),
            skip_smoke=args.skip_smoke,
            resume_signed=args.resume_signed,
        )
        return

    build = args.build.resolve()
    cache = (build / "CMakeCache.txt").read_text()
    cache_entries = {
        line.split(":", 1)[0]: line.split("=", 1)[1]
        for line in cache.splitlines()
        if not line.startswith(("#", "//")) and ":" in line and "=" in line
    }
    for name, value in {
        "CMAKE_BUILD_TYPE": "Release",
        "PSX_DEBUG_TOOLS": "OFF",
        "DISRUPTOR_DEV_TOOLS": "OFF",
        "PSX_GAME_VERSION": args.version[1:],
    }.items():
        if cache_entries.get(name) != value:
            raise SystemExit(f"Release build setting missing: {name}={value}")
    notes = release_notes(args.version)
    release_text(args.version)
    if shutil.which("dotnet") is None:
        raise SystemExit("Velopack packs with the .NET SDK: install it, then run again")
    clean = build_is_clean(build)
    if args.sign and not clean:
        raise SystemExit("The build or the checkout has uncommitted changes: commit them, build again, then sign")

    check_release_inputs()
    with packing_directory(work) as staging:
        build_packing(staging, args, build, platform, notes, clean, cache_entries)
    packages = work / "packages"
    print(f"Packaged into {packages}")
    show_next_steps(args, platform, packages, stamp)
    if not clean:
        print("Packed from uncommitted changes: this packing can be tested but not published")


def build_packing(
    work: Path,
    args: argparse.Namespace,
    build: Path,
    platform: Platform,
    notes: str,
    clean: bool,
    cache_entries: dict[str, str],
) -> None:
    started = now()
    stage, packages = work / "program", work / "packages"
    stage.mkdir(parents=True)
    packages.mkdir()
    payload = payload_of(build, args.version, args.zstd_license, platform)
    if any(name.startswith("hd-codec/") for name in payload):
        shutil.copyfile(build / "hd-codec-sources.tar", packages / hd_codec_source_name(platform))
    if carrying := [name for name, data in payload.items() if b"Start a mission" in data]:
        raise SystemExit(f"Developer tools in the release: {carrying}")
    for name, data in payload.items():
        (stage / name).parent.mkdir(parents=True, exist_ok=True)
        (stage / name).write_bytes(data)
    (work / "nuget.config").write_text(NUGET_CONFIG, encoding="utf-8")
    (work / "notes.md").write_text(notes, encoding="utf-8")

    directive = ["[linux]"] if platform.name == "linux" else []
    if not args.no_delta:
        fetching = vpk(
            work,
            *directive,
            "download",
            "github",
            "--repoUrl",
            REPOSITORY,
            "--pre",
            "--channel",
            platform.channel,
            "--outputDir",
            str(packages),
        )
        if fetching.returncode != 0:
            raise SystemExit(f"Fetching the previous release failed, --no-delta skips it:\n{fetching.stderr[-2000:]}")
        fetched = any(packages.glob("*-full.nupkg"))
        print(
            "Previous release fetched for a delta package."
            if fetched
            else "No previous Velopack release: no delta package."
        )
    if platform.name == "linux":
        (work / "app.png").write_bytes(icon_png())
        system = ["--mainExe", "DisruptorLauncher", "--icon", str(work / "app.png"), "--runtime", "linux-x64"]
        system += ["--categories", "Game"]
    else:
        system = ["--mainExe", "DisruptorLauncher.exe", "--icon", str(ROOT / "src/launcher/assets/app.ico")]
        for name, binary in payload.items():
            if name.lower().endswith((".exe", ".dll")) and re.search(
                rb"(?:msvcp|vcruntime|concrt)140[\w]*\.dll\x00", binary, re.IGNORECASE
            ):
                raise SystemExit(f"{name} references the dynamic MSVC runtime. Check the release build settings.")
    packed = vpk(
        work,
        *directive,
        "pack",
        "--packId",
        PACKAGE_ID,
        "--packVersion",
        args.version[1:],
        "--packDir",
        str(stage),
        *system,
        "--packTitle",
        "Disruptor Recompiled",
        "--packAuthors",
        "Solganis",
        "--releaseNotes",
        str(work / "notes.md"),
        "--outputDir",
        str(packages),
    )
    if packed.returncode != 0:
        raise SystemExit(f"vpk pack failed:\n{packed.stdout[-3000:]}\n{packed.stderr[-3000:]}")
    portable_powershell = None
    if platform.name == "linux":
        image = (packages / platform.player_files[0]).read_bytes()
        with zipfile.ZipFile(packages / packed_names(args.version, platform)[0]) as bundle:
            images = [item for item in bundle.infolist() if item.filename.endswith(".AppImage")]
            if len(images) != 1 or bundle.read(images[0]) != image:
                raise SystemExit("The AppImage in the update package differs from the standalone download")
        write_linux_archive(packages / LINUX_ARCHIVE, payload)
    else:
        portable_powershell = finalize_windows_portable(packages / WINDOWS_PORTABLE)
    players = [packages / name for name in platform.player_files]
    digests = {}
    for player_file in players:
        if not player_file.is_file():
            raise SystemExit(f"vpk pack left no {player_file.name}")
        digests[player_file.name] = hashlib.sha256(player_file.read_bytes()).hexdigest()
    print(f"Packaged {len(payload)} files")
    for item in sorted(packages.iterdir()):
        print(f"{item.stat().st_size:>12,}  {item.name}")
    for name, digest in digests.items():
        print(f"{name} SHA-256: {digest}")
    commit = json.loads(payload["MANIFEST.json"])["source_commit"]
    record = {"version": args.version, "platform": platform.name, "commit": commit, "clean": clean}
    record |= {"started": started, "files": package_digests(packages)}
    if platform.name == "windows":
        record["tool_versions"] = windows_tool_versions(build, work, cache_entries) | {
            "powershell": portable_powershell
        }
        record["source_tool_pins"] = {
            "velopack": VPK.removeprefix("vpk@"),
            "sigstore": SIGSTORE.removeprefix("sigstore@"),
        }
    (work / PACKED).write_text(json.dumps(record, indent=2) + "\n", encoding="utf-8")
    if args.sign:
        if platform.name == "windows":
            players.append(write_windows_payload_manifest(packages, record, None, payload["MANIFEST.json"]))
        sign(work, players, args.version, commit, started, platform.channel)
        print(f"Signed {len(players)} files as {SIGNER}")


def show_next_steps(args: argparse.Namespace, platform: Platform, packages: Path, stamp: Path) -> None:
    if args.skip_smoke:
        print("Smoke test and update rehearsal skipped by request.")
    else:
        smoked = packages / SMOKE_FILES[platform.name]
        capsule = " --capsule <capsule recorded on this build>" if "capsule" in REQUIRED_CHECKS[platform.name] else ""
        where = "" if platform.name == "windows" else " (inside the Linux build's system, with its own paths)"
        print(
            f"Smoke test{where}: python tools/release_smoke.py --version {args.version} --platform {platform.name} "
            f"--package {smoked} --disc <cue>{capsule} --stamp {stamp}"
        )
        print(
            f"Update rehearsal: <installed copy>/DisruptorLauncher{platform.executable_suffix} --updates-from {packages}"
        )
        if platform.name == "linux":
            print(
                f"Tarball smoke test: python tools/release_smoke.py --version {args.version} --platform linux "
                f"--package {packages / LINUX_ARCHIVE} --disc <cue> --stamp {stamp.with_name('linux-tar.smoke.json')}"
            )


if __name__ == "__main__":
    main()
