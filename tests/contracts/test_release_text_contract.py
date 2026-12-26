#!/usr/bin/env python3
"""Test of the packager's GitHub release: its text, the written page or the changelog section, and its files."""

import ast
import base64
import hashlib
import importlib
import json
import subprocess
import sys
import tempfile
import zipfile
from fractions import Fraction
from pathlib import Path
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
CHANGELOG = (
    "# Changelog\n\n## v0.2.0-alpha.1\n\n### Changes\n\n- One\n\n"
    "## v0.1.0-alpha.5\n\nReleased on 2026-10-13.\n\n- Two\n"
)


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def refused(call) -> bool:
    try:
        call()
    except SystemExit:
        return True
    return False


sys.path.insert(0, str(ROOT / "tools"))
hd_movie_manifest = importlib.import_module("hd_movie_manifest")
require(
    [hd_movie_manifest.frame_tick(index, 30, Fraction(1, 75)) for index in range(6)] == [0, 3, 5, 8, 10, 13],
    "the authoring tool follows the decoder's nearest-tick, half-up CFR convention",
)
require(
    hd_movie_manifest.frame_time_base_valid(30, Fraction(1, 75))
    and not hd_movie_manifest.frame_time_base_valid(30, Fraction(1, 20)),
    "a time base must distinguish every native frame",
)
package_release = importlib.import_module("package_release")
release_virustotal = importlib.import_module("release_virustotal")

with patch.object(subprocess, "run") as git_run, patch.object(subprocess, "check_output") as git_files:
    source, workflow = "a" * 40, "b" * 40
    git_run.return_value.returncode = 0
    git_files.return_value = b"tools/release_virustotal.py\0"
    package_release.check_report_revision(source, workflow)
    git_files.return_value += b"src/game/host.cpp\0"
    require(
        refused(lambda: package_release.check_report_revision(source, workflow)), "game changes require a new build"
    )
    git_files.return_value = b""
    git_run.return_value.returncode = 1
    require(
        refused(lambda: package_release.check_report_revision(source, workflow)), "reject unrelated release history"
    )


with (
    patch.object(package_release, "source_commit", return_value=workflow),
    patch.object(subprocess, "check_output", side_effect=[workflow, '{"workflow_run_id": 3}', source]) as api,
    patch.object(subprocess, "run") as gh_run,
):
    hashes = dict.fromkeys(release_virustotal.DOWNLOADS, "c" * 64)
    require(
        refused(lambda: package_release.collect_reports(ROOT, "owner/repo", "v1.0.0", workflow, hashes)),
        "refuse a scan dispatched after main moved",
    )
    require(json.loads(api.call_args_list[1].kwargs["input"])["inputs"]["revision"] == workflow, "pin the scanner SHA")
    gh_run.assert_not_called()


def vt_response(status: int, data: object = None) -> Mock:
    response = Mock(status=status)
    response.read.return_value = json.dumps({"data": data}).encode()
    return response


with (
    tempfile.TemporaryDirectory() as folder,
    patch.object(release_virustotal, "DIRECT_LIMIT", 2),
    patch.object(release_virustotal.time, "sleep"),
    patch.object(release_virustotal.http.client, "HTTPSConnection") as connect,
):
    image = Path(folder) / "test.AppImage"
    image.write_bytes(b"ELF")
    client = release_virustotal.VirusTotal("test")
    response_for = connect.return_value.getresponse
    response_for.side_effect = [
        vt_response(200, "http://www.virustotal.com/_ah/upload/first"),
        vt_response(429),
        vt_response(200, "https://bigfiles.virustotal.com/_ah/upload/second?ticket=2"),
        vt_response(200, {"id": "done"}),
    ]
    client.request(f"{release_virustotal.API}/files", image)
    require(
        [call.args for call in connect.return_value.putrequest.call_args_list]
        == [("POST", "/_ah/upload/first"), ("POST", "/_ah/upload/second?ticket=2")]
        and [call.args[0] for call in connect.call_args_list]
        == ["www.virustotal.com"] * 3 + ["bigfiles.virustotal.com"],
        "retry with a fresh ticket and keep both uploads on HTTPS",
    )
    for authority in (
        "bigfiles.virustotal.com.example.org",
        "other.virustotal.com",
        "virustotal.com.example.org",
        "user@virustotal.com",
        "virustotal.com:8443",
        "[secret-ticket]",
        "secret-ticket",
    ):
        connect.reset_mock()
        response_for.side_effect = [vt_response(200, f"https://{authority}/_ah/upload/secret-ticket")]
        try:
            client.request(f"{release_virustotal.API}/files", image)
        except ValueError as error:
            require("secret-ticket" not in str(error), "upload tickets must not reach logs")
        else:
            raise AssertionError("untrusted upload destination accepted")
        connect.return_value.putrequest.assert_not_called()

with tempfile.TemporaryDirectory() as folder:
    directory = Path(folder)
    downloads = release_virustotal.DOWNLOADS
    expected = {}
    for name in downloads:
        (directory / name).write_bytes(name.encode())
        expected[name] = hashlib.sha256(name.encode()).hexdigest()
    stats = {"malicious": 1, "suspicious": 0, "harmless": 0, "undetected": 65, "timeout": 3, "failure": 1}
    client = release_virustotal.VirusTotal("test")
    known = [
        {"data": {"attributes": {"sha256": expected[name], "last_analysis_stats": stats}}} for name in downloads[1:]
    ]
    complete = {
        "meta": {"file_info": {"sha256": expected[downloads[0]]}},
        "data": {"attributes": {"status": "completed", "stats": stats}},
    }
    responses = [{}, {"data": {"id": "test"}}, *known, {"data": {"attributes": {"status": "queued"}}}, complete]
    with patch.object(client, "request", side_effect=responses) as requests:
        scores = client.scan(directory, expected)
        require(scores == dict.fromkeys(expected.values(), "1/66"), "only engines returning verdicts count")
        uploads = [call.args[1] for call in requests.call_args_list if len(call.args) == 2]
        require(uploads == [directory / downloads[0]], "only the unknown download goes to VirusTotal")
    (directory / downloads[-1]).write_bytes(b"changed")
    with patch.object(client, "request") as requests:
        try:
            client.scan(directory, expected)
        except ValueError as error:
            require("SHA-256 mismatch" in str(error), "unexpected verification failure")
        else:
            raise AssertionError("an altered download was accepted")
        requests.assert_not_called()

with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    notes = root / "release" / "notes"
    notes.mkdir(parents=True)
    version = "v0.23.0"
    files = [name for platform in package_release.PLATFORMS.values() for name in platform.player_files]
    digests = {name: f"{index:064x}" for index, name in enumerate(files)}
    table = "## Download\n\n| System | File |\n| --- | --- |\n"
    for name in files:
        table += f"| OS | [File]({package_release.REPOSITORY}/releases/download/{version}/{name}) |\n"
    snapshot = notes / f"{version}.virustotal.json"
    snapshot.write_text(json.dumps({digests[files[0]]: "1/66", digests[files[1]]: "0/60"}), encoding="utf-8")
    rendered = package_release.download_badges(table, version, digests, root)
    inline_code = table.replace("[File]", "`[File]").replace(".exe)", ".exe)`")
    invalid_separator = "  " + table.replace("| --- | --- |", "| x | y |")
    extra_row = table + "Extra | [Download](https://example.com/file)\n"
    escaped = table.replace("System | File", r"System \| File")
    for malformed in (inline_code, invalid_separator, extra_row, escaped, "  ## Download\n\nBroken table\n"):
        require(
            refused(lambda page=malformed: package_release.download_badges(page, version, digests, root)),
            "malformed download links and tables must stop before dispatch",
        )
    require(
        rendered.count("| ⬇️ Download | 🛡️ VirusTotal |\n| --- | :---: |") == 2
        and rendered.index("### Windows")
        < rendered.index(files[1])
        < rendered.index("### Linux")
        < rendered.index(files[2])
        and "1%2F66-orange" in rendered
        and "0%2F60-brightgreen" in rendered
        and rendered.count("VirusTotal Report") == 2
        and "img.shields.io/github/downloads/" not in rendered
        and package_release.download_badges(rendered, version, digests, root) == rendered,
        "release badges must preserve the scores, fallback and download links across retries",
    )
    image = "https://github.com/user-attachments/assets/12345678-1234-1234-1234-123456789abc"
    download = f'<a id="download"></a><img src="{image}" alt="Download" width="100%">'
    install = f'<a id="install"></a><img src="{image}" alt="Install" width="100%">'
    illustrated = table.replace("## Download", download) + "\n### Fixes\n\n- One\n\n" + install + "\n"
    combined = package_release.with_install(
        package_release.release_body(illustrated), package_release.PLATFORMS["linux"]
    )
    page = package_release.download_badges(combined, version, digests, root)
    require(
        page.startswith(rendered.replace("## Download", download))
        and page.count(install) == 1
        and "## Install" not in page
        and all(page.count(platform.install) == 1 for platform in package_release.PLATFORMS.values())
        and package_release.download_badges(page, version, digests, root) == page,
        "both release banners survive adding the install steps and refreshing reports",
    )
    require(
        refused(lambda: package_release.release_body(illustrated + "More notes\n"))
        and refused(lambda: package_release.release_body(illustrated + install + "\n"))
        and refused(lambda: package_release.download_badges(download + "\nBroken\n", version, digests, root)),
        "misplaced banners must not silently duplicate the download or install sections",
    )
    example = f"~~~markdown\n{download}\n\n| A | B |\n| --- | --- |\n| 1 | 2 |\n\n{install}\n~~~\n\n"
    with_example = package_release.release_body(example + illustrated)
    with_example = package_release.with_install(with_example, package_release.PLATFORMS["linux"])
    require(
        package_release.download_badges(with_example, version, digests, root) == example + page,
        "literal banner examples survive without replacing the actual download table or Install section",
    )
    digests[files[1]] = "a" * 64
    refreshed = package_release.download_badges(rendered, version, digests, root)
    require("0/60" not in refreshed and "a" * 64 in refreshed, "a rebuilt ZIP cannot inherit the prior score")
    snapshot.write_text(json.dumps({digests[files[0]]: "7/0"}), encoding="utf-8")
    require(refused(lambda: package_release.download_badges(table, version, digests, root)), "invalid score refused")

with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    (root / "CHANGELOG.md").write_text(CHANGELOG, encoding="utf-8")
    newest = "v0.2.0-alpha.1"
    require(
        package_release.release_text(newest, root) == "### Changes\n\n- One\n",
        "without a written page the text is the version's changelog section",
    )
    notes = root / "release" / "notes"
    notes.mkdir(parents=True)
    page = notes / f"{newest}.md"
    page.write_bytes(b"Banner\r\n\r\n## In this release\r\n\r\n- One\r\n\r\n")
    require(
        package_release.release_text(newest, root) == "Banner\n\n## In this release\n\n- One\n",
        "a written page is the text, with plain line ends",
    )
    require(
        package_release.release_notes(newest, root) == "### Changes\n\n- One\n",
        "the packages keep the changelog section beside a written page",
    )
    require(
        package_release.release_text("v0.1.0-alpha.5", root) == "Released on 2026-10-13.\n\n- Two\n",
        "a version without a page of its own still takes its section",
    )
    page.write_text(
        "| [Slowdowns](#slowdowns) | Less |\n| [Draw distance 1.25x](#draw-distance-125x) | Further |\n\n"
        "## Slowdowns\n\nOne\n\n## Draw distance 1.25x ##\n\nTwo\n\n## Settings\n\nSee [Install](#install)\n",
        encoding="utf-8",
    )
    require(
        package_release.release_text(newest, root)
        == "| [Slowdowns](#user-content-slowdowns) | Less |\n"
        "| [Draw distance 1.25x](#user-content-draw-distance-125x) | Further |\n\n"
        '<a id="slowdowns"></a>\n## Slowdowns\n\nOne\n\n'
        '<a id="draw-distance-125x"></a>\n## Draw distance 1.25x ##\n\nTwo\n\n'
        "## Settings\n\nSee [Install](#user-content-install)\n"
        and '<a id="install"></a>\n## Install\n' in package_release.release_body("Banner\n"),
        "each linked heading gets its anchor on the line before it, the links name it as GitHub prefixes it, "
        "a heading nothing links to gets none, and the Install section the packager adds has its own",
    )
    reworded = '| [Draw](#user-content-draw) | Far |\n\n<a id="draw"></a>\n## Draw, fixed in 0.4.0\n\nOne\n'
    page.write_text(reworded, encoding="utf-8")
    require(
        package_release.release_text(newest, root) == reworded,
        "an anchored text is kept as it is, and a heading reworded after its anchor gets no second one",
    )
    fenced = "[Slowdowns](#slowdowns)\n\n```markdown\n## Slowdowns\n[Here](#here)\n```\n\n## Slowdowns\n"
    page.write_text(fenced, encoding="utf-8")
    require(
        package_release.release_text(newest, root)
        == "[Slowdowns](#user-content-slowdowns)\n\n```markdown\n## Slowdowns\n[Here](#here)\n```\n\n"
        '<a id="slowdowns"></a>\n## Slowdowns\n',
        "a code block is left as written, and the anchor goes to the heading outside it",
    )
    for unknown in ("| [Gone](#gone) | Away |\n\n## Here\n", "[Here][here]\n\n[here]: #here\n\n## Here\n"):
        page.write_text(unknown, encoding="utf-8")
        require(
            refused(lambda: package_release.release_text(newest, root)),
            "a link to a heading the text lacks, or one by reference, stops the release",
        )
    for heading in ("## Install", "## Install  ", "## Install ##", "   ## Install", "# install"):
        page.write_text(f"Banner\n\n{heading}\n\nMine\n", encoding="utf-8")
        require(refused(lambda: package_release.release_text(newest, root)), f"a page with '{heading}' is refused")
    kept = "See the Install section below.\n\n### Install notes\n\n## Verify\n\n    ## Install\n"
    page.write_text(kept, encoding="utf-8")
    require(
        package_release.release_text(newest, root) == kept,
        "a mention of Install, a smaller heading, a Verify heading and an indented code line are no section of the packager's",
    )
    page.write_text(" \n\n", encoding="utf-8")
    require(refused(lambda: package_release.release_text(newest, root)), "an empty page is refused")
    page.unlink()
    (root / "CHANGELOG.md").write_text("# Changelog\n", encoding="utf-8")
    require(refused(lambda: package_release.release_text(newest, root)), "no page and no section is refused")

players = ["DisruptorRecomp.AppImage"]
packed = ("DisruptorRecomp-0.2.0-alpha.1-linux-full.nupkg", "DisruptorRecomp-0.2.0-alpha.1-linux-delta.nupkg")
signed = ["DisruptorRecomp.AppImage.sigstore.json", "DisruptorRecomp-linux.intoto.jsonl"]
names = package_release.published_names("linux", players, packed, signed)
require(
    names == {*players, "releases.linux.json", *packed, *signed},
    "a release carries the players' files, the update feed, its packages and the players' signatures, no digest files",
)
require(
    not names & {"assets.linux.json", "RELEASES-linux", "releases.win.json"},
    "Velopack's assets list, its legacy RELEASES file and another channel's feed stay out",
)

body = Path("body.md")
created = package_release.create_command("v0.3.0-alpha.1", "RecompTeam/DisruptorRecomp", "abc123", body, ["a.exe"])
require(
    "--draft" in created
    and "--latest" not in created
    and "--prerelease" not in created
    and created[created.index("--target") + 1] == "abc123"
    and created[created.index("--title") + 1] == "0.3.0-alpha.1"
    and created[-1] == "a.exe",
    "Windows makes a draft, not a pre-release, at the build's commit, titled by the version alone, with its files",
)
finished = package_release.finish_command("v0.3.0-alpha.1", "RecompTeam/DisruptorRecomp", body, draft=True)
kept = package_release.finish_command("v0.3.0-alpha.1", "RecompTeam/DisruptorRecomp", body, draft=False)
require(
    finished[:4] == ["gh", "release", "edit", "v0.3.0-alpha.1"]
    and finished[finished.index("--notes-file") + 1] == str(body)
    and "--draft=false" in finished
    and "--latest" in finished
    and "--prerelease" not in finished,
    "Linux publishes the draft with its text, a regular release and the latest",
)
require(
    kept == finished[: finished.index("--draft=false")] and "--latest" not in kept,
    "a release already published only gets its text, it is not made the latest again",
)
body = package_release.release_body("Banner\n")
windows, linux = package_release.PLATFORMS["windows"], package_release.PLATFORMS["linux"]
require(
    body.startswith('Banner\n\n<a id="install"></a>\n## Install\n')
    and body.endswith(windows.install)
    and "Verify" not in body,
    "Windows publishes the release's text, then the Install section with its own lines, and no Verify section",
)
both = package_release.with_install(body, linux)
require(
    both == body + "\n" + linux.install and package_release.with_install(both, linux) == both,
    "Linux adds its lines once, at the end of the Install section",
)
require(
    refused(lambda: package_release.with_install("Banner\n", linux)), "a text without an Install section is refused"
)
require(
    refused(lambda: package_release.with_install(body + "\n## Verify\n\nSigned.\n", linux))
    and refused(lambda: package_release.with_install("## Install\n\nOne\n\n## Notes\n", linux))
    and refused(lambda: package_release.with_install("Banner\n## Install\n## Notes\n", linux)),
    "so is one with a section after Install, where Linux's lines would land in the wrong section",
)

with tempfile.TemporaryDirectory() as folder:
    work = Path(folder)
    original = package_release.release_body("15 movies at 1920 × 1080\n")
    footer = "---\n\n## Launchers\n\n<p>Launchers</p>\n"
    page = work / "release" / "notes" / "footer.md"
    page.parent.mkdir(parents=True)
    with patch.object(package_release, "ROOT", work):
        require(package_release.finish_install(both, linux) == both, "a release without a footer stays intact")
        page.write_text("No separator", encoding="utf-8")
        require(refused(lambda: package_release.finish_install(both, linux)), "a missing footer separator is refused")
        page.write_text(footer, encoding="utf-8", newline="\r\n")
        complete = package_release.finish_install(both, linux)
        require(refused(lambda: package_release.finish_install(complete + "Notes", linux)), "preserve trailing notes")
        require(
            package_release.finish_install(complete, linux, draft=False) == complete, "a published footer stays intact"
        )
        edited = complete.replace("<!-- disruptor-footer -->\n", "<!-- disruptor-footer -->\n\n")
        require(package_release.finish_install(edited, linux, draft=False) == edited, "keep manual footer spacing")
        require(
            package_release.finish_install(both, linux, draft=False) == both, "no footer is added after publication"
        )
    reply = json.dumps(
        {"body": original, "targetCommitish": "abc123", "isDraft": True, "assets": []}, ensure_ascii=False
    ).encode("utf-8")

    def release_command(arguments, **options):
        if arguments[:3] == ["gh", "release", "view"]:
            # A Windows legacy code page would interpret the UTF-8 multiplication sign as two characters.
            return subprocess.CompletedProcess(arguments, 0, reply.decode(options.get("encoding", "cp1252")), "")
        return subprocess.CompletedProcess(arguments, 0)

    with (
        patch.object(package_release, "ROOT", work),
        patch.object(package_release.subprocess, "run", side_effect=release_command),
        patch.object(package_release, "verify_windows_draft", return_value={}),
        patch.object(package_release, "verify_draft_assets"),
        patch.object(package_release, "remote_tag_commit", return_value=None),
    ):
        package_release.add_to_release(work, "RecompTeam/DisruptorRecomp", newest, "abc123", linux, ["app"], {})
        first = (work / "body.md").read_text(encoding="utf-8")
        reply = json.dumps({"body": first, "targetCommitish": "abc123", "isDraft": True, "assets": []}).encode()
        package_release.add_to_release(work, "RecompTeam/DisruptorRecomp", newest, "abc123", linux, ["app"], {})
        require(
            (work / "body.md").read_text(encoding="utf-8") == first, "retrying a draft preserves the complete footer"
        )
        updated = footer.replace("<p>Launchers</p>", "<p>Updated</p>")
        page.write_text(updated, encoding="utf-8")
        package_release.add_to_release(work, "RecompTeam/DisruptorRecomp", newest, "abc123", linux, ["app"], {})
        latest = (work / "body.md").read_text(encoding="utf-8")
        require(latest == first.replace(footer, updated), "retrying replaces only the managed footer")
        page.unlink()
        require(package_release.finish_install(edited, linux) == edited, "a missing local footer keeps manual spacing")
        reply = json.dumps({"body": latest, "targetCommitish": "abc123", "isDraft": True, "assets": []}).encode()
        package_release.add_to_release(work, "RecompTeam/DisruptorRecomp", newest, "abc123", linux, ["app"], {})
    expected_body = package_release.with_install(original, linux) + "\n<!-- disruptor-footer -->\n\n" + updated
    expected_body += "\n<!-- /disruptor-footer -->\n"
    require(
        (work / "body.md").read_bytes() == expected_body.encode("utf-8"),
        "publishing preserves Unicode and LF and places the local footer after both sets of install instructions",
    )
    with (
        patch.object(package_release.subprocess, "run", wraps=release_command) as commands,
        patch.object(package_release, "verify_windows_draft", return_value={}),
        patch.object(package_release, "verify_draft_assets", side_effect=SystemExit("draft changed")),
    ):
        require(
            refused(lambda: package_release.add_to_release(work, "repo", newest, "abc123", linux, ["app"], {}))
            and len(commands.call_args_list) == 1,
            "a publication detected during draft verification must stop before uploading",
        )
    reply = json.dumps({"body": original, "targetCommitish": "abc123", "isDraft": False, "assets": []}).encode()
    with (
        patch.object(package_release.subprocess, "run", wraps=release_command) as commands,
        patch.object(package_release, "verify_windows_draft", return_value={}),
        patch.object(package_release, "remote_tag_commit", return_value="abc123"),
    ):
        package_release.add_to_release(work, "repo", newest, "abc123", linux, [], {})
        require(
            [call.args[0][2] for call in commands.call_args_list] == ["view", "view", "edit"],
            "a verified published release can only receive a text edit",
        )
        require(
            refused(
                lambda: package_release.add_to_release(work, "repo", newest, "abc123", linux, [], {"app": "a" * 64})
            ),
            "reject a published release with missing files",
        )


def payload_unpacks_bundled_mods() -> bool:
    """Whether payload_of's file table unpacks bundled_mods(build) into itself, read from the code and not its text."""
    tree = ast.parse((ROOT / "tools/package_release.py").read_text(encoding="utf-8"))
    payload = next(node for node in ast.walk(tree) if isinstance(node, ast.FunctionDef) and node.name == "payload_of")
    tables = [
        node.value
        for node in ast.walk(payload)
        if isinstance(node, ast.Assign)
        and [getattr(target, "id", None) for target in node.targets] == ["files"]
        and isinstance(node.value, ast.Dict)
    ]
    return len(tables) == 1 and any(
        key is None
        and isinstance(value, ast.Call)
        and getattr(value.func, "id", None) == "bundled_mods"
        and [getattr(arg, "id", None) for arg in value.args] == ["build"]
        for key, value in zip(tables[0].keys, tables[0].values, strict=True)
    )


with tempfile.TemporaryDirectory() as folder:
    build = Path(folder)
    rewind = build / "mods/bundled/psx.feature.rewind/1.0.0/manifest.toml"
    rewind.parent.mkdir(parents=True)
    rewind.write_text("id = 1\n", encoding="utf-8")
    without_game = refused(lambda: package_release.bundled_mods(build))
    game = build / "mods/bundled/disruptor.game/1.0.0/manifest.toml"
    game.parent.mkdir(parents=True)
    game.write_text("id = 2\n", encoding="utf-8")
    (build / "mods/state.toml").write_text("format_version = 2\n", encoding="utf-8")
    frame = build / "mods/bundled/psx.presentation.bezel/1.0.0/assets/frame.png"
    frame.parent.mkdir(parents=True)
    frame.write_bytes(b"\x89PNG")
    require(
        without_game
        and package_release.bundled_mods(build)
        == {
            "mods/bundled/disruptor.game/1.0.0/manifest.toml": game,
            "mods/bundled/psx.feature.rewind/1.0.0/manifest.toml": rewind,
            "mods/bundled/psx.presentation.bezel/1.0.0/assets/frame.png": frame,
        }
        and payload_unpacks_bundled_mods(),
        "a package carries every mod package the framework staged, the player's mod state not among them, and refuses "
        "a build without the game's own: 0.10.0 shipped without it, and none of the game's enhancements and fixes ran",
    )

release_smoke = importlib.import_module("release_smoke")
windows, linux = package_release.PLATFORMS["windows"], package_release.PLATFORMS["linux"]
with tempfile.TemporaryDirectory() as folder:
    build = Path(folder)
    require(not package_release.hd_codec_files(build, windows), "a build without the optional decoder still packages")
    codec = build / "hd-codec"
    codec.mkdir()
    require(refused(lambda: package_release.hd_codec_files(build, windows)), "the decoder needs corresponding source")
    (build / "hd-codec-sources.tar").write_bytes(b"source archive fixture")
    require(refused(lambda: package_release.hd_codec_files(build, windows)), "an incomplete decoder cannot be packaged")
    binary = bytearray(70)
    binary[:2] = b"MZ"
    binary[60:64] = (64).to_bytes(4, "little")
    binary[64:70] = b"PE\0\0\x64\x86"
    names = (
        "DisruptorMovieDecoder.dll",
        "avcodec-63.dll",
        "avformat-63.dll",
        "avutil-61.dll",
        "swscale-10.dll",
    )
    for name in names:
        (codec / name).write_bytes(binary)
    notices = ("FFmpeg-LGPL-2.1.txt", "dav1d-LICENSE.txt", "SOURCES.txt")
    for name in notices:
        (codec / name).write_text("license fixture", encoding="utf-8")
    (codec / "unrelated.mp4").write_bytes(b"not part of the program")
    require(
        set(package_release.hd_codec_files(build, windows)) == {f"hd-codec/{name}" for name in (*names, *notices)},
        "only the approved codec libraries and notices enter the game's archive, never movies or tools",
    )

MANIFEST_PAYLOAD = b"test program"
MANIFEST = json.dumps(
    {
        "version": "v0.10.2",
        "source_commit": "c0ffee",
        "files": {"test.exe": package_release.hashlib.sha256(MANIFEST_PAYLOAD).hexdigest()},
    }
).encode()
ZIP_DIGEST = "a" * 64

with tempfile.TemporaryDirectory() as folder:
    portable = Path(folder) / package_release.WINDOWS_PORTABLE
    payload = {
        release_smoke.WINDOWS_PORTABLE_ENTRY: b"launcher",
        "current/MANIFEST.json": MANIFEST,
        "current/sq.version": b"velopack metadata",
        "Update.exe": b"updater",
        ".portable": b"",
    }
    with zipfile.ZipFile(portable, "w") as archive:
        for name, data in payload.items():
            archive.writestr(name, data)
    incomplete = portable.read_bytes()
    require(
        refused(lambda: package_release.finalize_windows_portable(portable)) and portable.read_bytes() == incomplete,
        "the packager rejects an unexpected Velopack layout before modifying it",
    )
    if sys.platform == "win32":
        with zipfile.ZipFile(portable, "a", compression=zipfile.ZIP_DEFLATED) as archive:
            archive.writestr(release_smoke.WINDOWS_PORTABLE_STUB, b"execution stub")
        powershell_version = package_release.finalize_windows_portable(portable)
        with zipfile.ZipFile(portable) as archive:
            require(
                int(powershell_version.split(".", 1)[0]) >= 7
                and [(entry.filename, archive.read(entry)) for entry in archive.infolist()] == list(payload.items()),
                "the Windows portable ZIP retains its launcher, updater and metadata with the direct entry",
            )

with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    portable = root / package_release.WINDOWS_PORTABLE
    program = b"launcher"
    digest = package_release.hashlib.sha256(program).hexdigest()
    embedded = json.dumps({"version": "v0.10.2", "source_commit": "c0ffee", "files": {"launcher.exe": digest}}).encode()
    files = {
        "current/launcher.exe": program,
        "current/MANIFEST.json": embedded,
        "current/sq.version": b"velopack metadata",
        "Update.exe": b"update",
        ".portable": b"",
    }

    def inventory(entries: list[tuple[str, bytes]], staged_manifest: bytes = embedded, **changes) -> dict:
        with zipfile.ZipFile(portable, "w") as archive:
            archive.writestr("directory/", b"")
            for name, data in entries:
                archive.writestr(name, data)
        record = {
            "version": "v0.10.2",
            "commit": "c0ffee",
            "files": {
                portable.name: package_release.hashlib.sha256(portable.read_bytes()).hexdigest(),
                "DisruptorRecomp-win-Setup.exe": ZIP_DIGEST,
                "releases.win.json": ZIP_DIGEST,
                "DisruptorRecomp-0.10.2-full.nupkg": ZIP_DIGEST,
                "assets.win.json": ZIP_DIGEST,
                "RELEASES": ZIP_DIGEST,
            },
        } | changes
        return json.loads(
            package_release.windows_payload_manifest(
                portable, record, None, staged_manifest, source_pins={"velopack": "1.2.161"}
            )
        )

    external = inventory(list(files.items()))
    require(
        external["archive"]["sha256"] == package_release.hashlib.sha256(portable.read_bytes()).hexdigest()
        and external["archive"]["size_bytes"] == portable.stat().st_size
        and external["source_commit"] == "c0ffee"
        and external["files"]
        == {
            name: {"size_bytes": len(data), "sha256": package_release.hashlib.sha256(data).hexdigest()}
            for name, data in files.items()
        }
        and external["tool_versions"] is None
        and external["source_tool_pins"] == {"velopack": "1.2.161"}
        and external["manifest_signing_tool"] is None
        and external["ci_verification"] is None
        and set(external["release_assets"])
        == {portable.name, "DisruptorRecomp-win-Setup.exe", "releases.win.json", "DisruptorRecomp-0.10.2-full.nupkg"},
        "the detached manifest covers the exact ZIP and every file, including the packaging tools' extras",
    )
    require(
        refused(lambda: inventory(list(files.items()), files={portable.name: ZIP_DIGEST}))
        and refused(lambda: inventory(list(files.items()), commit="other"))
        and refused(lambda: inventory(list((files | {"current/launcher.exe": b"changed"}).items())))
        and refused(lambda: inventory([item for item in files.items() if item[0] != "current/launcher.exe"]))
        and refused(lambda: inventory([*files.items(), ("update.EXE", b"duplicate")]))
        and refused(lambda: inventory([*files.items(), ("../outside", b"invalid")]))
        and refused(lambda: inventory([*files.items(), ("file-as-directory/", b"data")]))
        and refused(lambda: inventory([*files.items(), ("Update.exe/child", b"data")]))
        and refused(lambda: inventory([*files.items(), ("current", b"file")]))
        and refused(lambda: inventory([*files.items(), ("update.exe/", b"")]))
        and refused(lambda: inventory([item for item in files.items() if item[0] != "current/MANIFEST.json"])),
        "a manifest is refused on a different packing, wrong commit, changed or missing payload, or ambiguous names",
    )
    empty = json.dumps({"version": "v0.10.2", "source_commit": "c0ffee", "files": {}}).encode()
    null_digest = json.dumps({"version": "v0.10.2", "source_commit": "c0ffee", "files": {"missing.exe": None}}).encode()
    require(
        refused(lambda: inventory(list((files | {"current/MANIFEST.json": empty}).items())))
        and refused(lambda: inventory(list((files | {"current/MANIFEST.json": empty}).items()), empty))
        and refused(lambda: inventory(list((files | {"current/MANIFEST.json": null_digest}).items()), null_digest)),
        "the embedded manifest agrees with the stage, contains files, and has actual SHA-256 digests",
    )

with tempfile.TemporaryDirectory() as folder:
    build = Path(folder)
    configuration = build / "CMakeFiles/4.2.3-msvc3"
    configuration.mkdir(parents=True)
    for language in ("C", "CXX"):
        (configuration / f"CMake{language}Compiler.cmake").write_text(
            f'set(CMAKE_{language}_COMPILER_ID "MSVC")\nset(CMAKE_{language}_COMPILER_VERSION "19.50.35730.0")\n',
            encoding="utf-8",
        )
    cache = {"CMAKE_CACHE_MAJOR_VERSION": "4", "CMAKE_CACHE_MINOR_VERSION": "2", "CMAKE_CACHE_PATCH_VERSION": "3"}
    with patch.object(package_release.subprocess, "check_output", return_value="10.0.101\n") as dotnet_version:
        tools = package_release.windows_tool_versions(build, build, cache)
    require(
        tools["cmake"] == "4.2.3-msvc3"
        and tools["c_compiler"] == tools["cxx_compiler"] == "MSVC 19.50.35730.0"
        and tools["dotnet_sdk"] == "10.0.101"
        and tools["python"] == sys.version.split()[0]
        and "velopack" not in tools
        and "sigstore" not in tools,
        "record the configured compiler and CMake versions, plus the actual packaging tools, when packing",
    )
    dotnet_version.assert_called_once_with(["dotnet", "--version"], cwd=build, text=True)
    require(
        package_release.cmake_tool_versions(build, {}) == {"cmake": None, "c_compiler": None, "cxx_compiler": None},
        "missing historical tool versions are not invented",
    )
PULSES = (
    "disruptor: first frame 1.4 s after the start\n"
    "disruptor: +11.7s pulse: 1263 frames in 10.0 s, 7.9 ms a frame, longest 27.4 ms, game 0 frames in 0 vblanks with "
    "0 late, flat screen, not focused, shown 197 pictures, 0 in between, longest gap 2002.0 ms\n"
    "disruptor: +21.8s pulse: 600 frames in 10.0 s, 16.7 ms a frame, longest 24.3 ms, game 0 frames in 0 vblanks with "
    "0 late, flat screen, not focused, shown 300 pictures, 0 in between, longest gap 37.8 ms\n"
)
STALLED = PULSES.replace("shown 300 pictures", "shown 0 pictures")
LATER_STALL = PULSES + (
    "disruptor: +31.8s pulse: 600 frames in 10.0 s, 16.7 ms a frame, longest 20.7 ms, game 0 frames in 0 vblanks with "
    "0 late, flat screen, not focused, shown 0 pictures, 0 in between, longest gap 10000.0 ms\n"
)
FIRST_LOADING = PULSES.replace("shown 197 pictures", "shown 0 pictures") + LATER_STALL[len(PULSES) :].replace(
    "shown 0 pictures", "shown 300 pictures"
)


def smoke_result(**changes) -> dict:
    checks = [{"name": "files", "passed": True}, {"name": "launcher", "passed": True}]
    checks += [{"name": "start", "passed": True, "seconds": 30.0}, {"name": "capsule", "passed": True}]
    return {
        "version": "v0.10.2",
        "platform": "windows",
        "package_sha256": ZIP_DIGEST,
        "manifest_sha256": package_release.hashlib.sha256(MANIFEST).hexdigest(),
        "passed": True,
        "checks": checks,
    } | changes


with tempfile.TemporaryDirectory() as folder:
    stamp = package_release.smoke_stamp(Path(folder), "v0.10.2", windows)

    def smoke_accepted(written: dict | None, platform=windows, digest: str = ZIP_DIGEST) -> bool:
        stamp.unlink(missing_ok=True)
        if written is not None:
            stamp.parent.mkdir(parents=True, exist_ok=True)
            stamp.write_text(package_release.json.dumps(written), encoding="utf-8")
        return not refused(lambda: package_release.check_smoke(stamp, "v0.10.2", platform, MANIFEST, digest))

    linux_checks = [{"name": "files", "passed": True}, {"name": "launcher", "passed": True}]
    linux_checks.append({"name": "start", "passed": True, "seconds": 30.0})
    CAPSULE_PASS = {"name": "capsule", "passed": True}
    require(
        stamp == Path(folder) / "v0.10.2/windows.smoke.json"
        and not smoke_accepted(None)
        and smoke_accepted(smoke_result())
        and not smoke_accepted(smoke_result(), digest="b" * 64)
        and not smoke_accepted(smoke_result(manifest_sha256="0" * 64))
        and not smoke_accepted(smoke_result(version="v0.10.1"))
        and not smoke_accepted(smoke_result(platform="linux"))
        and not smoke_accepted(smoke_result(passed=False))
        and not smoke_accepted(smoke_result(checks=linux_checks))
        and not smoke_accepted(smoke_result(checks=[*linux_checks, {"name": "capsule", "passed": False}]))
        and not smoke_accepted(
            smoke_result(checks=[*linux_checks[:2], {"name": "start", "passed": True, "seconds": 0.0}, CAPSULE_PASS])
        )
        and not smoke_accepted(
            smoke_result(checks=[*linux_checks[:2], {"name": "start", "passed": True}, CAPSULE_PASS])
        )
        and not smoke_accepted(smoke_result(checks=[linux_checks[0], linux_checks[2], CAPSULE_PASS]))
        and smoke_accepted(smoke_result(platform="linux", checks=linux_checks), platform=linux),
        "a publish needs the smoke test's pass on this very player's file and payload, version and system, every check "
        "that system asks for and a start of 25 s or more: the capsule on Windows, files and start on both",
    )
require(
    package_release.ci_passed(
        [
            {"status": "completed", "conclusion": "failure", "databaseId": 1, "attempt": 1},
            {"status": "completed", "conclusion": "success", "databaseId": 1, "attempt": 2},
        ]
    )
    and not package_release.ci_passed(
        [
            {"status": "completed", "conclusion": "success", "databaseId": 1, "attempt": 1},
            {"status": "completed", "conclusion": "failure", "databaseId": 2, "attempt": 1},
        ]
    )
    and not package_release.ci_passed([])
    and not package_release.ci_passed([{"status": "in_progress", "conclusion": "", "databaseId": 3, "attempt": 1}]),
    "a publish needs the newest build run on its commit, reruns counted, to be green: 0.10.0 to 0.10.2 went out while "
    "CI was red",
)
require(
    release_smoke.judge_start(None, 30.0, PULSES)[0]
    and not release_smoke.judge_start(None, 30.0, "disruptor: first frame 1.4 s after the start\n")[0]
    and not release_smoke.judge_start(None, 30.0, STALLED)[0]
    and not release_smoke.judge_start(None, 30.0, PULSES.replace("first frame", "no frame"))[0]
    and not release_smoke.judge_start(1, 0.8, PULSES)[0]
    and not release_smoke.judge_start(None, 40.0, LATER_STALL)[0]
    and release_smoke.judge_start(None, 40.0, FIRST_LOADING)[0]
    and not release_smoke.judge_start(None, 30.0, PULSES + "Disruptor: The game's own package is missing\n")[0],
    "a start passes only alive at the end, with its first frame and new pictures in every pulse after the first and "
    "in two at least: a game stalled after its first frame, or after two good pulses, fails",
)
started = release_smoke.Check("start", True, "ran", 30.0)
entered = [release_smoke.Check("files", True, ""), release_smoke.Check("launcher", True, "")]
require(
    release_smoke.verdict_of("v0.10.2", "windows", Path(folder), ZIP_DIGEST, MANIFEST, [*entered, started])["passed"]
    is False
    and release_smoke.verdict_of("v0.10.2", "linux", Path(folder), ZIP_DIGEST, MANIFEST, [entered[0], started])[
        "passed"
    ]
    is False
    and release_smoke.verdict_of("v0.10.2", "linux", Path(folder), ZIP_DIGEST, MANIFEST, [*entered, started])["passed"]
    is True
    and release_smoke.verdict_of(
        "v0.10.2",
        "linux",
        Path(folder),
        ZIP_DIGEST,
        MANIFEST,
        [*entered, started, release_smoke.Check("error", False, "OSError")],
    )["passed"]
    is False,
    "the smoke test passes only when every check its system needs ran and passed and nothing broke",
)
with tempfile.TemporaryDirectory() as folder:
    original = Path(folder) / "DisruptorRecomp-win-Portable.zip"
    with zipfile.ZipFile(original, "w") as archive:
        archive.writestr("current/MANIFEST.json", MANIFEST)
    tested = package_release.hashlib.sha256(original.read_bytes()).hexdigest()
    (Path(folder) / "work").mkdir()
    snapshot = release_smoke.Smoke(original, "windows", Path(folder), Path(folder) / "work")
    snapshot.unpack()
    written = Path(folder) / "written.json"
    subprocess.run(
        [
            sys.executable,
            str(ROOT / "tools/release_smoke.py"),
            *("--version", "v0.10.2", "--platform", "windows", "--package", str(original), "--disc", folder),
            *("--stamp", str(written), "--capsule", folder),
        ],
        capture_output=True,
        check=False,
    )
    result = package_release.json.loads(written.read_text(encoding="utf-8"))
    original.write_bytes(b"replaced while the test ran")
    stale = Path(folder) / "stamp.json"
    stale.write_text('{"passed": true}', encoding="utf-8")
    rejected = subprocess.run(
        [
            sys.executable,
            str(ROOT / "tools/release_smoke.py"),
            *("--version", "v0.10.2", "--platform", "windows", "--package", str(original), "--disc", folder),
            *("--stamp", str(stale), "--seconds", "0"),
        ],
        capture_output=True,
        check=False,
    )
    require(
        snapshot.digest == tested
        and result["package_sha256"] == tested
        and result["passed"] is False
        and snapshot.manifest() == MANIFEST
        and rejected.returncode == 2
        and not stale.exists(),
        "the smoke test names the copy it tested, not a package replaced while it ran, and a rejected rerun leaves no "
        "earlier pass behind",
    )


class Recorder:
    """Records the external commands, modeling signatures and uploaded bytes for the actual publish/sign code."""

    def __init__(self, runs: list[dict], remote_mismatch: bool = False, tamper_after_upload: bool = False) -> None:
        self.runs, self.commands, self.assets = runs, [], []
        self.asset_data = {}
        self.body, self.commit, self.draft = "", "", True
        self.tag_response = ""
        self.remote_mismatch = remote_mismatch
        self.tamper_after_upload = tamper_after_upload

    def upload(self, paths: list[Path]) -> None:
        for path in paths:
            self.store_asset(path.name, path.read_bytes())

    def store_asset(self, name: str, data: bytes) -> None:
        self.asset_data[name] = data
        self.assets = [asset for asset in self.assets if asset["name"] != name]
        self.assets.append(
            {"name": name, "size": len(data), "digest": f"sha256:{package_release.hashlib.sha256(data).hexdigest()}"}
        )

    def replace_provenance(self, name: str) -> None:
        bundle_name = f"{name}.sigstore.json"
        bundle = json.loads(self.asset_data[bundle_name])
        envelope = bundle["dsseEnvelope"]
        previous_payload = envelope["payload"]
        statement = json.loads(base64.b64decode(previous_payload))
        statement["predicate"] = package_release.provenance("v0.10.1", "previous", "2026-11-01T00:00:00Z")
        envelope["payload"] = base64.b64encode(json.dumps(statement).encode()).decode()
        self.store_asset(bundle_name, json.dumps(bundle).encode())
        statements_name = "DisruptorRecomp-win.intoto.jsonl"
        statements = [json.loads(line) for line in self.asset_data[statements_name].splitlines()]
        replaced = [envelope if item["payload"] == previous_payload else item for item in statements]
        self.store_asset(
            statements_name, "".join(json.dumps(item, separators=(",", ":")) + "\n" for item in replaced).encode()
        )

    def run(self, command, **_):
        self.commands.append(command)
        answer, code = "", 0
        if command[:3] == ["gh", "run", "list"]:
            require(
                command[command.index("--repo") + 1] == "RecompTeam/DisruptorRecomp"
                and command[command.index("--commit") + 1] == "c0ffee"
                and command[command.index("--workflow") + 1] == "build"
                and "headSha" in command[command.index("--json") + 1],
                "CI is queried for the release's specific repository, source commit and workflow",
            )
            answer = json.dumps(self.runs)
        elif command[:2] == ["uvx", package_release.SIGSTORE]:
            if command[2] == "--version":
                answer = "sigstore 4.5.1\n"
            elif command[2] == "attest":
                predicate = json.loads(Path(command[command.index("--predicate") + 1]).read_bytes())
                definition = predicate["buildDefinition"]
                require(
                    command[command.index("--predicate-type") + 1] == package_release.SLSA_PROVENANCE
                    and definition["externalParameters"]
                    == {"repository": package_release.REPOSITORY, "version": "v0.10.2"}
                    and definition["resolvedDependencies"][0]["digest"]["gitCommit"] == "c0ffee"
                    and definition["buildType"].endswith("/blob/c0ffee/tools/package_release.py"),
                    "the signed manifest is a release provenance subject",
                )
                for name in command[command.index("--predicate-type") + 2 :]:
                    subject = Path(name)
                    digest = package_release.hashlib.sha256(subject.read_bytes()).hexdigest()
                    statement = {
                        "_type": "https://in-toto.io/Statement/v1",
                        "subject": [{"name": subject.name, "digest": {"sha256": digest}}],
                        "predicateType": package_release.SLSA_PROVENANCE,
                        "predicate": predicate,
                    }
                    bundle = {"dsseEnvelope": {"payload": base64.b64encode(json.dumps(statement).encode()).decode()}}
                    subject.with_name(f"{subject.name}.sigstore.json").write_text(json.dumps(bundle), encoding="utf-8")
            elif command[2] == "verify":
                require(
                    command[command.index("--cert-identity") + 1] == package_release.SIGNER
                    and command[command.index("--cert-oidc-issuer") + 1] == package_release.SIGNER_ISSUER,
                    "the attestations must be checked against the publisher identity",
                )
                bundle = Path(command[command.index("--bundle") + 1])
                try:
                    payload = json.loads(bundle.read_text(encoding="utf-8"))["dsseEnvelope"]["payload"]
                    digest = json.loads(base64.b64decode(payload))["subject"][0]["digest"]["sha256"]
                    subject = command[-1]
                    actual = (
                        subject.removeprefix("sha256:")
                        if subject.startswith("sha256:")
                        else package_release.hashlib.sha256(Path(subject).read_bytes()).hexdigest()
                    )
                    code = int(digest != actual)
                except (OSError, ValueError, KeyError):
                    code = 1
            else:
                raise AssertionError(f"Unexpected Sigstore command: {command}")
        elif command[:3] == ["gh", "release", "create"]:
            paths = [Path(name) for name in command[command.index("--notes-file") + 2 :]]
            require(
                "--draft" in command and all(path.parent.name.startswith(".windows-upload-") for path in paths),
                "the Windows draft is uploaded from a verified snapshot, not the mutable packing directory",
            )
            self.body = Path(command[command.index("--notes-file") + 1]).read_text(encoding="utf-8")
            self.commit = command[command.index("--target") + 1]
            self.upload(paths)
            if self.remote_mismatch:
                self.assets[0]["digest"] = f"sha256:{ZIP_DIGEST}"
        elif command[:3] == ["gh", "release", "view"]:
            if "--json" in command and self.assets:
                answer = json.dumps(
                    {"body": self.body, "targetCommitish": self.commit, "isDraft": self.draft, "assets": self.assets}
                )
            else:
                code = 1
        elif command[:3] == ["gh", "release", "download"]:
            destination = Path(command[command.index("--dir") + 1])
            for index, argument in enumerate(command):
                if argument == "--pattern":
                    name = command[index + 1]
                    require(
                        name.endswith((".json", ".jsonl")), "only signed metadata is downloaded to verify the draft"
                    )
                    (destination / name).write_bytes(self.asset_data[name])
        elif command[:3] == ["gh", "release", "upload"]:
            require("--clobber" not in command, "a retry cannot overwrite published files")
            self.upload([Path(name) for name in command[command.index("--repo") + 2 :]])
            if self.tamper_after_upload:
                next(asset for asset in self.assets if asset["name"] == package_release.WINDOWS_PORTABLE)["digest"] = (
                    f"sha256:{ZIP_DIGEST}"
                )
        elif command[:3] == ["gh", "release", "edit"]:
            self.draft = False
        elif command[:3] == ["git", "ls-remote", "--tags"]:
            require(
                command[-2:] == ["refs/tags/v0.10.2", "refs/tags/v0.10.2^{}"],
                "tag verification also requests the peeled commit of an annotated tag",
            )
            answer = self.tag_response
        return subprocess.CompletedProcess(command, code, stdout=answer, stderr="")


def publish_attempt(
    record_changes: dict,
    smoke: dict,
    runs: list[dict],
    changed_file: bool = False,
    added_file: bool = False,
    skip_smoke: bool = False,
    changed_while_signing: str | None = None,
    remote_mismatch: bool = False,
    finish_linux: bool = False,
    tamper_after_upload: bool = False,
    omit_file: str | None = None,
    stale_provenance: bool = False,
    tag_after_windows: str | None = None,
) -> list:
    """What publish() did before it stopped or finished: the signing and every command, in order."""
    with tempfile.TemporaryDirectory() as root:
        output = Path(root)
        work = output / "v0.10.2/windows"
        (work / "program").mkdir(parents=True)
        (work / "packages").mkdir()
        (work / "program/MANIFEST.json").write_bytes(MANIFEST)
        for name in (*windows.player_files, "releases.win.json", "DisruptorRecomp-0.10.2-full.nupkg"):
            if name == omit_file:
                continue
            target = work / "packages" / name
            if name == package_release.WINDOWS_PORTABLE:
                with zipfile.ZipFile(target, "w") as archive:
                    archive.writestr("current/MANIFEST.json", MANIFEST)
                    archive.writestr("current/test.exe", MANIFEST_PAYLOAD)
                    archive.writestr("Update.exe", b"update")
            else:
                target.write_bytes(name.encode())
        digests = package_release.package_digests(work / "packages")
        smoke = smoke | {"package_sha256": digests["DisruptorRecomp-win-Portable.zip"]}
        record = {"version": "v0.10.2", "platform": "windows", "commit": "c0ffee", "clean": True}
        record |= {
            "started": "2026-11-03T00:00:00Z",
            "files": digests,
            "tool_versions": {"python": "3.14.0"},
            "source_tool_pins": {"velopack": "1.2.161", "sigstore": "4.5.1"},
        } | record_changes
        if record_changes.get("files") != "absent":
            (work / package_release.PACKED).write_text(package_release.json.dumps(record), encoding="utf-8")
        if changed_file:
            (work / "packages/DisruptorRecomp-win-Setup.exe").write_bytes(b"other")
        if added_file:
            (work / "packages/DisruptorRecomp-0.10.2-delta.nupkg").write_bytes(b"not packed")
        stamp = package_release.smoke_stamp(output, "v0.10.2", windows)
        stamp.write_text(package_release.json.dumps(smoke), encoding="utf-8")
        recorder = Recorder(runs, remote_mismatch, tamper_after_upload)
        manifest_name = package_release.WINDOWS_PAYLOAD_MANIFEST
        real_sign = package_release.sign

        def record_sign(sign_work, players, *arguments):
            recorder.commands.append(["sign"])
            manifest = work / "packages" / manifest_name
            require(manifest in players, "the new manifest must be signed along with the Windows ZIP")
            details = json.loads(manifest.read_bytes())
            require(
                details["archive"]["sha256"] == record["files"][package_release.WINDOWS_PORTABLE]
                and details["files"]["Update.exe"]["size_bytes"] == len(b"update")
                and details["ci_verification"]["scope"] == "source_commit_verification"
                and details["ci_verification"]["commit"] == "c0ffee"
                and details["ci_verification"]["run_id"] == 9
                and details["ci_verification"]["url"].endswith("/actions/runs/9/attempts/1")
                and details["tool_versions"] == record["tool_versions"]
                and details["source_tool_pins"] == record["source_tool_pins"]
                and details["manifest_signing_tool"] == "sigstore 4.5.1",
                "the signed manifest must describe this exact packed ZIP and the successful CI check, not a CI build",
            )
            require(
                details["release_assets"] == record["files"],
                "the signed manifest binds every recorded Windows release asset",
            )
            bundles = real_sign(sign_work, players, *arguments)
            if changed_while_signing:
                (work / "packages" / changed_while_signing).write_bytes(b"changed while signing")
            return bundles

        kept = (
            package_release.subprocess,
            package_release.sign,
            package_release.source_commit,
            package_release.checkout_changed,
        )
        package_release.subprocess = recorder
        package_release.sign = record_sign
        package_release.source_commit = lambda: "c0ffee"
        package_release.checkout_changed = lambda: False
        try:
            stopped = refused(
                lambda: package_release.publish(work, "v0.10.2", windows, stamp, "Text\n", skip_smoke=skip_smoke)
            )
            if finish_linux:
                if stale_provenance:
                    recorder.replace_provenance("DisruptorRecomp-win-Setup.exe")
                if tag_after_windows is not None:
                    recorder.tag_response = f"{tag_after_windows}\trefs/tags/v0.10.2\n"
                linux_work = output / "v0.10.2/linux"
                linux_work.mkdir(parents=True)
                appimage = linux_work / "DisruptorRecomp.AppImage"
                appimage.write_bytes(b"Linux release")
                finalized = not refused(
                    lambda: package_release.add_to_release(
                        linux_work,
                        "RecompTeam/DisruptorRecomp",
                        "v0.10.2",
                        "c0ffee",
                        linux,
                        [str(appimage)],
                        package_release.package_digests(linux_work),
                    )
                )
                stopped = stopped or not finalized
        finally:
            (
                package_release.subprocess,
                package_release.sign,
                package_release.source_commit,
                package_release.checkout_changed,
            ) = kept
        if not stopped:
            uploaded = {asset["name"] for asset in recorder.assets}
            require(
                {manifest_name, f"{manifest_name}.sigstore.json"} <= uploaded
                and any(command[:3] == ["uvx", package_release.SIGSTORE, "attest"] for command in recorder.commands)
                and any(command[:3] == ["uvx", package_release.SIGSTORE, "verify"] for command in recorder.commands),
                "the manifest and its signature must both be included among the uploaded release assets",
            )
        added = ["uploaded an unrecorded file"] if any("delta.nupkg" in " ".join(c) for c in recorder.commands) else []
        actions = [" ".join(command[:3]) for command in recorder.commands if command[0] != "uvx"]
        return [*(["stopped"] if stopped else []), *actions, *added]


GREEN = [{"status": "completed", "conclusion": "success", "databaseId": 9, "attempt": 1, "headSha": "c0ffee"}]
RED = [{"status": "completed", "conclusion": "failure", "databaseId": 9, "attempt": 1, "headSha": "c0ffee"}]
with tempfile.TemporaryDirectory() as folder:
    work = Path(folder)
    packages = work / "packages"
    packages.mkdir()
    feed, full = "releases.linux.json", "DisruptorRecomp-0.10.2-linux-full.nupkg"
    for name in (*linux.player_files, feed, full):
        (packages / name).write_bytes(name.encode())
    packed_record = {"version": "v0.10.2", "platform": "linux", "commit": "c0ffee", "clean": True}
    packed_record["files"] = package_release.package_digests(packages)
    (work / package_release.PACKED).write_text(json.dumps(packed_record), encoding="utf-8")
    require(
        package_release.check_packed(work, "v0.10.2", linux, "c0ffee") == packed_record,
        "a Linux full package and update feed suffice without a delta",
    )
    for missing in (feed, full):
        absent = packed_record | {
            "files": {name: digest for name, digest in packed_record["files"].items() if name != missing}
        }
        (work / package_release.PACKED).write_text(json.dumps(absent), encoding="utf-8")
        require(
            refused(lambda: package_release.check_packed(work, "v0.10.2", linux, "c0ffee")),
            f"Linux must stop before publication without {missing}",
        )
with patch.object(package_release, "subprocess", Recorder([RED[0], GREEN[0] | {"attempt": 2}])):
    rerun = package_release.check_ci("RecompTeam/DisruptorRecomp", "c0ffee")
require(
    rerun["attempt"] == 2 and rerun["url"].endswith("/actions/runs/9/attempts/2"),
    "the manifest names the successful rerun, not the earlier failed attempt",
)
whole = publish_attempt({}, smoke_result(), GREEN)
require(
    publish_attempt({"files": "absent"}, smoke_result(), GREEN) == ["stopped"]
    and publish_attempt({"clean": False}, smoke_result(), GREEN) == ["stopped"]
    and publish_attempt({"commit": "other"}, smoke_result(), GREEN) == ["stopped"]
    and publish_attempt({}, smoke_result(), GREEN, changed_file=True) == ["stopped"]
    and publish_attempt({}, smoke_result(), GREEN, omit_file="releases.win.json") == ["stopped"]
    and publish_attempt({}, smoke_result(), GREEN, omit_file="DisruptorRecomp-0.10.2-full.nupkg") == ["stopped"]
    and publish_attempt({}, smoke_result(passed=False), GREEN) == ["stopped"]
    and publish_attempt({}, smoke_result(), RED) == ["stopped", "gh run list"]
    and publish_attempt({}, smoke_result(), [GREEN[0] | {"headSha": "other"}]) == ["stopped", "gh run list"]
    and whole[0] == "gh run list"
    and whole[1] == "sign"
    and whole[-2:] == ["gh release create", "gh release view"]
    and publish_attempt({}, smoke_result(), GREEN, added_file=True)[-2:] == ["gh release create", "gh release view"],
    "publish() signs and uploads only a clean, unchanged packing of the commit that passed the smoke test, after a "
    f"green CI run, and none of the files added after packing: every refusal stops before signing, got {whole}",
)
require(
    "gh release create"
    not in publish_attempt(
        {}, smoke_result(), GREEN, changed_while_signing=f"{package_release.WINDOWS_PAYLOAD_MANIFEST}.sigstore.json"
    )
    and publish_attempt({}, smoke_result(), GREEN, remote_mismatch=True)[0] == "stopped",
    "a modified signature bundle or different remote asset digest cannot yield a successful Windows publication",
)
finished = publish_attempt({}, smoke_result(), GREEN, finish_linux=True)
wrong_windows = publish_attempt({}, smoke_result(), GREEN, remote_mismatch=True, finish_linux=True)
changed_before_finish = publish_attempt({}, smoke_result(), GREEN, finish_linux=True, tamper_after_upload=True)
stale_signed_origin = publish_attempt({}, smoke_result(), GREEN, finish_linux=True, stale_provenance=True)
wrong_tag = publish_attempt({}, smoke_result(), GREEN, finish_linux=True, tag_after_windows="other")
matching_tag = publish_attempt({}, smoke_result(), GREEN, finish_linux=True, tag_after_windows="c0ffee")
require(
    finished[-1] == "gh release edit"
    and wrong_windows[0] == changed_before_finish[0] == "stopped"
    and "gh release upload" not in wrong_windows
    and "gh release edit" not in wrong_windows
    and "gh release upload" in changed_before_finish
    and "gh release edit" not in changed_before_finish
    and stale_signed_origin[0] == "stopped"
    and "gh release upload" not in stale_signed_origin
    and "gh release edit" not in stale_signed_origin,
    "Linux can finish only a verified Windows draft and must stop if its assets change before finalization",
)
require(
    matching_tag[-1] == "gh release edit" and wrong_tag[0] == "stopped" and "gh release edit" not in wrong_tag,
    "Linux must not publish a draft if the remote tag was created at a different commit",
)
with patch.object(
    package_release.subprocess,
    "run",
    return_value=subprocess.CompletedProcess(
        [], 0, "tag-object\trefs/tags/v0.10.2\nc0ffee\trefs/tags/v0.10.2^{}\n", ""
    ),
):
    require(package_release.remote_tag_commit("v0.10.2") == "c0ffee", "annotated tags are compared by peeled commit")
require(
    all(
        publish_attempt({}, smoke_result(), GREEN, changed_while_signing=name) == ["stopped", "gh run list", "sign"]
        for name in (package_release.WINDOWS_PORTABLE, package_release.WINDOWS_PAYLOAD_MANIFEST)
    ),
    "the signed manifest and its archive must still match after signing",
)
require(
    publish_attempt({}, {}, GREEN, skip_smoke=True) == whole
    and publish_attempt({"clean": False}, {}, GREEN, skip_smoke=True) == ["stopped"]
    and publish_attempt({}, {}, GREEN, changed_file=True, skip_smoke=True) == ["stopped"]
    and publish_attempt({}, {}, RED, skip_smoke=True) == ["stopped", "gh run list"],
    "waiving smoke checks still requires a clean packing, unchanged files and green CI",
)

print("Disruptor release text and files: PASS")
