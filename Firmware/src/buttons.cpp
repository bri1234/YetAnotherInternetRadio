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
constexpr uint8_t pins[] = {D3, D5, D6, D7};

/// Return the pressed buttons as a bit mask in Prev, Next, louder, quieter order.
uint8_t readKeys(uint8_t map) {
    uint8_t keys = 0;
    for (auto pin : pins) {
        if (!digitalRead(pin)) keys |= 1 << (map & 3);
        map >>= 2;
    }
    return keys;
}
} // namespace

StartMode buttonsBegin() {
    for (auto pin : pins) {
        pinMode(pin, INPUT_PULLUP);
    }
    delay(30);
    // The setup shortcut is independent of playback assignments.
    if (!digitalRead(D5) && !digitalRead(D6) && digitalRead(D3) && digitalRead(D7)) {
        return StartMode::Portal;
    }
    return StartMode::Normal;
}

void buttonsLoop() {
    static uint32_t last, changed;
    static uint8_t raw = 255, stable = 255;
    static bool armed, repeated;
    static int direction;
    static uint32_t repeatAt;
    uint32_t now = millis();
    if (now - last < 10) {
        return;
    }
    last = now;
    static uint8_t activeMap = DefaultButtons;
    // Finish any held gesture with its original assignment.
    if (!raw && !stable) activeMap = buttonMap;
    uint8_t value = readKeys(activeMap);
    if (value != raw) {
        raw = value;
        changed = now;
    }
    if (now - changed < 30) return;
    if (raw == stable) {
        if (direction && int32_t(now - repeatAt) >= 0) {
            repeated = true;
            muted = false;
            adjustVolume(direction);
            repeatAt = now + 120;
        }
        return;
    }
    stable = raw;
    // Commit a tap on release so the two volume keys can form a mute chord.
    if (direction && !repeated) {
        if (!stable) {
            muted = false;
            adjustVolume(direction);
        } else if (stable == 12) {
            muted = !muted;
        }
    }
    direction = 0;
    if (!stable) {
        armed = true;
        return;
    }
    if (!armed) return;
    armed = false;
    if (stable == 1 || stable == 2) {
        changeStation(stable == 1 ? -1 : 1);
    } else if (stable == 4 || stable == 8 || stable == 12) {
        if (channelTestActive() || activeStreamTest() != StreamTest::Off) {
            return audioSelect();
        }
        if (stable == 12) {
            muted = !muted;
            return;
        }
        repeated = false;
        direction = stable == 4 ? 1 : -1;
        repeatAt = now + 450;
    }
}
