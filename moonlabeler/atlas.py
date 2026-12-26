# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Fluorine Zhu
"""Offline LROC albedo reference projected into the supplied JPL view.

Image feature correspondences establish a map pose, not individually detected
named craters. The bundled map's source and recompression are documented in
data/moon_albedo_2k.provenance.json and THIRD_PARTY_NOTICES.md.
"""
from pathlib import Path

from .tasks import check_cancelled
from ._opencv import cv2
import numpy as np
from PIL import Image

from .geometry import MOON_RADIUS_KM, surface_vectors
from .identification import IdentificationError, IdentificationResult
from .pose_refinement import refine_view
from .registration import auto_register, transform_points, prepare_registration_photo
from .recognition_mask import mask_kwargs


def render_atlas(geometry, size=1600):
    with Image.open(Path(__file__).parent / "data/moon_albedo_2k.jpg") as source:
        texture = np.asarray(source.convert("RGB"))
    scale, center = size*.47, (size-1)/2
    reference = np.zeros((size, size, 3), np.uint8)
    for first in range(0, size, 64):
        check_cancelled()
        x, y = np.meshgrid(np.arange(size), np.arange(first, min(size, first+64)))
        points = np.column_stack(((x.ravel()-center)/scale, (y.ravel()-center)/scale))
        lat, lon, disk = geometry.unproject(points)
        mx = np.nan_to_num((lon+180)/360*texture.shape[1]-.5).astype(np.float32).reshape(x.shape)
        my = np.nan_to_num((90-lat)/180*texture.shape[0]-.5).astype(np.float32).reshape(x.shape)
        color = cv2.remap(texture, mx, my, cv2.INTER_LINEAR, borderMode=cv2.BORDER_WRAP)
        vectors = surface_vectors(lat, lon)
        incidence = np.maximum(vectors @ geometry.sun, 0)
        emission = np.maximum(vectors @ geometry.observer, 0)
        light = np.sqrt(np.clip(2*incidence/(incidence+emission+1e-8), 0, 1))
        light[~disk] = 0
        reference[first:first+x.shape[0]] = (color*light.reshape(x.shape+(1,))).astype(np.uint8)
    matrix = np.array([[scale, 0., center], [0., scale, center]])
    return reference, matrix


def _photographed_limb(image, matrix, geometry=None, *, photo_mask=None):
    """Measure a long outer arc in a moon-sized crop, ignoring canvas padding."""
    from .limb import fit_lunar_limb  # limb also uses render_atlas
    scale = np.linalg.norm(matrix[:, 0])
    center = matrix[:, 2]
    height, width = image.shape[:2]
    if scale < 50:
        return None
    if np.any(center-scale < 0) or np.any(center+scale >= [width, height]):
        # A dark hemisphere need not be in the frame. Only license this crop
        # when the independently supplied phase predicts a long bright outer
        # arc almost entirely in frame; short polar fields still fail below.
        if geometry is None:
            return None
        angles = np.linspace(0, 2*np.pi, 720, endpoint=False)
        circle = np.column_stack((np.cos(angles), np.sin(angles)))
        lat, lon, _ = geometry.unproject(circle*.999)
        margin = .02 if np.dot(geometry.observer, geometry.sun) > .98 else .15
        illuminated = surface_vectors(lat, lon) @ geometry.sun > margin
        pixels = transform_points(matrix, circle)
        inside = ((pixels[:, 0] > 3) & (pixels[:, 0] < width-4)
                  & (pixels[:, 1] > 3) & (pixels[:, 1] < height-4))
        if illuminated.sum() < 240 or inside[illuminated].mean() < .95:
            return None
    lower = np.maximum(np.floor(center-1.1*scale).astype(int), 0)
    upper = np.minimum(np.ceil(center+1.1*scale).astype(int), [width, height])
    try:
        crop = image[lower[1]:upper[1], lower[0]:upper[0]]
        crop_mask = photo_mask.cropped(lower, crop.shape, image.shape) if photo_mask is not None else None
        measured_center, radius, rms, count = fit_lunar_limb(crop, **mask_kwargs(crop_mask))
    except IdentificationError:
        return None
    return measured_center+lower, radius, rms, count


def _limb_error(matrix, geometry, limb):
    center, radius, _, _ = limb
    predicted_radius = np.linalg.norm(matrix[:, 0])/np.sqrt(1-(MOON_RADIUS_KM/geometry.distance_km)**2)
    # Radial RMS over a complete circle, to first order in the small displacement.
    return float(np.hypot(np.linalg.norm(matrix[:, 2]-center)/np.sqrt(2), predicted_radius-radius))


def _refine_atlas_pose(image, geometry, matrix, projection, match, limb):
    if match.source_points is None or match.target_points is None:
        return None
    source, target = match.source_points, match.target_points
    inverse = np.linalg.inv(np.vstack((projection, [0., 0., 1.])))[:2]
    model = transform_points(inverse, source)
    keep = np.linalg.norm(model, axis=1) < .92
    source, target, model = source[keep], target[keep], model[keep]
    # Multiple SIFT orientations at one point are one observation, not evidence
    # for separate held-out terrain. Keep at most 1000 distributed observations.
    _, indices = np.unique(np.rint(np.column_stack((source, target))*8), axis=0, return_index=True)
    indices.sort()
    if len(indices) > 1000:
        indices = indices[np.linspace(0, len(indices)-1, 1000).astype(int)]
    target, model = target[indices], model[indices]
    scale = np.linalg.norm(matrix[:, 0])
    height, width = image.shape[:2]
    lower = np.maximum(matrix[:, 2]-scale, 0.)
    upper = np.minimum(matrix[:, 2]+scale, [width, height])
    if np.any(upper <= lower):
        return None
    # Spatial validation covers the observed lunar field, not its black margins.
    # Bound the working resolution so high-resolution photographs cost no more.
    factor = min(1., 1200/max(upper-lower))
    working = matrix.copy()*factor
    working[:, 2] -= lower*factor
    source = transform_points(working, model)
    target = (target-lower)*factor
    shape = tuple((upper-lower)[::-1]*factor)
    result = refine_view(geometry, working, source, target, shape,
                         max_view_offset_deg=3. if limb is not None else 1.25)
    if result is None:
        return None
    result.matrix /= factor
    result.matrix[:, 2] += lower
    result.rms_px /= factor
    for key in ('validation_before_px', 'validation_after_px'):
        result.details[key] /= factor
    for fold in result.details['validation_folds']:
        fold['before_px'] /= factor
        fold['after_px'] /= factor
    if limb is not None:
        before = _limb_error(matrix, geometry, limb)
        after = _limb_error(result.matrix, result.geometry, limb)
        tolerance = max(2.5, limb[1]*.006, limb[2]*3)
        if after > tolerance or (np.linalg.norm(result.details['view_offset_deg']) > 1.25 and after > before*.85):
            return None
        result.details.update(limb_before_px=before, limb_after_px=after,
                              limb_fit_rms_px=limb[2], limb_samples=limb[3])
    return result


def _eyepiece_or_raise(image, geometry, projection, match, message, limb=None, *, reference=None,
                       allow_eyepiece=True, prepared_photo=None, photo_mask=None, cache=None):
    if not allow_eyepiece:
        raise IdentificationError(f"{message}\n相机直拍模式未启用目镜畸变校正。")
    from .eyepiece import identify_eyepiece
    def finish(result, observations):
        if cache is None:
            return result
        from .eyepiece_refinement import refine_eyepiece_edges
        return refine_eyepiece_edges(image, geometry, projection, observations, result, cache,
                                    prepared_photo=prepared_photo, **mask_kwargs(photo_mask))
    try:
        return finish(identify_eyepiece(image, geometry, projection, match, limb=limb, **mask_kwargs(photo_mask)), match)
    except IdentificationError as exc:
        original_error = str(exc)
    # One bounded retry after a strong coarse match and observed long limb.
    # Successful photos never pay for this pass. Re-extracted points must pass
    # the same optical, spatial-holdout and independent limb checks as before.
    if reference is not None and limb is not None and match.inliers >= 64:
        from .registration import realign_registration_matches
        try:
            rematch = realign_registration_matches(reference, image, match, prepared_photo=prepared_photo,
                                                   **mask_kwargs(photo_mask))
            if rematch.mirrored == match.mirrored:
                camera = (np.vstack((rematch.matrix, [0., 0., 1.])) @
                          np.vstack((projection, [0., 0., 1.])))[:2]
                observed = _photographed_limb(image, camera, geometry, **mask_kwargs(photo_mask))
                if observed is not None:
                    result = identify_eyepiece(image, geometry, projection, rematch, limb=observed,
                                               **mask_kwargs(photo_mask))
                    result.method += ' / rigid-aligned rematch'
                    return finish(result, rematch)
        except ValueError:
            pass
    raise IdentificationError(f"{message}\n{original_error}") from None


def _border_caption_area(stats, main, shape):
    """Count small glyph-like components in border rows outside the search ROI.

    No pixels are erased. A second substantial object, interior markings, or
    an isolated logo do not qualify as a caption. Ambiguous cases keep the
    original foreground-dominance requirement.
    """
    x, y, w, h, area = stats[main]
    pad = .15*max(w, h)
    sx, sy, sw, sh, sa = stats.T
    outside = ((sx+sw < x-pad) | (sx > x+w+pad)
               | (sy+sh < y-pad) | (sy > y+h+pad))
    small = (outside & (sa < .03*area) & (sw < .30*min(w, h))
             & (sh < .30*min(w, h)))
    small[0] = False  # Connected-component background is not a glyph.
    ignored = set()
    # Horizontal captions along top/bottom, and their rotated counterparts.
    for vertical in (False, True):
        px, py, pw, ph = (sy, sx, sh, sw) if vertical else (sx, sy, sw, sh)
        extent = shape[1] if vertical else shape[0]
        border = (py+ph < .15*extent) | (py > .85*extent)
        indices = np.flatnonzero(small & border & (ph < .22*min(w, h)))
        # Bound work for noisy borders; conservative fallback to full-frame.
        if len(indices) > 256:
            continue
        for seed in indices:
            aligned = indices[(np.abs(py[indices]+ph[indices]/2-py[seed]-ph[seed]/2)
                               < .5*ph[seed])
                              & (ph[indices] >= .5*ph[seed])
                              & (ph[indices] <= 2*ph[seed])]
            aligned = aligned[np.argsort(px[aligned])]
            groups = np.split(aligned, np.flatnonzero(
                px[aligned[1:]]-px[aligned[:-1]]-pw[aligned[:-1]] > 3*ph[seed])+1)
            for group in groups:
                if len(group) < 4:
                    continue
                span = max(px[group]+pw[group])-min(px[group])
                height = max(py[group]+ph[group])-min(py[group])
                if span >= 3*height and sa[group].sum() >= .06*span*height:
                    ignored.update(group.tolist())
    removed = int(sa[list(ignored)].sum()) if ignored else 0
    return removed if removed <= .30*area else 0


def _compact_lunar_field(image, *, photo_mask=None):
    """Find a small isolated bright field; never crop ordinary or partial fields.

    This is only a search window, not a lunar-limb measurement. Texture and
    geometry validation still establish whether the object is the Moon.
    """
    height, width = image.shape[:2]
    factor = min(1., 800/max(height, width))
    small = cv2.resize(image, (round(width*factor), round(height*factor)),
                       interpolation=cv2.INTER_AREA)
    gray = cv2.cvtColor(small, cv2.COLOR_RGB2GRAY) if small.ndim == 3 else small
    mask = (gray > 30).astype(np.uint8)
    if photo_mask is not None:
        mask[photo_mask.raster(gray.shape) == 0] = 0
    count, _, stats, _ = cv2.connectedComponentsWithStats(mask)
    if count < 2:
        return None
    main = 1+np.argmax(stats[1:, cv2.CC_STAT_AREA])
    x, y, w, h, area = stats[main]
    sh, sw = gray.shape
    # Refuse multiple bright regions, clipped objects, specks and large fields.
    if (area < .005*sw*sh
            or w*h > .10*sw*sh or max(w, h) > .45*min(sw, sh)
            or not .5 < w/h < 2 or min(w, h)/factor < 160
            or x <= 1 or y <= 1 or x+w >= sw-1 or y+h >= sh-1):
        return None
    foreground = int(mask.sum())
    if area < .95*foreground:
        foreground -= _border_caption_area(stats, main, gray.shape)
        if area < .95*foreground:
            return None
    pad = .15*max(w, h)
    lower = np.maximum(np.floor((np.array([x, y])-pad)/factor).astype(int), 0)
    upper = np.minimum(np.ceil((np.array([x+w, y+h])+pad)/factor).astype(int), [width, height])
    return image[lower[1]:upper[1], lower[0]:upper[0]], lower


def identify_from_atlas(image, geometry, *, allow_eyepiece=True, photo_mask=None, cache=None):
    """No supplied region, camera angle, mirror, scale or feature names."""
    compact = _compact_lunar_field(image, **mask_kwargs(photo_mask))
    if compact is not None:
        field, origin = compact
        crop_mask = photo_mask.cropped(origin, field.shape, image.shape) if photo_mask is not None else None
        try:
            result = _identify_atlas_field(field, geometry, allow_eyepiece=allow_eyepiece,
                                           cache=cache, **mask_kwargs(crop_mask))
        except IdentificationError:
            pass  # Preserve the full-frame search if the isolated field fails.
        else:
            # All public coordinates remain in the untouched original image.
            result.matrix[:, 2] += origin
            if result.lens_distortion is not None:
                result.lens_distortion = dict(result.lens_distortion)
                result.lens_distortion['center'] = (
                    np.asarray(result.lens_distortion['center'])+origin).tolist()
            result.method += " / compact lunar field"
            return result
    return _identify_atlas_field(image, geometry, allow_eyepiece=allow_eyepiece, cache=cache, **mask_kwargs(photo_mask))


def _atlas_contains_foreground(image, matrix, *, photo_mask=None):
    gray = cv2.cvtColor(image, cv2.COLOR_RGB2GRAY) if image.ndim == 3 else image
    height, width = gray.shape
    sample_height = round(height*.93)
    sample = cv2.resize(gray[:sample_height], (60, 54), interpolation=cv2.INTER_AREA)
    yy, xx = np.nonzero(sample > 30)
    foreground = np.column_stack(((xx+.5)*width/60, (yy+.5)*sample_height/54))
    if photo_mask is not None:
        foreground = foreground[photo_mask.allows(foreground, image.shape)]
    if not len(foreground):
        return True
    inverse = np.linalg.inv(np.vstack((matrix, [0., 0., 1.])))[:2]
    return (np.linalg.norm(transform_points(inverse, foreground), axis=1) < 1.015).mean() >= .95


def _recover_partial_atlas(image, geometry, reference, projection, prepared, *, photo_mask=None):
    """Reproject a bright partial field, using the coarse fit only to propose a view."""
    height, width = image.shape[:2]
    long_side = max(height, width)
    if long_side < 1024 or geometry.observer @ geometry.sun < .8:
        return None
    factor = 512/long_side
    small_size = (round(width*factor), round(height*factor))
    if not min(small_size):
        return None
    check_cancelled()
    small = cv2.resize(image, small_size, interpolation=cv2.INTER_AREA)
    exclusions = mask_kwargs(photo_mask)
    seed = auto_register(reference, small, **exclusions)
    atlas_matrix = np.vstack((projection, [0., 0., 1.]))
    camera = seed.matrix @ atlas_matrix
    if (seed.inliers < max(80, .45*seed.matches) or seed.coverage < .25
            or np.linalg.norm(camera[:, 0]) <= .65*max(small.shape[:2])):
        return None

    # Rigid inliers favour the locally aligned part of this field. Nearby
    # mutual matches can test a physical shift on held-out terrain elsewhere.
    source, target = seed.source_matches, seed.target_matches
    if source is None or target is None:
        return None
    model = transform_points(np.linalg.inv(atlas_matrix)[:2], source)
    predicted = transform_points(seed.matrix, source)
    nearby = (np.linalg.norm(model, axis=1) < .92) & (np.linalg.norm(predicted-target, axis=1) < 10)
    source, predicted, target = source[nearby], predicted[nearby], target[nearby]
    # Repeated descriptor orientations at either pixel are one observation.
    _, unique_source = np.unique(np.rint(source*8), axis=0, return_index=True)
    _, unique_target = np.unique(np.rint(target[unique_source]*8), axis=0, return_index=True)
    unique = np.sort(unique_source[unique_target])
    if len(unique) > 1000:
        unique = unique[np.linspace(0, len(unique)-1, 1000).astype(int)]
    check_cancelled()
    fit = refine_view(geometry, camera, predicted[unique], target[unique], small.shape,
                      max_view_offset_deg=3.)
    if fit is None:
        return None
    details = fit.details
    if (details["validation_after_px"] > min(1.5, .75*details["validation_before_px"])
            or sum(fold["count"] for fold in details["validation_folds"]) < 80):
        return None

    # The accepted pose and pixel residuals come from fresh rigid matches
    # against a re-rendered atlas, with unchanged original-photo descriptors.
    rendered, projection = render_atlas(fit.geometry)
    fresh = auto_register(rendered, image, prepared_photo=prepared, **exclusions)
    if (fresh.mirrored != seed.mirrored or fresh.inliers < max(80, .60*fresh.matches)
            or fresh.coverage < .30):
        return None
    from .terrain_identification import _pose_difference, terrain_agreement
    atlas_matrix = np.vstack((projection, [0., 0., 1.]))
    matrix = fresh.matrix @ atlas_matrix
    scale = np.array([small.shape[1]/width, small.shape[0]/height])
    working = fresh.matrix*scale[:, None]
    working[:, 2] += (scale-1)*.5  # Map original pixel centres to the resized photograph.
    if _pose_difference(fit.matrix, working @ atlas_matrix, small.shape) > 2:
        return None
    if not _atlas_contains_foreground(image, matrix, **exclusions):
        return None
    limb = _photographed_limb(image, matrix, fit.geometry, **exclusions)
    if limb is not None and _limb_error(matrix, fit.geometry, limb) > max(3., limb[1]*.008, limb[2]*4):
        return None
    check_cancelled()
    light, detail = terrain_agreement(cv2.cvtColor(rendered, cv2.COLOR_RGB2GRAY), small, working,
                                      require_match=False, **exclusions)
    if light < .60 or detail < .35:
        return None
    details.update(working_shape=list(small.shape[:2]), light_correlation=light, detail_correlation=detail)
    return IdentificationResult(matrix, [], fresh.rms_px, float(fresh.inliers), 0,
                                "LROC albedo / spatially validated partial field / JPL projection",
                                fresh.inliers, fresh.coverage, texture_correlation=detail,
                                projection_geometry=fit.geometry, refinement=details)


def _identify_atlas_field(image, geometry, *, allow_eyepiece=True, photo_mask=None, cache=None):
    reference, projection = render_atlas(geometry)
    # Scope features to this unchanged search image. Crops and later searches
    # get their own preparation; only a reference reorientation reuses it.
    prepared = prepare_registration_photo(image, **mask_kwargs(photo_mask))
    try:
        match = auto_register(reference, image, prepared_photo=prepared, **mask_kwargs(photo_mask))
        # The blind map search needs stronger evidence than manual region matching.
        if match.inliers < 24 or match.inliers/match.matches < .45:
            raise IdentificationError("纹理对应点太少或过于集中，未采用配准。")
    except ValueError:
        try:
            recovered = _recover_partial_atlas(image, geometry, reference, projection, prepared,
                                               **mask_kwargs(photo_mask))
        except ValueError:
            recovered = None
        if recovered is not None:
            return recovered
        raise
    matrix = (np.vstack((match.matrix, [0., 0., 1.])) @ np.vstack((projection, [0., 0., 1.])))[:2]
    limb = _photographed_limb(image, matrix, geometry, **mask_kwargs(photo_mask))
    coverage = match.coverage
    if limb is not None:
        # An independently measured whole-Moon arc licenses measuring spatial
        # evidence in a Moon-sized field rather than its surrounding black sky.
        area = image.shape[0]*image.shape[1]
        coverage *= area/min(area, 4*limb[1]**2)
    if coverage < .04:
        raise IdentificationError("纹理对应点太少或过于集中，未采用配准。")
    refined = _refine_atlas_pose(image, geometry, matrix, projection, match, limb)
    if refined is not None:
        matrix = refined.matrix
    effective_geometry = refined.geometry if refined is not None else geometry
    if limb is not None and _limb_error(matrix, effective_geometry, limb) > max(3., limb[1]*.008, limb[2]*4):
        return _eyepiece_or_raise(image, geometry, projection, match, "纹理配准与照片月缘不一致，未采用配准。", limb,
                                  reference=reference, allow_eyepiece=allow_eyepiece, prepared_photo=prepared,
                                  cache=cache, **mask_kwargs(photo_mask))
    if not _atlas_contains_foreground(image, matrix, **mask_kwargs(photo_mask)):
        return _eyepiece_or_raise(image, geometry, projection, match, "纹理配准与照片中的月盘范围不一致。", limb,
                                  reference=reference, allow_eyepiece=allow_eyepiece, prepared_photo=prepared,
                                  cache=cache, **mask_kwargs(photo_mask))
    method = "LROC albedo / symmetric SIFT / JPL projection"
    if refined is not None:
        method += " / spatially validated view refinement"
    return IdentificationResult(matrix, [], refined.rms_px if refined is not None else match.rms_px,
                                float(match.inliers), 0, method, match.inliers, match.coverage,
                                projection_geometry=refined.geometry if refined is not None else None,
                                refinement=refined.details if refined is not None else None)
