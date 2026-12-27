# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit test or release dependencies. Releases also inspect the frozen app."""
import argparse
from datetime import date, datetime, timezone
import json
from pathlib import Path
import subprocess
import sys


def unused_imagemath_only(report, today, package):
    # https://github.com/python-pillow/Pillow/security/advisories/GHSA-rr9w-vmjp-9cg9
    # Remove this exception when Pillow 13.1.0 ships. The advisory requires
    # ImageMath arithmetic, not just decoding TIFF files with Pillow.
    if today >= date(2027, 2, 1) or not (package / "__init__.py").is_file():
        return False
    findings = []
    for dep in report["dependencies"]:
        if "skip_reason" in dep:
            return False
        for issue in dep["vulns"]:
            findings.append((dep["name"].lower(), dep["version"], issue["id"], issue["fix_versions"]))
    if findings != [("pillow", "13.0.0", "CVE-2026-137940", [])]:
        return False
    for path in package.rglob("*.py"):
        source = path.read_text(encoding="utf-8").lower()
        if "imagemath" in source or "_imagingmath" in source:
            return False
    return True


def check_frozen_pillow(bundle):
    """Check the shipped files and the actual PyInstaller archives, not just the spec."""
    from PyInstaller.archive.readers import CArchiveReader

    exe = (bundle / "Contents/MacOS/MoonLabeler" if bundle.suffix == ".app"
           else bundle / "MoonLabeler.exe")
    archive = CArchiveReader(str(exe))
    modules = set()
    for name in archive.toc:
        if name.lower().endswith(".pyz"):
            modules.update(archive.open_embedded_archive(name).toc)
    files = [path.name.lower() for path in bundle.rglob("*") if path.is_file()]
    if "PIL.Image" not in modules or not any(name.startswith("_imaging.") for name in files):
        raise RuntimeError("Cannot verify Pillow in this application")
    for name in [*modules, *archive.toc, *files]:
        if "imagemath" in name.lower() or "_imagingmath" in name.lower():
            raise RuntimeError(f"Unexpected Pillow ImageMath component in release: {name}")
    print("Verified Pillow and absence of ImageMath and its native extension in the frozen app")


def main(requirements, bundle=None):
    if bundle is not None:
        check_frozen_pillow(bundle)
    result = subprocess.run(
        [sys.executable, "-m", "pip_audit", "--disable-pip", "--no-deps", "--strict",
         "--format=json", "--desc=off", "-r", requirements],
        stdout=subprocess.PIPE, encoding="utf-8",
    )
    if result.returncode == 0:
        return 0
    print(result.stdout)
    package = Path(__file__).resolve().parents[1] / "moonlabeler"
    if result.returncode == 1 and result.stdout and unused_imagemath_only(
        json.loads(result.stdout), datetime.now(timezone.utc).date(), package
    ):
        reason = ("ImageMath is absent from the verified bundle" if bundle is not None
                  else "Source tests do not use ImageMath")
        print(f"::warning::Pillow 13.0.0 CVE-2026-137940. {reason}. "
              "Temporary until a fix is listed or 2027-02-01 UTC.")
        return 0
    return result.returncode


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("requirements")
    parser.add_argument("--bundle", type=Path, help="Required for release builds")
    args = parser.parse_args()
    sys.exit(main(args.requirements, args.bundle))
