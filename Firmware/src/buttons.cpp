// Yet Another Internet Radio
// Copyright (C) 2026 Torsten Brischalle
// Date: 2026-12-18
// SPDX-License-Identifier: GPL-3.0-only
//
// This program is free software. You can redistribute it and/or modify
// it under the terms of the GNU General Public License, version 3,
// as published by the Free Software Foundation.
//
// This program is distributed in the hope that it will be useful, but
// WITHOUT ANY WARRANTY, including the implied warranties of MERCHANTABILITY
// or FITNESS FOR A PARTICULAR PURPOSE. See LICENSE for the full text.

#include <Arduino.h>
#include "buttons.h"
#include "stations.h"
#include "audio.h"

namespace {
/// Return the pressed buttons as a bit mask in Prev, Next, Play/Pause order.
uint8_t readKeys() {
    return (!digitalRead(D5)) | (!digitalRead(D6) << 1) | (!digitalRead(D7) << 2);
}
} // namespace

StartMode buttonsBegin() {
    for (auto pin : {D5, D6, D7}) {
        pinMode(pin, INPUT_PULLUP);
    }
    delay(30);
    uint8_t keys = readKeys();
    if (keys == 3) {
        return StartMode::Portal;
    }
    if (keys == 2) {
        return StartMode::TestTone;
    }
    return StartMode::Normal;
}

void buttonsLoop() {
    static uint32_t last, changed;
    static uint8_t raw = 255, stable = 255;
    static bool armed;
    uint32_t now = millis();
    if (now - last < 10) {
        return;
    }
    last = now;
    uint8_t value = readKeys();
    if (value != raw) {
        raw = value;
        changed = now;
    }
    if (raw == stable || now - changed < 30) {
        return;
    }
    stable = raw;
    if (!stable) {
        armed = true;
        return;
    }
    if (!armed) {
        return;
    }
    armed = false;
    if (stable == 1 || stable == 2) {
        changeStation(stable == 1 ? -1 : 1);
    }
    if (stable == 4) {
        if (channelTestActive() || activeStreamTest() != StreamTest::Off) {
            return audioSelect();
        }
        muted = !muted;
    }
}
