#!/bin/bash
# Builds and runs the KobDSP tests with the system compiler. No CMake needed.
#   tests/run.sh            behaviour tests, plus the comparisons with the source plug-ins
#                           when the CrystalShift, SubForge, Clarion and GritStrip (SSL clone) git checkouts sit next to KobDSP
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
  "$CXX" -std=c++17 -O2 -I include -I build/ref -I tests/juce_shim tests/reference_tests.cpp -o build/kobdsp-reference-tests
  ./build/kobdsp-reference-tests
else
  echo; echo "(Skipping the comparisons: CrystalShift, SubForge, Clarion and GritStrip (SSL clone) git checkouts aren't all in $APPS)"
fi
