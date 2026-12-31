// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cmath>
#include <initializer_list>

namespace mn { namespace stable {

// CSPICE and ERFA are compiled separately on each platform. Freeze their
// last-bit differences before the camera enters image sampling or refinement.
// The maximum error per component is 0.87 micrometres at the lunar surface,
// and 0.05 mm in observer distance. All internal calculations remain doubles.
inline double direction(double x) {
    const double scaled = std::round(x*1e12);
    return scaled == 0 ? 0. : scaled/1e12;
}
inline double distanceKm(double x) {
    return std::round(x*1e7)/1e7;
}
inline void geometry(double *g) {
    for (int i=0; i<12; ++i) g[i] = direction(g[i]);
    g[12] = distanceKm(g[12]);
}

// Lunar coordinates, camera offsets and crater bearings are within two
// turns. Use the same range reduction and evaluation order on both CPUs.
// Other domains (including non-finite arguments) keep the host libm rules.
namespace detail {
constexpr double pi = 3.141592653589793238462643383279502884;
constexpr double halfPiTail = 6.1232339957367660358688201473e-17;

inline double smallSin(double x, double z) {
    // Taylor through x^19 on [-pi/4,pi/4]. The next term is below 2e-22.
    double p = -1./121645100408832000.;
    p = 1./355687428096000. + z*p;
    p = -1./1307674368000. + z*p;
    p = 1./6227020800. + z*p;
    p = -1./39916800. + z*p;
    p = 1./362880. + z*p;
    p = -1./5040. + z*p;
    p = 1./120. + z*p;
    p = -1./6. + z*p;
    return x + x*z*p;
}

inline double smallCos(double z) {
    double p = -1./6402373705728000.;
    p = 1./20922789888000. + z*p;
    p = -1./87178291200. + z*p;
    p = 1./479001600. + z*p;
    p = -1./3628800. + z*p;
    p = 1./40320. + z*p;
    p = -1./720. + z*p;
    p = 1./24. + z*p;
    p = -.5 + z*p;
    return 1. + z*p;
}

inline double unitAtan(double x) {
    // Reduce [0,1] via atan(1) or atan(1/2), leaving |x| <= 1/4.
    double base = 0.;
    if (x > .7) {
        base = pi/4;
        x = (x-1.)/(1.+x);
    } else if (x > .25) {
        base = .463647609000806116214256231461214402;
        x = (x-.5)/(1.+.5*x);
    }
    const double z = x*x;
    double p = 1./29.;
    for (double c : {1./27.,1./25.,1./23.,1./21.,1./19.,1./17.,1./15.,
                     1./13.,1./11.,1./9.,1./7.,1./5.,1./3.})
        p = c - z*p;
    return base + (x - x*z*p);
}
} // namespace detail

inline void sincos(double x, double &s, double &c) {
    if (!(std::abs(x) <= 4*detail::pi)) {
        s = std::sin(x);
        c = std::cos(x);
        return;
    }
    const int q = int(std::round(x*(2./detail::pi)));
    // The nearest double to pi/2 has three trailing zero mantissa bits,
    // so multiplying by these small quadrant indices is exact.
    const double r = (x-q*(detail::pi/2))-q*detail::halfPiTail;
    const double a = detail::smallSin(r,r*r), b = detail::smallCos(r*r);
    switch (unsigned(q)&3u) {
    case 0: s = a;  c = b;  break;
    case 1: s = b;  c = -a; break;
    case 2: s = -a; c = -b; break;
    default: s = -b; c = a; break;
    }
}
inline double sin(double x) {
    double s,c;
    sincos(x,s,c);
    return s;
}
inline double cos(double x) {
    double s,c;
    sincos(x,s,c);
    return c;
}
inline double atan(double x) {
    // EdgeDrawing rotates the fitted conic before computing its center.
    // Keep the low part of pi/2 in the reciprocal argument reduction.
    const double a = std::abs(x);
    const double angle = a>1. ? detail::pi/2 - (detail::unitAtan(1./a) - detail::halfPiTail)
                              : detail::unitAtan(a);
    return std::copysign(angle,x);
}
inline double atan2(double y, double x) {
    if (!std::isfinite(x) || !std::isfinite(y) || (x==0 && y==0)) return std::atan2(y,x);
    const double a=std::abs(x), b=std::abs(y);
    const double t = b>a ? detail::pi/2-detail::unitAtan(a/b) : detail::unitAtan(b/a);
    return std::copysign(x<0 ? detail::pi-t : t,y);
}
inline double asin(double x) {
    if (!(std::abs(x)<=1)) return std::asin(x);
    return mn::stable::atan2(x,std::sqrt((1.-x)*(1.+x)));
}
inline double hypot(double x, double y) {
    const double norm=x*x+y*y;
    return norm>=1.e-290 && std::isfinite(norm) ? std::sqrt(norm) : std::hypot(x,y);
}

struct Ellipse {
    double major, minor, angle;
};

// Undo a nonuniform image resize. The eigenvectors of B B^T give the
// ellipse axes without the sign and tie choices of a generic SVD.
// a and b are radii, and the returned major-axis angle is in [0,180).
inline Ellipse ellipse(double a,double b,double sx,double sy,double ct,double st) {
    const double xx=(ct*ct*a*a+st*st*b*b)/(sx*sx);
    const double yy=(st*st*a*a+ct*ct*b*b)/(sy*sy);
    const double xy=ct*st*(a*a-b*b)/(sx*sy);
    const double major=std::sqrt(.5*(xx+yy+mn::stable::hypot(xx-yy,2*xy)));
    if (!(major>0)) return {};
    const double minor=a*b/(sx*sy*major);
    const double theta=xx==yy && xy==0 ? 0. : mn::stable::atan2(2*xy,xx-yy)*(90/detail::pi);
    return {major,minor>major ? major : minor,std::fmod(theta+180,180)};
}

}} // namespace mn::stable
