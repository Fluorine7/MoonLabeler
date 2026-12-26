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
