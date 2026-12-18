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
#include "audio.h"
#include "buttons.h"
#include "display.h"
#include "network.h"
#include "stations.h"
#include "webserver.h"

namespace {
/// Worst-case runtime and deadline overruns for a scheduler task.
struct Timing {
    uint32_t maximum = 0, exceeded = 0;

    /// Record a runtime in microseconds. A zero budget disables overrun counting.
    void record(uint32_t duration, uint32_t budget) {
        maximum = std::max(maximum, duration);
        if (budget && duration > budget) {
            ++exceeded;
        }
    }
};
Timing timing[6];
uint32_t lastAudio, gap;

/// Run the audio task and track the longest gap between playback passes.
void serviceAudio() {
    uint32_t start = micros();
    if (lastAudio && playback == Playback::Playing) {
        gap = std::max(gap, start - lastAudio);
    }
    audioLoop();
    lastAudio = playback == Playback::Playing ? start : 0;
    if (lastAudio) {
        timing[0].record(micros() - start, 0);
    }
}

/// Service audio before running and timing one background task.
void step(uint8_t index, void (*run)(), uint32_t budget) {
    serviceAudio();
    uint32_t start = micros();
    run();
    if (playback == Playback::Playing) {
        timing[index].record(micros() - start, budget);
    }
}

/// Report playback diagnostics and one task's timing when serial space is available.
void report() {
    static uint32_t last;
    static uint8_t index;
    if (millis() - last < 5000 || Serial.availableForWrite() < 96) {
        return;
    }
    last = millis();
    Serial.printf_P(PSTR("heap=%u gap=%u ring=%u empty=%u task%u=%u/%u\n"), ESP.getFreeHeap(), gap,
                    lowWater, underruns, index, timing[index].maximum, timing[index].exceeded);
    index = (index + 1) % 6;
}
} // namespace

/// Initialize serial diagnostics, buttons, station storage, OLED and Wi-Fi.
void setup() {
    Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);
    StartMode mode = buttonsBegin();
    stationsBegin();
    displayBegin();
    networkBegin(mode);
}

/// Run each cooperative task with audio serviced between tasks.
void loop() {
    step(1, buttonsLoop, 100);
    step(2, displayLoop, 2000);
    step(3, webserverLoop, 2000);
    step(4, wifiLoop, 100);
    step(5, stationsLoop, 2000);
    report();
}
