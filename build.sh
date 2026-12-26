#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"

mkdir -p build

x86_64-w64-mingw32-windres src/app.rc -O coff -o build/app_res.o

x86_64-w64-mingw32-g++-win32 -std=c++17 -O2 -Wall -Wextra \
  -D_WIN32_WINNT=0x0A00 \
  src/core_json.cpp \
  src/core_vision.cpp \
  src/core_ai_prompts.cpp \
  src/win_imaging.cpp \
  src/win_http.cpp \
  src/win_fileops.cpp \
  src/workflows.cpp \
  src/main.cpp \
  build/app_res.o \
  -o build/FotoFiltrAI.exe \
  -mwindows -municode \
  -static -static-libgcc -static-libstdc++ -s \
  -luser32 -lgdi32 -lcomctl32 -lshell32 -lole32 -loleaut32 -luuid \
  -lwindowscodecs -lwinhttp -lbcrypt -lpropsys -lshlwapi

ls -lh build/FotoFiltrAI.exe
file build/FotoFiltrAI.exe
