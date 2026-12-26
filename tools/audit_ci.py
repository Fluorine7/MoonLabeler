# SPDX-License-Identifier: GPL-3.0-or-later
"""Audit source-test environments. Release builds run pip-audit directly."""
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


def main(requirements):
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
        print("::warning::Pillow 13.0.0 CVE-2026-137940 affects unused ImageMath operations. "
              "Source tests only, until a fix is listed or 2027-02-01 UTC. Release audit unchanged.")
        return 0
    return result.returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
