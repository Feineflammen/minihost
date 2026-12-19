#!/bin/sh
set -eu
cd "$(dirname "$0")"
: "${CXX:=x86_64-w64-mingw32-g++}"
: "${WINDRES:=x86_64-w64-mingw32-windres}"
"$WINDRES" --preprocessor="$CXX" --preprocessor-arg=-E --preprocessor-arg=-xc --preprocessor-arg=-DRC_INVOKED player.rc player.o
"$CXX" -std=c++17 -Os -s -I. -I../third_party -DUNICODE -D_UNICODE -municode -mwindows -static -ffunction-sections -fdata-sections -Wl,--gc-sections -Wl,--dynamicbase,--nxcompat,--high-entropy-va main.cpp player.o -o ../MiniHost.exe -lole32 -luuid -lavrt -lwinmm -lcomctl32 -lcomdlg32 -lshell32 -lgdi32 -ladvapi32
rm -f player.o
