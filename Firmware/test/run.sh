#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for name in Arduino ESP8266WiFi AudioOutputI2S core_esp8266_i2s mmu_iram page; do
    touch "$tmp/$name.h"
done
"${CXX:-g++}" -std=c++17 -Wall -Wextra -g -O1 -no-pie -fsanitize=address,undefined \
    -fno-sanitize-recover=all -I"$tmp" -I. -I../src -include mocks.h \
    ../src/audio.cpp ../src/display.cpp ../src/buttons.cpp ../src/stations.cpp ../src/webserver.cpp regression.cpp -o "$tmp/check"
"$tmp/check" "$@"

cat > "$tmp/pgmspace.h" <<'HEADER'
#include <stdint.h>
#include <string.h>
#define PROGMEM
#define PSTR(x) x
HEADER
mad=../src/libmad
"${CC:-gcc}" -std=gnu11 -O2 -g -no-pie -fsanitize=address -fwrapv -fno-strict-aliasing \
    -I"$tmp" -I../src -I"$mad" decoder.c "$mad"/bit.c "$mad"/frame.c "$mad"/huffman.c \
    "$mad"/layer3.c "$mad"/stream.c "$mad"/synth.c -o "$tmp/decoder"
"$tmp/decoder"
