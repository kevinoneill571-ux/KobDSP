// Tiny test harness: no dependencies.
#pragma once
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace kt
{
inline int failures = 0, checks = 0;

inline void check (bool ok, const std::string& what)
{
    ++checks;
    if (! ok) ++failures;
    std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.c_str());
}

inline std::string fmt (const char* f, double a, double b = 0, double c = 0)
{
    char buf[256];
    std::snprintf (buf, sizeof buf, f, a, b, c);
    return buf;
}

inline int finish()
{
    std::printf ("\n%d checks, %d failed\n%s\n", checks, failures, failures ? "SOME FAILED" : "ALL PASSED");
    return failures ? 1 : 0;
}

constexpr double pi = 3.14159265358979323846;

/** Amplitude of the component at f in x[start, start+len), exact when f * len / fs is whole. */
inline double amplitudeAt (const std::vector<double>& x, size_t start, size_t len, double f, double fs)
{
    double re = 0, im = 0;
    for (size_t i = 0; i < len; ++i)
    {
        const double ph = 2.0 * pi * f * (double) i / fs;
        re += x[start + i] * std::cos (ph);
        im += x[start + i] * std::sin (ph);
    }
    return 2.0 * std::sqrt (re * re + im * im) / (double) len;
}

inline double db (double g) { return 20.0 * std::log10 (std::max (g, 1e-300)); }

/** Deterministic white noise in [-1, 1). */
struct Noise
{
    unsigned long long s = 0x9E3779B97F4A7C15ull;
    double next()
    {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        return (double) (s >> 11) / 4503599627370496.0 - 1.0;
    }
};
} // namespace kt
