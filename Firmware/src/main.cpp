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
#include "memory_monitor.h"
#include "buttons.h"
#include "display.h"
#include "network.h"
#include "stations.h"
#include "webserver.h"

#include "playback_mode.h"

namespace {
void measureLoop(uint32_t begin) {
    static uint32_t window = begin, active;
    // Includes interrupts and blocking calls inside loop(), excludes time
    // returned to the SDK between iterations.
    const uint32_t end = micros();
    active += end - begin;
    recordLoopTime(end - begin);
    if (end - window >= 1000000) {
        measurements.loopPct = uint64_t(active) * 100 / (end - window);
        active = 0;
        window = end;
    }
}
} // namespace

#if RADIO_AUDIO_ONLY
#ifdef RADIO_FLASH_TEST
#include "../test/flash_check.h"
#endif

void setup() {
    Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);
#ifdef RADIO_FLASH_TEST
    flashTestBegin();
#endif
    const StartMode mode = buttonsBegin();
    stationsBegin();
#ifdef RADIO_TEST_URL
    // Volatile test source. Never save the address or change the station list.
    static_assert(sizeof(RADIO_TEST_URL) <= sizeof(station.url), "Test URL too long");
    strcpy(station.url, RADIO_TEST_URL);
    stationNumber = 1;
    muted = true;
#endif
    radioReport(PSTR("audio only storage=%u station=%u\n"), storageOK, stationNumber);
    networkBegin(mode);
}

void loop() {
    const uint32_t begin = micros();
#ifndef RADIO_TEST_URL
    buttonsLoop();
#endif
    const uint32_t wifiStart = micros();
    wifiLoop();
    measurements.wifiMaxUs = std::max<uint32_t>(measurements.wifiMaxUs, micros() - wifiStart);
    audioLoop();
    const uint32_t webStart = micros();
    webserverLoop();
    measurements.webMaxUs = std::max<uint32_t>(measurements.webMaxUs, micros() - webStart);
#ifndef RADIO_TEST_URL
    stationsLoop(); // Do not save the temporary test stream as a station.
#endif
    reportPlayback();
    monitorMemory();
#ifdef RADIO_FLASH_TEST
    flashTestStep();
#endif
    measureLoop(begin);
}
#else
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
bool testToneMode;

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
    if (playback == Playback::Playing || playback == Playback::Buffering) {
        timing[index].record(micros() - start, budget);
    }
}

/// Report playback diagnostics and one task's timing when serial space is available.
void report() {
    static uint32_t last, uptime, remainder;
    static uint8_t index;
    if (millis() - last < 5000 || Serial.availableForWrite() < 96) {
        return;
    }
    static uint32_t minHeap = UINT32_MAX, minBlock = UINT32_MAX, minStack = UINT32_MAX;
    uint32_t heap, block;
    uint8_t fragmentation;
    ESP.getHeapStats(&heap, &block, &fragmentation);
    minHeap = std::min(minHeap, heap);
    minBlock = std::min(minBlock, block);
    minStack = std::min(minStack, ESP.getFreeContStack());
    const uint32_t now = millis();
    remainder += now - last;
    uptime += remainder / 1000;
    remainder %= 1000;
    last = now;
    if (index == 6) {
        radioReport(PSTR("block=%u frag=%u minHeap=%u minBlock=%u minStack=%u\n"), block,
                        fragmentation, minHeap, minBlock, minStack);
    } else if (index == 7) {
        radioReport(PSTR("up=%u wifiDrops=%u retries=%u errors=%u dns=%u connect=%u last="),
                        uptime, wifiDrops, audioStats.retries, audioStats.decodeErrors,
                        audioStats.dnsMs, audioStats.connectMs);
        Serial.println(audioStats.lastError ? audioStats.lastError : F("none"));
    } else {
        radioReport(PSTR("heap=%u gap=%u ring=%u empty=%u task%u=%u/%u\n"), heap, gap, lowWater,
                        underruns, index, timing[index].maximum, timing[index].exceeded);
    }
    index = (index + 1) % 8;
}
} // namespace

/// Initialize serial diagnostics, buttons, station storage, OLED and Wi-Fi.
void setup() {
    Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);
    Serial.println(ESP.getResetReason());
    Serial.println(ESP.getResetInfo());
    StartMode mode = buttonsBegin();
    displayBegin();
    if (mode == StartMode::TestTone) {
        testToneMode = true;
        displayMessage(F("I2S Test"), F("1 kHz  -20 dBFS"), F("48 kHz  L + R"), F("Play/Pause  Mute"));
        if (!testToneBegin()) {
            displayMessage(F("I2S Test"), F("I2S init error"));
            Serial.println(F("I2S init error"));
        }
        return;
    }
    stationsBegin();
    if (!storageOK) {
        displayMessage(F("Storage error"), F("Flash-Fehler"));
        delay(4000);
    }
    networkBegin(mode);
}

/// Run each cooperative task with audio serviced between tasks.
void loop() {
    if (testToneMode) {
        testToneLoop();
        buttonsLoop();
        monitorMemory();
        return;
    }
    const uint32_t begin = micros();
    step(1, buttonsLoop, 100);
    step(2, displayLoop, 2000);
    step(3, webserverLoop, 2000);
    step(4, wifiLoop, 100);
    step(5, stationsLoop, 2000);
    measurements.displayMaxUs = timing[2].maximum;
    measurements.webMaxUs = timing[3].maximum;
    measurements.wifiMaxUs = timing[4].maximum;
    report();
    monitorMemory();
    measureLoop(begin);
}
#endif
