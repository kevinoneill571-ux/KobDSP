// Just enough of JUCE for the tests to compile SubForge's DSP.h and compare against it.
#pragma once
#include <algorithm>
#include <cmath>
#include <utility>

namespace juce
{
template <typename T> T jlimit (T lo, T hi, T v) { return v < lo ? lo : (hi < v ? hi : v); }
template <typename T> struct MathConstants
{
    static constexpr T pi = static_cast<T> (3.141592653589793238L);
    static constexpr T twoPi = static_cast<T> (2 * 3.141592653589793238L);
};
} // namespace juce
