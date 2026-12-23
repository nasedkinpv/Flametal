#pragma once
// The simulation's sine, cosine, arctangent and hypotenuse, the same to the last bit on every CPU
// and C library: the system's (Apple's libm, glibc, MSVC's) round their last bit differently, and
// a game played from the same commands then drifts apart between a Mac and a Linux or Windows
// machine (replays, saves, lockstep). Plain IEEE operations only - add, multiply, divide, sqrt,
// nearbyint, all exactly rounded - with the core built -ffp-contract=off (no fused multiply-adds,
// cmake/dk2_native_core.cmake). Accuracy about 1 ulp, enough for headings and steps.
//
// Kernels and coefficients from fdlibm (Sun Microsystems, 1993: "Permission to use, copy, modify,
// and distribute this software is freely granted, provided that this notice is preserved").
#include <cmath>
#include <type_traits>

// No fused multiply-adds in these whatever the includer's flags (clang; MSVC and GCC do not fuse
// unless asked).
#if defined(__clang__)
#define DK2_DET_EXACT _Pragma("clang fp contract(off)")
#else
#define DK2_DET_EXACT
#endif

namespace dk2::game::det {

namespace detail {
inline double sinKernel(double x) {
    DK2_DET_EXACT  // |x| <= pi/4
    constexpr double S1 = -1.66666666666666324348e-01, S2 = 8.33333333332248946124e-03, S3 = -1.98412698298579493134e-04,
                     S4 = 2.75573137070700676789e-06, S5 = -2.50507602534068634195e-08, S6 = 1.58969099521155010221e-10;
    const double z = x * x;
    return x + x * z * (S1 + z * (S2 + z * (S3 + z * (S4 + z * (S5 + z * S6)))));
}
inline double cosKernel(double x) {
    DK2_DET_EXACT  // |x| <= pi/4
    constexpr double C1 = 4.16666666666666019037e-02, C2 = -1.38888888888741095749e-03, C3 = 2.48015872894767294178e-05,
                     C4 = -2.75573143513906633035e-07, C5 = 2.08757232129817482790e-09, C6 = -1.13596475577881948265e-11;
    const double z = x * x;
    return 1.0 - 0.5 * z + z * z * (C1 + z * (C2 + z * (C3 + z * (C4 + z * (C5 + z * C6)))));
}
// x = k pi/2 + r, |r| <= pi/4 (Cody-Waite, pi/2 in two parts); exact enough for |x| below ~1e8.
inline double reduce(double x, int& quadrant) {
    DK2_DET_EXACT
    constexpr double kTwoOverPi = 6.36619772367581382433e-01, kPio2Hi = 1.57079632673412561417e+00,
                     kPio2Lo = 6.07710050650619224932e-11;
    const double k = std::nearbyint(x * kTwoOverPi);
    quadrant = static_cast<int>(static_cast<long long>(k) & 3);
    return (x - k * kPio2Hi) - k * kPio2Lo;
}
inline double atanReduced(double x) {
    DK2_DET_EXACT  // x >= 0
    constexpr double atanhi[4] = {4.63647609000806093515e-01, 7.85398163397448278999e-01, 9.82793723247329054082e-01,
                                  1.57079632679489655800e+00};
    constexpr double atanlo[4] = {2.26987774529616870924e-17, 3.06161699786838301793e-17, 1.39033110312309984516e-17,
                                  6.12323399573676603587e-17};
    constexpr double aT[11] = {3.33333333333329318027e-01, -1.99999999998764832476e-01, 1.42857142725034663711e-01,
                               -1.11111104054623557880e-01, 9.09088713343650656196e-02, -7.69187620504482999495e-02,
                               6.66107313738753120669e-02, -5.83357013379057348645e-02, 4.97687799461593236017e-02,
                               -3.65315727442169155270e-02, 1.62858201153657823623e-02};
    int id = -1;
    if (x >= 0.4375) {
        if (x < 1.1875) {
            if (x < 0.6875) { id = 0; x = (2.0 * x - 1.0) / (2.0 + x); }
            else { id = 1; x = (x - 1.0) / (x + 1.0); }
        } else if (x < 2.4375) { id = 2; x = (x - 1.5) / (1.0 + 1.5 * x); }
        else { id = 3; x = -1.0 / x; }
    }
    const double z = x * x, w = z * z;
    const double s1 = z * (aT[0] + w * (aT[2] + w * (aT[4] + w * (aT[6] + w * (aT[8] + w * aT[10])))));
    const double s2 = w * (aT[1] + w * (aT[3] + w * (aT[5] + w * (aT[7] + w * aT[9]))));
    if (id < 0) return x - x * (s1 + s2);
    return atanhi[id] - ((x * (s1 + s2) - atanlo[id]) - x);
}
}  // namespace detail

inline double sin(double x) {
    DK2_DET_EXACT
    int q = 0;
    const double r = detail::reduce(x, q);
    return q == 0 ? detail::sinKernel(r) : q == 1 ? detail::cosKernel(r) : q == 2 ? -detail::sinKernel(r) : -detail::cosKernel(r);
}
inline double cos(double x) {
    DK2_DET_EXACT
    int q = 0;
    const double r = detail::reduce(x, q);
    return q == 0 ? detail::cosKernel(r) : q == 1 ? -detail::sinKernel(r) : q == 2 ? -detail::cosKernel(r) : detail::sinKernel(r);
}
inline double atan(double x) {
    DK2_DET_EXACT return x < 0 ? -detail::atanReduced(-x) : detail::atanReduced(x); }
inline double atan2(double y, double x) {
    DK2_DET_EXACT
    constexpr double kPi = 3.14159265358979311600e+00, kPiLo = 1.22464679914735317720e-16, kHalfPi = 1.57079632679489655800e+00;
    if (std::isnan(x) || std::isnan(y)) return x + y;
    if (x == 0.0) return y == 0.0 ? (std::signbit(x) ? (std::signbit(y) ? -kPi : kPi) : y) : (y > 0 ? kHalfPi : -kHalfPi);
    if (y == 0.0) return x > 0 ? y : (std::signbit(y) ? -kPi : kPi);
    const double a = detail::atanReduced(std::fabs(y / x));
    if (x > 0) return y > 0 ? a : -a;
    const double t = kPi - (a - kPiLo);
    return y > 0 ? t : -t;
}
inline double hypot(double x, double y) {
    DK2_DET_EXACT return std::sqrt(x * x + y * y); }  // our magnitudes never overflow

// The float forms: computed in double, rounded once - the same everywhere too.
inline float sin(float x) { return static_cast<float>(sin(static_cast<double>(x))); }
inline float cos(float x) { return static_cast<float>(cos(static_cast<double>(x))); }
inline float atan2(float y, float x) { return static_cast<float>(atan2(static_cast<double>(y), static_cast<double>(x))); }
inline float hypot(float x, float y) { return static_cast<float>(hypot(static_cast<double>(x), static_cast<double>(y))); }
// Integers and mixed types: in double (as std's do).
template <class A, class B, class = std::enable_if_t<std::is_arithmetic_v<A> && std::is_arithmetic_v<B>>>
inline double atan2(A y, B x) {
    DK2_DET_EXACT return atan2(static_cast<double>(y), static_cast<double>(x)); }
template <class A, class B, class = std::enable_if_t<std::is_arithmetic_v<A> && std::is_arithmetic_v<B>>>
inline double hypot(A x, B y) {
    DK2_DET_EXACT return hypot(static_cast<double>(x), static_cast<double>(y)); }
template <class T, class = std::enable_if_t<std::is_integral_v<T>>> inline double sin(T x) {
    DK2_DET_EXACT return sin(static_cast<double>(x)); }
template <class T, class = std::enable_if_t<std::is_integral_v<T>>> inline double cos(T x) {
    DK2_DET_EXACT return cos(static_cast<double>(x)); }

}  // namespace dk2::game::det
