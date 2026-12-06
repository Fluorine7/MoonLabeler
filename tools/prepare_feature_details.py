# SPDX-License-Identifier: GPL-3.0-or-later
"""Extract offline naming details for the bundled USGS catalogue.

Run from the repository with the MoonLabeler Python environment:
python -m tools.prepare_feature_details .cache/moon-nomenclature.zip
"""
import argparse
import json
from pathlib import Path

from moonlabeler.sources import USGS_URL, _usgs_catalog_records, _usgs_naming_details, write_json


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args()
    directory = Path(__file__).resolve().parents[1] / "moonlabeler" / "data"
    catalog = json.loads((directory / "catalog.json").read_text(encoding="utf-8"))
    records = dict(_usgs_catalog_records(args.archive))
    features = {}
    for feature in catalog["features"]:
        fid = feature["id"]
        record = records.get(fid)
        if record is None or record["name"] != feature["name"]:
            raise ValueError(f"Archive does not match bundled feature {fid} ({feature['name']})")
        details = _usgs_naming_details(record)
        if any(details.values()):
            features[fid] = details
    write_json(directory / "feature_details.json", {
        "source": USGS_URL,
        "catalog_downloaded_utc": catalog["downloaded_utc"],
        "features": features,
    })
    print(f"{len(features)} catalogue entries with naming details")


if __name__ == "__main__":
    main()
