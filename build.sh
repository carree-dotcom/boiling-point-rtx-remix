#!/bin/sh
# Builds build/d3d9.dll. Needs a 32-bit MinGW gcc: tools/w64devkit (the x86 version), or set
# W64DEVKIT to where it is.
cd "$(dirname "$0")" && PATH="${W64DEVKIT:-$PWD/tools/w64devkit}/bin:$PATH" && mkdir -p build &&
case "$(gcc -dumpmachine)" in i?86*) ;; *) echo "no 32-bit gcc found" >&2; exit 1;; esac &&
gcc -std=gnu11 -O2 -Wall -Wextra -Wno-cast-function-type -msse2 -mfpmath=sse -mstackrealign -static -s -shared -o build/d3d9.dll d3d9.c d3d9.def
