# SPDX-License-Identifier: GPL-3.0-or-later
"""Blind albedo registration of a large lunar field without a full limb."""
from datetime import datetime, timezone
from pathlib import Path

import numpy as np
import pytest

from moonlabeler import terrain_identification
from moonlabeler.atlas import identify_from_atlas, render_atlas
from moonlabeler.geometry import Geometry, compute_geometry, unit
from moonlabeler.pose_refinement import shifted_geometry
from moonlabeler.registration import transform_points
from moonlabeler.sources import load_catalog, read_image


@pytest.fixture(scope="module")
def partial_field():
    geometry = Geometry(np.array([1., 0., 0.]), np.array([0., 1., 0.]),
                        np.array([0., 0., 1.]), unit([.95, -.21, .12]),
                        384400., "2025-08-03T15:00:00+00:00")
    geometry = shifted_geometry(geometry, [4., -3.])
    actual = shifted_geometry(geometry, [-2.4, 0.])
    reference, projection = render_atlas(actual, size=4000)
    origin = np.array([2010, 1150])
    x, y = origin
    return geometry, actual, reference[y:y+1350, x:x+1800].copy(), origin, projection


@pytest.mark.parametrize("mirrored", [False, True])
def test_large_partial_view_registers_with_fresh_rigid_matches(partial_field, mirrored):
    geometry, actual, photo, origin, projection = partial_field
    image = np.ascontiguousarray(photo[:, ::-1]) if mirrored else photo
    result = identify_from_atlas(image, geometry)
    assert result.projection_geometry.utc == geometry.utc
    assert result.lens_distortion is None
    assert (np.linalg.det(result.matrix[:, :2]) < 0) == mirrored
    assert result.image_inliers >= 200 and result.coverage >= .65 and result.rms_px < 3
    evidence = result.refinement
    np.testing.assert_allclose(evidence["view_offset_deg"], [-2.4, 0.], atol=.15)
    assert len(evidence["validation_folds"]) >= 4
    assert evidence["validation_after_px"] < .75*evidence["validation_before_px"]
    assert evidence["detail_correlation"] > .65

    points = np.array([(x, y) for x in (150., 900., 1650.) for y in (150., 675., 1200.)])
    atlas_points = points.copy()
    if mirrored:
        atlas_points[:, 0] = photo.shape[1]-1-atlas_points[:, 0]
    model = (atlas_points+origin-projection[:, 2])/projection[0, 0]
    lat, lon, visible = actual.unproject(model)
    assert visible.all()
    estimated = transform_points(result.matrix, result.projection_geometry.project(lat, lon)[0])
    assert np.max(np.linalg.norm(estimated-points, axis=1)) < 4


def test_partial_view_rejects_a_direction_outside_correction_bound(partial_field):
    geometry, _, photo, _, _ = partial_field
    with pytest.raises(ValueError):
        identify_from_atlas(photo, shifted_geometry(geometry, [2.4, 0.]))


def test_partial_view_rejects_texture_mismatch_after_rematching(partial_field, monkeypatch):
    geometry, _, photo, _, _ = partial_field
    agreement = terrain_identification.terrain_agreement
    checked = []

    def disagree(*args, **kwargs):
        light, detail = agreement(*args, **kwargs)
        checked.append(detail)
        return light, .1

    monkeypatch.setattr(terrain_identification, "terrain_agreement", disagree)
    with pytest.raises(ValueError):
        identify_from_atlas(photo, geometry)
    assert len(checked) == 1 and checked[0] > .65


def test_mare_tranquillitatis_photo_places_independent_crater_centres():
    root = Path(__file__).resolve().parents[1]
    photo = root/"20261222.jpg"
    cache = root/".cache"
    kernels = ("de421.bsp", "moon_080317.tf", "pck00008.tpc", "moon_pa_de421_1900-2050.bpc")
    if not photo.is_file() or not all((cache/"ephemeris"/name).is_file() for name in kernels):
        pytest.skip("Local photograph and cached ephemerides required")
    geometry = compute_geometry(datetime(2026, 12, 22, 15, tzinfo=timezone.utc), cache/"ephemeris")
    result = identify_from_atlas(read_image(photo), geometry)
    assert result.projection_geometry.utc == geometry.utc
    assert result.image_inliers >= 200 and result.coverage >= .65 and result.rms_px < 6
    # Approximate visible crater centres in the original image, withheld from recognition.
    pixels = {"Daniell": (368, 1024), "Posidonius": (666, 1094), "Plinius": (2090, 1816),
              "Ross": (2400, 2082), "Godin": (2935, 3542), "Theophilus": (5000, 2635)}
    features = {f["name"]: f for f in load_catalog(cache) if f["name"] in pixels}
    for name, expected in pixels.items():
        feature = features[name]
        point, visible, _ = result.projection_geometry.project([feature["lat"]], [feature["lon"]])
        assert visible[0] and np.linalg.norm(transform_points(result.matrix, point)[0]-expected) < 16, name
