# SPDX-License-Identifier: GPL-3.0-or-later
from datetime import date
import json
from subprocess import CompletedProcess

import pytest

from tools import audit_ci


@pytest.fixture
def report():
    return {"dependencies": [
        {"name": "pillow", "version": "13.0.0",
         "vulns": [{"id": "CVE-2026-137940", "fix_versions": []}]},
        {"name": "numpy", "version": "2.5.5", "vulns": []},
    ]}


def test_source_only_exception_expires_and_checks_imagemath_usage(tmp_path, report):
    today = date(2026, 12, 26)
    (tmp_path / "__init__.py").touch()
    assert audit_ci.unused_imagemath_only(report, today, tmp_path)
    assert not audit_ci.unused_imagemath_only(report, date(2027, 2, 1), tmp_path)
    for module in ("ImageMath", "_imagingmath"):
        (tmp_path / "reader.py").write_text(f"from PIL import {module}", encoding="utf-8")
        assert not audit_ci.unused_imagemath_only(report, today, tmp_path)


@pytest.mark.parametrize("change", ["name", "version", "issue", "fix", "other", "skipped"])
def test_only_the_exact_unfixed_finding_is_eligible(tmp_path, report, change):
    (tmp_path / "__init__.py").touch()
    pillow, other = report["dependencies"]
    if change == "name":
        pillow["name"] = "other"
    elif change == "version":
        pillow["version"] = "12.3.0"
    elif change == "issue":
        pillow["vulns"][0]["id"] = "another issue"
    elif change == "fix":
        pillow["vulns"][0]["fix_versions"] = ["13.1.0"]
    elif change == "other":
        other["vulns"].append({"id": "another issue", "fix_versions": []})
    else:
        other["skip_reason"] = "unknown dependency"
    assert not audit_ci.unused_imagemath_only(report, date(2026, 12, 26), tmp_path)


@pytest.mark.parametrize("code, output", [(0, ""), (1, ""), (1, '{"dependencies": []}'), (2, None)])
def test_auditor_errors_cannot_be_treated_as_unused_code(monkeypatch, report, code, output):
    result = CompletedProcess([], code, json.dumps(report) if output is None else output)
    monkeypatch.setattr(audit_ci.subprocess, "run", lambda *args, **kwargs: result)
    assert audit_ci.main("audit-requirements.txt") == code


@pytest.mark.parametrize("component", ["PIL.ImageMath", "_imagingmath.cp312-win_amd64.pyd", None])
def test_release_checks_embedded_and_native_pillow_files(tmp_path, monkeypatch, component):
    import sys
    from types import SimpleNamespace

    modules = {"PIL.Image"}
    (tmp_path / "_imaging.cp312-win_amd64.pyd").touch()
    if component == "PIL.ImageMath":
        modules.add(component)
    elif component:
        (tmp_path / component).touch()
    archive = SimpleNamespace(toc={"PYZ.pyz": ()},
                              open_embedded_archive=lambda name: SimpleNamespace(toc=modules))
    monkeypatch.setitem(sys.modules, "PyInstaller.archive.readers",
                        SimpleNamespace(CArchiveReader=lambda exe: archive))
    if component:
        with pytest.raises(RuntimeError, match="ImageMath"):
            audit_ci.check_frozen_pillow(tmp_path)
    else:
        audit_ci.check_frozen_pillow(tmp_path)
        modules.clear()
        with pytest.raises(RuntimeError, match="Cannot verify"):
            audit_ci.check_frozen_pillow(tmp_path)
