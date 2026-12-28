#!/bin/sh
# scar_draw_gxm.c, o desenho do Vita, conferido no Linux com um sceGxm de mentira (test_gxm.c). Pede o VitaSDK (so os .h) e a pasta hle/vita do PS2RC:
#   tests/draw/test_gxm.sh [VITASDK] [PS2RC/hle/vita]
set -e
R=$(cd "$(dirname "$0")/../.." && pwd)
SDK=${1:-${VITASDK:-$R/toolchain/vitasdk}}
GXM=${2:-$R/third_party/ffxii-vita-ref/PS2RC-Vita-custom/hle/vita}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir "$T/fake" "$T/sdk"
cp "$R/tests/draw/fake/hle.h" "$T/fake/"
for d in psp2 psp2common vitasdk; do ln -s "$SDK/arm-vita-eabi/include/$d" "$T/sdk/$d"; done
${CC:-gcc} -std=gnu11 -g -w -D__vita__ "-I$T/fake" "-I$R/src" "-I$GXM" -idirafter "$T/sdk" -o "$T/test" "$R/tests/draw/test_gxm.c" -lm
"$T/test"
