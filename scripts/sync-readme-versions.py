#!/usr/bin/env python3
"""Check or sync README.md download table versions against apps/*/package.blood."""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
README = ROOT / "README.md"
APPS_DIR = ROOT / "apps"

PKG_VER_RE = re.compile(r'version:\s*"([^"]+)"')


def read_versions() -> dict[str, str]:
    versions: dict[str, str] = {}
    for pkg in sorted(APPS_DIR.glob("*/package.blood")):
        m = PKG_VER_RE.search(pkg.read_text(encoding="utf-8"))
        if m:
            versions[pkg.parent.name] = m.group(1)
    return versions


def sync(write: bool) -> int:
    versions = read_versions()
    text = README.read_text(encoding="utf-8")
    updated = text
    drift: list[str] = []

    for app, pkg_v in versions.items():
        tag_re = re.compile(
            rf"(releases/tag/{re.escape(app)}-v)([0-9]+\.[0-9]+\.[0-9]+[^\s\)\"`]*)"
        )
        badge_re = re.compile(rf"(\[`v)([0-9]+\.[0-9]+\.[0-9]+[^`]*)(`\]\(https://github\.com/saorsa-labs/x0x-applications/releases/tag/{re.escape(app)}-v)")
        dl_re = re.compile(
            rf"(releases/download/{re.escape(app)}-v)([0-9]+\.[0-9]+\.[0-9]+[^/]*)(/{re.escape(app)}-)([0-9]+\.[0-9]+\.[0-9]+[^-]*)(-)"
        )

        m = badge_re.search(updated)
        if not m:
            drift.append(f"{app}: missing row in README.md (package.blood={pkg_v})")
            continue
        rm_v = m.group(2)
        if rm_v != pkg_v:
            drift.append(f"{app}: README.md={rm_v} != package.blood={pkg_v}")
            if write:
                updated = badge_re.sub(rf"\g<1>{pkg_v}\g<3>", updated)
                updated = tag_re.sub(rf"\g<1>{pkg_v}", updated)
                updated = dl_re.sub(rf"\g<1>{pkg_v}\g<3>{pkg_v}\g<5>", updated)

    if write and updated != text:
        README.write_text(updated, encoding="utf-8")
        print(f"updated README.md for {len(drift)} app(s):")
        for d in drift:
            print(f"  - {d}")
        return 0

    if drift:
        print("README.md version drift detected (run scripts/sync-readme-versions.py --write):")
        for d in drift:
            print(f"  - {d}")
        return 1

    print(f"ok: README.md matches all {len(versions)} app package.blood versions")
    return 0


if __name__ == "__main__":
    mode = sys.argv[1] if len(sys.argv) > 1 else "--check"
    if mode not in ("--check", "--write"):
        print("usage: sync-readme-versions.py [--check|--write]", file=sys.stderr)
        sys.exit(2)
    sys.exit(sync(write=(mode == "--write")))
