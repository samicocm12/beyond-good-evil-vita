#!/bin/bash
# Construit irisEng pour la Vita (WSL + vitasdk) : bash vita/build.sh  -> vita/obj/IrisVita.elf
export VITASDK=${VITASDK:-/usr/local/vitasdk}; export V=$VITASDK/bin/arm-vita-eabi; export R=$(cd $(dirname $0)/..; pwd) O=${O:-$HOME/iris_vita}; mkdir -p $O; cd $R
S=$VITASDK/arm-vita-eabi
export F="-std=gnu17 -D__vita__ -D_FILE_OFFSET_BITS=64 -DNDEBUG -O2 -g1 -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -fms-extensions -fno-strict-aliasing -fcommon -ffunction-sections -fdata-sections -w -Wno-incompatible-pointer-types -Wno-int-conversion -Werror=implicit-function-declaration $XF -Ivita/d3d9 -Ithirdparty/jpeg-6b -I$S/include/freetype2 -I$HOME/iris_ffmpeg/include"
grep -o 'ClCompile Include="[^"]*\.c"' irisEng.vcxproj | cut -d'"' -f2 | tr '\\' '/' | grep -v '^thirdparty\|crashdump\|^video.c\|platform/gl\|minilzo' > $O/l.txt
grep -o 'ClCompile Include="[^"]*\.c"' irisEng.vcxproj | cut -d'"' -f2 | tr '\\' '/' | grep 'minilzo\|jpeg-6b' >> $O/l.txt; { echo sndmix.c; ls vita/*.c | grep -v video_vide; echo vita/video/video_vita.c; } >> $O/l.txt   # FFmpeg : vita/video/ffmpeg.sh
export H=$(find . -name "*.h" -not -path "./tests/*" -printf "%T@ %p\n" | sort -rn | head -1 | cut -d" " -f2)   # a header changed: everything again
[ vita/essai.c -nt vita/pilote.inc ] || touch vita/essai.c
one() { o=$O/$(echo $1 | tr / _).o; [ -z "$ALL" ] && [ $o -nt $1 ] && [ $o -nt $H ] && exit 0; $V-gcc $F $(case $1 in vita/video/*) echo -fno-short-enums;; esac) -c $1 -o $o 2> $o.err && rm -f $o.err || { rm -f $o; echo "ECHEC $1 : $(grep -m2 'error' $o.err | cut -c1-170)"; }; }
export -f one; sort -u $O/l.txt | xargs -P 6 -I{} bash -c 'one {}'
sort -u $O/l.txt | tr / _ | sed "s#^#$O/#; s#\$#.o#" > $O/objs.txt; echo "$(wc -l < $O/objs.txt) fichiers"
# the Direct3D layer: ../port, already compiled (port/rt.sh), and the bridge to it
P=${P:-$R/../port}; C="-std=gnu++17 -D__vita__=1 -DVITA -DWITH_MMX -O2 -g1 -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -fno-exceptions -ffunction-sections -fdata-sections -w $XF -I$P/include -I$P/src"
PH=$(find $P/include $P/src -name "*.h" -printf "%T@ %p\n" | sort -rn | head -1 | cut -d" " -f2)   # a header of the layer changed: the bridge again
for f in vita/*.cpp; do o=$O/$(basename $f).o; [ $o -nt $f -a $o -nt $PH ] || $V-g++ $C -c $f -o $o 2> $o.err || { echo "ECHEC $f"; grep error $o.err | cut -c1-200 | head -${E:-15}; rm -f $o; }; echo $o >> $O/objs.txt; done
ls $P/obj/rt/lib_winapi_d3d9*.o $P/obj/rt/platform_*.o $P/obj/sh/shaders.o | grep -v "selftest" >> $O/objs.txt
link() { $V-g++ -Wl,-q -Wl,--gc-sections -Wl,--wrap=sceKernelCreateThread -Wl,--wrap=sceAudioOutOutput -o $O/IrisVita.elf @$O/objs.txt -lSDL3 -lfreetype -lpng16 -lz -lbz2 -L$HOME/iris_ffmpeg/lib -lavformat -lavcodec -lswscale -lswresample -lavutil -lpthread -Wl,--no-enum-size-warning $LIBS $1 -lSceGxm_stub -lSceShaccCg_stub_weak -lSceKernelModulemgr_stub -lSceSysmem_stub -lSceKernelThreadMgr_stub -lSceLibKernel_stub -lSceDisplay_stub -lSceCtrl_stub -lSceTouch_stub -lSceMotion_stub -lSceHid_stub -lSceAudio_stub -lSceAudioIn_stub -lSceCommonDialog_stub -lSceIme_stub -lSceAppUtil_stub -lSceAppMgr_stub -lSceSysmodule_stub -lScePower_stub -lSceCamera_stub -lSceProcessmgr_stub -lSceKernelDmacMgr_stub -lSceRtc_stub -lSceIofilemgr_stub -lm 2> $O/link.log; }; link
# vita-elf-create needs 4 KB after the program, before the data that starts on the next 64 KB: a few sizes leave less
end=$($V-readelf -lW $O/IrisVita.elf 2>/dev/null | awk '$1=="LOAD"{print $3, $6; exit}'); if [ -n "$end" ]; then set -- $end; gap=$(( (0x10000 - (($1 + $2) & 0xffff)) & 0xffff ))
[ $gap -ge 8192 ] || { echo 'const char vita_margin[16384] = { 1 };' > $O/margin.c; $V-gcc -mcpu=cortex-a9 -mfpu=neon -mfloat-abi=hard -c $O/margin.c -o $O/margin.o; echo "marge : $gap octets, lien refait"; link "$O/margin.o -Wl,-u,vita_margin"; }; fi
grep -o "undefined reference to .*" $O/link.log | sort | uniq -c | sort -rn | head -80; grep "multiple definition\|cannot find\|No such" $O/link.log | head -20; ls -la $O/IrisVita.elf 2>/dev/null
