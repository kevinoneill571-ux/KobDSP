#!/bin/bash
# Builds and runs the KobDSP tests with the system compiler. No CMake needed.
#   tests/run.sh            behaviour tests, plus the comparisons with the source plug-ins
#                           when the CrystalShift, SubForge, Clarion, GritStrip (SSL clone) and Duress git checkouts sit next to KobDSP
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

# The comparisons use each plug-in's own code from before it switched to KobDSP, read from its
# git history at a fixed commit, so they keep working once the plug-ins use KobDSP themselves.
REFS=(
  "CrystalShift|ea44626bba23|Source/ToneStages.h"
  "SubForge|f743976f44eb|Source/DSP.h"
  "Clarion|1b3e8f971863|Source/ClarionCore.h"
  "Clarion|1b3e8f971863|Source/ClarionConstants.h"
  "SSL clone|5d1de8c64208|Source/DSP/Biquad.h"
  "Duress|68a7a6c26c2c|Source/DuressDSP.h"
)
have=1
for r in "${REFS[@]}"; do
  IFS='|' read -r app rev file <<< "$r"
  git -C "$APPS/$app" cat-file -e "$rev:$file" 2>/dev/null || have=0
done

if [ "$have" = 1 ]; then
  echo; echo "== Same as the source plug-ins"
  mkdir -p build/ref
  for r in "${REFS[@]}"; do
    IFS='|' read -r app rev file <<< "$r"
    git -C "$APPS/$app" show "$rev:$file" > "build/ref/$(basename "$file")"
  done
  # SubForge's DSP.h also holds JUCE-based classes; take just its helpers and the FET.
  awk '/^\/\/ Per-band dynamics/ { skip = 1 } /^\/\/ 1176-style FET/ { skip = 0; print "//==" } !skip' \
    build/ref/DSP.h > build/ref/subforge_fet.h
  # Their code isn't held to KobDSP's warning flags.
  "$CXX" -std=c++20 -O2 -I include -I build/ref -I tests/juce_shim tests/reference_tests.cpp -o build/kobdsp-reference-tests
  ./build/kobdsp-reference-tests
else
  echo; echo "(Skipping the comparisons: CrystalShift, SubForge, Clarion, GritStrip (SSL clone) and Duress git checkouts aren't all in $APPS)"
fi

# GUTSHOT's processor is JUCE code, so its comparison builds the plug-in itself, with GUTSHOT's own
# JUCE, at a fixed commit. Needs CMake (on the PATH, or KOB_CMAKE=/path/to/cmake).
GUT_REV=d0a6d6380fc2
CMAKE_BIN="${KOB_CMAKE:-$(command -v cmake || true)}"
if git -C "$APPS/GUTSHOT" cat-file -e "$GUT_REV:Source/PluginProcessor.cpp" 2>/dev/null && [ -d "$APPS/GUTSHOT/JUCE/modules" ] && [ -n "$CMAKE_BIN" ]; then
  echo; echo "== Same as the GUTSHOT plug-in (builds it with JUCE the first time: a few minutes)"
  rm -rf build/ref/gutshot && mkdir -p build/ref/gutshot
  git -C "$APPS/GUTSHOT" archive "$GUT_REV" Source | tar -x -C build/ref/gutshot
  "$CMAKE_BIN" -S tests/plugins -B build/plugins -DCMAKE_BUILD_TYPE=Release \
    -DJUCE_DIR="$APPS/GUTSHOT/JUCE" -DGUTSHOT_SRC="$ROOT/build/ref/gutshot/Source" > build/plugins.log 2>&1 \
    && "$CMAKE_BIN" --build build/plugins --target GutshotCheck -j 8 >> build/plugins.log 2>&1 \
    || { echo "  FAIL  building the GUTSHOT comparison (see build/plugins.log)"; exit 1; }
  "$(find build/plugins -name GutshotCheck -type f -perm -u+x | head -1)"
else
  echo; echo "(Skipping the GUTSHOT comparison: it needs the GUTSHOT git checkout, with its JUCE, next to KobDSP, and CMake)"
fi
