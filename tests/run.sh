#!/bin/bash
# Builds and runs the KobDSP tests with the system compiler. No CMake needed.
#   tests/run.sh            behaviour tests, plus the comparisons with the source plug-ins
#                           when CrystalShift, SubForge and Clarion sit next to KobDSP
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT="$PWD"; APPS="${KOB_APPS:-$(dirname "$ROOT")}"
CXX="${CXX:-c++}"
FLAGS=(-std=c++17 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion -Werror -I include)
mkdir -p build

echo "== Each header compiles on its own"
for h in include/kobdsp/*.h; do
  printf '#include "%s"\nint main() { return 0; }\n' "${h#include/}" | "$CXX" "${FLAGS[@]}" -x c++ - -o build/standalone
  echo "  ok    $(basename "$h")"
done

echo; echo "== Behaviour"
"$CXX" "${FLAGS[@]}" tests/tests.cpp -o build/kobdsp-tests
./build/kobdsp-tests

if [ -d "$APPS/CrystalShift/Source" ] && [ -d "$APPS/SubForge/Source" ] && [ -d "$APPS/Clarion/Source" ]; then
  echo; echo "== Same as the source plug-ins"
  # SubForge's DSP.h also holds JUCE-based classes; take just its helpers and the FET.
  awk '/^\/\/ Per-band dynamics/ { skip = 1 } /^\/\/ 1176-style FET/ { skip = 0; print "//==" } !skip' \
    "$APPS/SubForge/Source/DSP.h" > build/subforge_fet.h
  # Their code isn't held to KobDSP's warning flags.
  "$CXX" -std=c++17 -O2 -I include -I build -I tests/juce_shim -I "$APPS/CrystalShift/Source" \
    -I "$APPS/Clarion/Source" tests/reference_tests.cpp -o build/kobdsp-reference-tests
  ./build/kobdsp-reference-tests
else
  echo; echo "(Skipping the comparisons: CrystalShift, SubForge and Clarion aren't in $APPS)"
fi
