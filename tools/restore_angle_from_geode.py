#!/usr/bin/env python3
"""Restore the exact ANGLE payload from a known-good Geode archive.

Usage:
  python3 tools/restore_angle_from_geode.py NEW_BUILD.geode KNOWN_GOOD.geode

Only the four ANGLE shared libraries and ANGLE license entry are copied.
All other entries (including the newly built mod native library) remain from
NEW_BUILD.geode. The source ANGLE payload is SHA-256 pinned to the audited
2.4.8 archive; the script refuses any mismatch.
"""
from __future__ import annotations

import hashlib
import sys
import tempfile
import zipfile
from pathlib import Path

EXPECTED = {
    "libfeature_support_angle.so": "8e4a743356418e8a955cdff00b923278f28ea786f3afe9dd83fdb0707b610930",
    "libGLESv2_angle.so": "410ebaee62b0fc397130723bfe686858135dff33a86bf7b29f83ea1f1f603d92",
    "libGLESv1_CM_angle.so": "9cc7ae97827fcc29f6bb4e1de1a6fa8a56a8c91d1ffc186814f976ec402d3b59",
    "libEGL_angle.so": "72e2b7ef0e01da3aa7e458b29f88e93d665fd12f20a1248cb527c8b29c96352a",
}
LICENSE_NAME = "ANGLE-LICENSE"
MOD_PREFIX = "resources/tiromixo2013.bettervisuals-gsr/angle/"


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    target, reference = map(Path, sys.argv[1:])
    if target.resolve() == reference.resolve():
        print("Target and reference must be different archives.", file=sys.stderr)
        return 2
    with zipfile.ZipFile(reference, "r") as src:
        source_entries = {}
        for name, expected in EXPECTED.items():
            path = MOD_PREFIX + name
            data = src.read(path)
            actual = sha256(data)
            if actual != expected:
                raise SystemExit(f"Refusing ANGLE mismatch: {name}: {actual}")
            source_entries[path] = data
        license_path = MOD_PREFIX + LICENSE_NAME
        source_entries[license_path] = src.read(license_path)

    with zipfile.ZipFile(target, "r") as original:
        infos = original.infolist()
        contents = {info.filename: original.read(info.filename) for info in infos}
    missing = set(source_entries) - set(contents)
    if missing:
        raise SystemExit("Build archive is missing ANGLE entries: " + ", ".join(sorted(missing)))
    contents.update(source_entries)

    with tempfile.NamedTemporaryFile(dir=target.parent, suffix=".geode", delete=False) as tmp:
        temp_path = Path(tmp.name)
    try:
        with zipfile.ZipFile(temp_path, "w") as out:
            for info in infos:
                out.writestr(info, contents[info.filename])
        temp_path.replace(target)
    finally:
        if temp_path.exists():
            temp_path.unlink()

    with zipfile.ZipFile(target, "r") as check:
        for name, expected in EXPECTED.items():
            actual = sha256(check.read(MOD_PREFIX + name))
            if actual != expected:
                raise SystemExit(f"Post-write verification failed: {name}: {actual}")
    print("PASS: exact audited ANGLE binaries restored; new mod payload preserved.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
