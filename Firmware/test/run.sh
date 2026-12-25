#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/libmad"
for name in Arduino LittleFS ESP8266WiFi AudioOutputI2S core_esp8266_i2s mmu_iram radio_frame libmad/config libmad/mad page; do
    touch "$tmp/$name.h"
done
"${CXX:-g++}" -std=c++17 -Wall -Wextra -g -O1 -no-pie -fsanitize=address,undefined \
    -fno-sanitize-recover=all -I"$tmp" -I. -I../src -include mocks.h \
    ../src/audio.cpp ../src/buttons.cpp ../src/stations.cpp ../src/webserver.cpp regression.cpp -o "$tmp/check"
"$tmp/check"
