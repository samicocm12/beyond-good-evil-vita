#!/bin/bash
# Paquet installable (WSL) : bash vita/paquet.sh -> vita/IrisVita.vpk ; ne contient aucune donnee du jeu
export VITASDK=${VITASDK:-/usr/local/vitasdk}; export PATH=$VITASDK/bin:$PATH; R=$(cd $(dirname $0)/..; pwd); O=${O:-$HOME/iris_vita}; cd $O; set -e
cp IrisVita.elf nu.elf; arm-vita-eabi-strip -g nu.elf; vita-elf-create nu.elf IrisVita.velf > elfcreate.log 2>&1 || { tail -5 elfcreate.log; exit 1; }
vita-make-fself -c IrisVita.velf eboot.bin
vita-mksfoex -s TITLE_ID=IRIS00001 -s APP_VER=00.01 -d ATTRIBUTE2=12 "Beyond Good & Evil" param.sfo
P=${P:-$R/../port}; A=""; for f in start.txt ff_v.cg ff_f.cg ff_multi_v.cg ff_multi_f.cg smoke_v.cg smoke_f.cg; do A="$A -a $P/shaders/start/$f=shaders/$f"; done; 
# programmes graphiques deja compiles (dans Vita3K, depuis ces memes sources) : ecartes si une source a change
S=$P/shaders/start; if [ "$(cd $S; cat start.txt ff_v.cg ff_f.cg ff_multi_v.cg ff_multi_f.cg smoke_v.cg smoke_f.cg | sha256sum | cut -c1-64)" = "$(cat $S/out/sources.sha256 2>/dev/null)" ]; then for f in $(ls $S/out); do A="$A -a $S/out/$f=shaders/out/$f"; done; else echo "programmes compiles perimes : la console les compilera"; fi
A="$A -a $P/LICENSE=licenses/NFSCVita.txt -a $HOME/iris_ffmpeg/src/ffmpeg-9.1/COPYING.LGPLv2.1=licenses/FFmpeg.txt"
for f in icon0.png livearea/contents/bg.png livearea/contents/startup.png livearea/contents/template.xml; do A="$A -a $R/vita/sce_sys/$f=sce_sys/$f"; done
vita-pack-vpk -s param.sfo -b eboot.bin -a $R/LICENSE=LICENSE $A ${DEST:=$R/vita/IrisVita.vpk}; ls -la $DEST
