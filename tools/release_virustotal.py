"""Collect VirusTotal results for the player downloads in one verified GitHub draft."""

import hashlib
import http.client
import json
import os
import re
import secrets
import subprocess
import sys
import time
from pathlib import Path
from urllib.parse import urlsplit

from package_release import PLATFORMS, REPOSITORY, check_report_revision

API = "https://www.virustotal.com/api/v3"
DIRECT_LIMIT = 32_000_000
API_HOSTS = {"www.virustotal.com", "virustotal.com"}
UPLOAD_HOST = "bigfiles.virustotal.com"
DOWNLOADS = tuple(name for platform in PLATFORMS.values() for name in platform.player_files)


def fetch(directory: Path, version: str, digests: dict[str, str]) -> None:
    """Download only the expected files from a verified draft."""
    if not re.fullmatch(r"v\d+\.\d+\.\d+(?:-[A-Za-z0-9.]+)?", version):
        raise SystemExit("Invalid release tag")
    release = ["gh", "release"]
    target = [version, "--repo", REPOSITORY.removeprefix("https://github.com/")]
    draft = json.loads(subprocess.check_output([*release, "view", *target, "--json", "isDraft,targetCommitish,assets"]))
    if not draft["isDraft"]:
        raise SystemExit("Expected a draft release")
    check_report_revision(draft["targetCommitish"], os.environ["GITHUB_SHA"])
    remote = {asset["name"]: asset.get("digest") for asset in draft["assets"]}
    patterns = []
    for name in DOWNLOADS:
        if remote.get(name) != f"sha256:{digests[name]}":
            raise SystemExit(f"Unexpected draft digest for {name}")
        patterns.extend(["--pattern", name])
    directory.mkdir()
    subprocess.run([*release, "download", *target, "--dir", str(directory), *patterns], check=True)


def score(stats: dict[str, int]) -> str:
    """Count engines returning a verdict. Timeouts and unsupported formats are excluded."""
    counts = [stats[key] for key in ("malicious", "suspicious", "harmless", "undetected")]
    if any(type(value) is not int or value < 0 for value in counts) or not sum(counts):
        raise ValueError("VirusTotal returned no usable verdicts")
    return f"{counts[0]}/{sum(counts)}"


class VirusTotal:
    def __init__(self, key: str):
        self.key = key
        self.next_request = 0.0
        self.deadline = time.monotonic() + 20 * 60

    def request(self, url: str, file: Path | None = None) -> dict:
        """Pace all calls, including retries, within the public four-requests-per-minute quota."""
        large = file is not None and file.stat().st_size > DIRECT_LIMIT
        for attempt in range(3):
            # The upload ticket is single-use, including after an interrupted POST.
            address = self.request(f"{API}/files/upload_url")["data"] if large else url
            if not isinstance(address, str) or any(ord(char) <= 32 or ord(char) >= 127 for char in address):
                raise ValueError("Invalid VirusTotal endpoint")
            try:
                target = urlsplit(address)
            except ValueError:
                raise ValueError("Invalid VirusTotal endpoint") from None
            host = target.hostname or ""
            if host not in API_HOSTS and not (large and host == UPLOAD_HOST):
                raise ValueError("Unexpected VirusTotal upload host")
            # Some tickets specify http. Only connect over HTTPS to the validated authority.
            if (
                target.netloc.lower() not in {host, f"{host}:443"}
                or target.scheme not in ({"http", "https"} if large else {"https"})
                or target.fragment
                or not target.path.startswith("/")
                or target.path.startswith("//")
            ):
                raise ValueError("Invalid VirusTotal endpoint")
            time.sleep(max(0, self.next_request - time.monotonic()))
            if time.monotonic() >= self.deadline:
                raise TimeoutError("VirusTotal analysis timed out")
            self.next_request = time.monotonic() + 16
            connection = http.client.HTTPSConnection(host, timeout=90)
            path = target.path + ("?" + target.query if target.query else "")
            try:
                if file is None:
                    connection.request("GET", path, headers={"x-apikey": self.key})
                else:
                    boundary = secrets.token_hex(24)
                    start = (
                        f'--{boundary}\r\nContent-Disposition: form-data; name="file"; filename="{file.name}"\r\n'
                        "Content-Type: application/octet-stream\r\n\r\n"
                    ).encode()
                    end = f"\r\n--{boundary}--\r\n".encode()
                    connection.putrequest("POST", path)
                    connection.putheader("x-apikey", self.key)
                    connection.putheader("Content-Type", f"multipart/form-data; boundary={boundary}")
                    connection.putheader("Content-Length", str(len(start) + file.stat().st_size + len(end)))
                    connection.endheaders(start)
                    with file.open("rb") as stream:
                        connection.send(stream)
                    connection.send(end)
                response = connection.getresponse()
                if file is None and response.status == 404 and re.fullmatch(r"/api/v3/files/[a-f0-9]{64}", path):
                    return {}
                if response.status in {408, 429, 500, 502, 503, 504} and attempt < 2:
                    if response.status == 429:
                        self.next_request = time.monotonic() + 60
                    continue
                if response.status != 200:
                    raise RuntimeError(f"VirusTotal returned HTTP {response.status}")
                return json.load(response)
            except (TimeoutError, ConnectionError, http.client.IncompleteRead):
                if attempt == 2:
                    raise
            finally:
                connection.close()
        raise RuntimeError("VirusTotal quota exhausted")

    def file_report(self, digest: str) -> dict | None:
        report = self.request(f"{API}/files/{digest}")
        if not report:
            return None
        attributes = report["data"]["attributes"]
        if attributes["sha256"] != digest:
            raise ValueError("Unexpected report digest")
        return attributes

    def scan(self, directory: Path, digests: dict[str, str]) -> dict[str, str]:
        for name in DOWNLOADS:
            with (directory / name).open("rb") as stream:
                if hashlib.file_digest(stream, "sha256").hexdigest() != digests[name]:
                    raise ValueError(f"SHA-256 mismatch for {name}")
        scores = {}
        pending = {}
        for name in DOWNLOADS:
            digest = digests[name]
            attributes = self.file_report(digest)
            if attributes is not None:
                if attributes.get("last_analysis_stats"):
                    scores[digest] = score(attributes["last_analysis_stats"])
                else:
                    pending[digest] = None
                continue
            file = directory / name
            pending[digest] = self.request(f"{API}/files", file)["data"]["id"]
        while pending:
            for digest, analysis in list(pending.items()):
                if analysis is None:
                    attributes = self.file_report(digest)
                    if attributes and attributes.get("last_analysis_stats"):
                        scores[digest] = score(attributes["last_analysis_stats"])
                        del pending[digest]
                    continue
                report = self.request(f"{API}/analyses/{analysis}")
                attributes = report["data"]["attributes"]
                if attributes["status"] == "completed":
                    actual = report.get("meta", {}).get("file_info", {}).get("sha256")
                    if actual is None:
                        pending[digest] = None
                        continue
                    if actual != digest:
                        raise ValueError("Unexpected analysis digest")
                    scores[digest] = score(attributes["stats"])
                    del pending[digest]
        return scores


def main() -> None:
    if sys.argv[1] == "check":
        client = VirusTotal(os.environ["VT_API_KEY"])
        # Diagnose changes to the upload service without logging a ticket or contacting the returned host.
        ticket = client.request(f"{API}/files/upload_url")["data"]
        try:
            destination = urlsplit(ticket)
        except ValueError:
            raise ValueError("Invalid upload service address") from None
        host = destination.hostname or ""
        if host not in API_HOSTS | {UPLOAD_HOST}:
            raise ValueError("Unexpected VirusTotal upload host")
        print(f"VirusTotal upload service: {host}")
        digest = "aa63ffe2e30cd34faf22ca516b73759181f85257c596a9d615317105bd0ab835"
        report = client.file_report(digest)
        if report is None:
            raise SystemExit("The published installer report was not found")
        print(f"v0.22.0 Windows Setup: {score(report['last_analysis_stats'])}")
        return
    temp = Path(os.environ["RUNNER_TEMP"])
    directory = temp / "release-downloads"
    digests = json.loads(os.environ["RELEASE_DIGESTS"])
    if set(digests) != set(DOWNLOADS) or not all(re.fullmatch("[a-f0-9]{64}", item) for item in digests.values()):
        raise SystemExit("Expected four SHA-256 values")
    if sys.argv[1] == "fetch":
        fetch(directory, os.environ["RELEASE_VERSION"], digests)
        return
    if sys.argv[1] != "scan" or not os.environ.get("VT_API_KEY"):
        raise SystemExit("Scanning requires the VT_API_KEY repository secret")
    scores = VirusTotal(os.environ["VT_API_KEY"]).scan(directory, digests)
    for name, digest in digests.items():
        print(f"{name} {scores[digest]} https://www.virustotal.com/gui/file/{digest}/detection")
    (temp / "virustotal.json").write_text(json.dumps(scores, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
