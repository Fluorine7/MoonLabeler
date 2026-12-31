// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Fluorine Zhu
#pragma once

namespace moon::terrain {

// One shader body for Metal and Direct3D, following terrain.wgsl. Heights are
// signed LOLA samples or NPZ kilometres. A result of 256 asks the CPU to
// resolve a projection, shadow or quantisation boundary in double precision.
inline constexpr char shader[] =
#ifdef MOON_TERRAIN_METAL
R"GPU(
#include <metal_stdlib>
using namespace metal;
#define GRID_ARG device const float *dem,
#define GRID dem,
#define ABS fabs
#define ENTRY kernel void moon_terrain(device const float *dem [[buffer(0)]], \
    device const float *coords [[buffer(1)]], device const float *params [[buffer(2)]], \
    device uint *result [[buffer(3)]], uint3 tid [[thread_position_in_grid]])
)GPU"
#else
R"GPU(
StructuredBuffer<float> dem : register(t0);
StructuredBuffer<float> coords : register(t1);
StructuredBuffer<float> params : register(t2);
RWStructuredBuffer<uint> result : register(u0);
#define GRID_ARG
#define GRID
#define ABS abs
#define ENTRY [numthreads(256, 1, 1)] void moon_terrain(uint3 tid : SV_DispatchThreadID)
)GPU"
#endif
R"GPU(
#define INVALID_HEIGHT (-1e30f)
float sample_grid(GRID_ARG int xbase, int ybase, float fx, float fy,
                  int rows, int cols, float scale) {
    int dx = int(floor(fx)), dy = int(floor(fy));
    fx -= float(dx); fy -= float(dy);
    // xbase is already wrapped on the CPU. Slope samples and local
    // shadow offsets can cross the longitude seam at most once.
    int x0 = xbase+dx, y0 = ybase+dy;
    if (x0 < 0) x0 += cols;
    if (x0 >= cols) x0 -= cols;
    if (y0 < -1 || (y0 == -1 && fy < .5f) || y0 >= rows || (y0 == rows-1 && fy > .5f))
        return INVALID_HEIGHT;
    if (y0 < 0) { y0 = 0; fy = 0; }
    if (y0 >= rows-1) { y0 = rows-1; fy = 0; }
    int x1 = x0+1 == cols ? 0 : x0+1, y1 = min(y0+1, rows-1);
    return ((1-fx)*(1-fy)*dem[y0*cols+x0] + fx*(1-fy)*dem[y0*cols+x1]
          + (1-fx)*fy*dem[y1*cols+x0] + fx*fy*dem[y1*cols+x1])*scale;
}

ENTRY {
    uint i = tid.x;
    if (i >= uint(params[26])) return;
    float lat = coords[6*i], lon = coords[6*i+1];
    if (lat > 90.f) { result[i] = 0; return; }
    // Longitude becomes ill-conditioned near the poles.
    uint repair = ABS(lat) > 85.f ? 256u : 0u;
    int rows = int(params[0]), cols = int(params[1]);
    float ppd = params[4], scale = params[5];
    float radius0 = params[6], ceiling = params[7];
    float3 sun = float3(params[8], params[9], params[10]);
    float3 observer = float3(params[11], params[12], params[13]);
    float rad = 0.017453292519943295f;
    float a = lat*rad, b = lon*rad;
    float3 radial = float3(cos(a)*cos(b), cos(a)*sin(b), sin(a));
    int xbase = int(coords[6*i+2]), ybase = int(coords[6*i+3]);
    float fx = coords[6*i+4], fy = coords[6*i+5];
    float height = sample_grid(GRID xbase, ybase, fx, fy, rows, cols, scale);
    float hn = sample_grid(GRID xbase, ybase, fx, fy-.5f, rows, cols, scale);
    float hs = sample_grid(GRID xbase, ybase, fx, fy+.5f, rows, cols, scale);
    float he = sample_grid(GRID xbase, ybase, fx+.5f, fy, rows, cols, scale);
    float hw = sample_grid(GRID xbase, ybase, fx-.5f, fy, rows, cols, scale);
    if (min(min(min(hn, hs), min(he, hw)), height) == INVALID_HEIGHT) {
        result[i] = repair; return;
    }
    float resolution = rad*radius0/ppd;
    float vertical = (hn-hs)/resolution;
    float horizontal = (he-hw)/(resolution*max(cos(a), 1e-6f));
    float3 east = float3(-sin(b), cos(b), 0);
    float3 northward = float3(-sin(a)*cos(b), -sin(a)*sin(b), cos(a));
    float3 normal = normalize(radial-horizontal*east-vertical*northward);
    float incidence = dot(normal, sun), emission = dot(normal, observer);
    if (ABS(incidence) < 1e-5f || ABS(emission) < 1e-5f) repair = 256u;
    if (incidence <= 0 || emission <= 0) { result[i] = repair; return; }
    // Trace in radial/north/east coordinates. Angle *changes* are small.
    // Recovering an absolute latitude with asin(z/r) loses enough precision
    // on some Direct3D hardware to move a narrow shadow by a pixel.
    float3 local_sun = float3(dot(radial,sun), dot(northward,sun), dot(east,sun));
    float along_sun = (radius0+height)*local_sun.x, sun_squared = dot(sun,sun);
    for (int j = 0; j < 12; ++j) {
        float dist = params[14+j];
        float3 ray = float3(radius0+height, 0.f, 0.f)+dist*local_sun;
        float ray_radius = length(ray);
        if (ABS(ray_radius-ceiling) < .004f) repair = 256u;
        if (ray_radius >= ceiling && along_sun+dist*sun_squared >= 0) break;
        float meridian = ray.x*cos(a)-ray.y*sin(a);
        if (meridian <= 0.f) { result[i] = 256u; return; }
        // Rationalised hypot(meridian, east)-meridian avoids cancellation.
        float offset = ray.z*ray.z/(length(float2(meridian,ray.z))+meridian);
        float dx = atan2(ray.z,meridian)*(ppd/rad);
        float dy = atan2(ray.y-offset*sin(a),ray.x+offset*cos(a))*(ppd/rad);
        float terrain = radius0+sample_grid(GRID xbase,ybase,fx+dx,fy-dy,rows,cols,scale);
        if (ABS(ray_radius-terrain+1e-4f) < .004f) repair = 256u;
        if (ray_radius < terrain-1e-4f) { result[i] = repair; return; }
    }
    float sum = incidence+emission+1e-8f;
    float ratio = 2*incidence/sum;
    float light = sqrt(clamp(ratio, 0.f, 1.f));
    float brightness = light*220.f;
    // Grazing light at the limb amplifies even tiny normal differences.
    // With either dot product uncertain by e, the extreme ratios occur
    // at opposite error signs. Recheck in double if the interval
    // straddles a gray-level boundary, including saturation at 220.
    uint gray = uint(brightness);
    float bound = 2e-5f/sum;
    float lower = float(gray)/220.f, upper = float(gray+1u)/220.f;
    if (ratio-bound <= lower*lower || (gray < 220u && ratio+bound >= upper*upper) ||
        (light < 1 && ABS(brightness-round(brightness)) < .02f))
        repair = 256u;
    result[i] = gray | repair;
}
)GPU";

} // namespace moon::terrain
