#!/bin/bash
# Everything, under WSL (Ubuntu) or Linux: bash build.sh -> build/BeyondGoodEvil.vpk
# Needs VitaSDK (VITASDK, or /usr/local/vitasdk) with sdl3, freetype, libpng and zlib, clang (CLANG, or clang++ in the
# PATH), and once: bash vita/vita/video/ffmpeg.sh ffmpeg-9.1.tar.xz
set -e; cd "$(dirname "$0")"; mkdir -p build
export P=$PWD/port O=$PWD/build/obj DEST=$PWD/build/BeyondGoodEvil.vpk XF="-flto=auto -fno-fat-lto-objects"
bash port/rt.sh; (cd vita; bash vita/build.sh); [ -s $O/IrisVita.elf ]; (cd vita; bash vita/paquet.sh)
