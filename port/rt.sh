#!/bin/bash
# The display layer (WSL or Linux): bash port/rt.sh [jobs] -> port/obj/rt/*.o, port/obj/sh/shaders.o
cd "$(dirname "$0")"; . ./env.sh; export CLA PX; mkdir -p obj/rt obj/sh; rm -f obj/rt/*.err
one() { o=obj/rt/$(echo ${1#src/} | tr / _).o; $CLA $PX -O3 -c $1 -o $o 2> $o.err && rm -f $o.err || { rm -f $o; echo "FAILED $1"; head -5 $o.err; }; }
export -f one
ls src/platform/*.cpp src/platform/gxm/*.cpp src/lib/winapi/d3d9*.cpp | grep -v selftest | xargs -P ${1:-$(nproc)} -I{} bash -c 'one {}'
# the compiled shaders, put in the program
{ echo '.section .rodata'; for f in shaders/gxp/*.gxp; do n=$(basename $f .gxp); printf '.balign 16\n.global shader_%s\nshader_%s:\n.incbin "%s"\n.global shader_%s_size\n.balign 4\nshader_%s_size: .word %d\n' $n $n $ICI/$f $n $n $(stat -c %s $f); done; } > obj/sh/shaders.S
$CLA --target=armv7a-none-eabihf -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -c obj/sh/shaders.S -o obj/sh/shaders.o
[ -z "$(ls obj/rt/*.err 2>/dev/null)" ]
