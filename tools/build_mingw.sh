#!/bin/sh
# Alternative build without Visual Studio: 32-bit MinGW-w64 (i686-w64-mingw32-g++).
# Run from the repository root. Output: bin/NFSCAutoRaceFinisher.asi
# Release build (no logging). DEBUG=1 sh tools/build_mingw.sh  -> with NFSCAutoRaceFinisher.log
set -e
mkdir -p bin
EXTRA=""
[ "$DEBUG" = "1" ] && EXTRA="-DARF_LOGGING"
i686-w64-mingw32-g++ $EXTRA -O2 -std=c++17 -shared -static -static-libgcc -static-libstdc++ -s \
  -Wno-implicit-fallthrough -o bin/NFSCAutoRaceFinisher.asi NFSCAutoRaceFinisher/NFSCAutoRaceFinisher.cpp -luser32
echo "built bin/NFSCAutoRaceFinisher.asi"
