#!/bin/sh
# Builds build/remix/d3d9.dll
cd "$(dirname "$0")" && PATH="$PWD/../tools/w64devkit/bin:$PATH" && mkdir -p ../build/remix &&
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-cast-function-type -msse2 -mfpmath=sse -mstackrealign -static -s -shared -o ../build/remix/d3d9.dll d3d9.c d3d9.def
