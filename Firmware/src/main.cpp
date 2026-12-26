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

// Preserve the task numbers used by the serial diagnostics.
enum class Task : uint8_t { Audio, Buttons, Display, Web, Wifi, Stations };

#if RADIO_SCHEDULER_TEST
#include "../test/scheduler_check.h"
#endif

namespace {
// Keep the three maxima used by /diagnose in normal builds.
template<Task task, void (*run)()>
inline void runTask() {
    constexpr bool track = task == Task::Wifi || task == Task::Web || task == Task::Display;
    if constexpr (track || RADIO_SCHEDULER_TEST) {
        const uint32_t start = micros();
        run();
        const uint32_t elapsed = micros() - start;
        if constexpr (track) {
            auto &maximum = task == Task::Wifi ? measurements.wifiMaxUs :
                            task == Task::Web ? measurements.webMaxUs : measurements.displayMaxUs;
            maximum = std::max(maximum, elapsed);
        }
#if RADIO_SCHEDULER_TEST
        recordTask(task, start, elapsed);
#endif
    } else {
        run();
    }
}

#if !RADIO_AUDIO_ONLY
// The full UI services audio before every background task.
template<Task task, void (*run)()>
void step() {
    runTask<Task::Audio, audioLoop>();
    runTask<task, run>();
}
#endif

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

#else
/// Initialize serial diagnostics, buttons, station storage, OLED and Wi-Fi.
void setup() {
    Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);
    Serial.println(ESP.getResetReason());
    Serial.println(ESP.getResetInfo());
    const StartMode mode = buttonsBegin();
    displayBegin();
    stationsBegin();
    if (!storageOK) {
        displayMessage(F("Storage error"), F("Flash-Fehler"));
        delay(4000);
    }
    networkBegin(mode);
}

#endif

void loop() {
    const uint32_t begin = micros();
#if RADIO_AUDIO_ONLY
#ifndef RADIO_TEST_URL
    runTask<Task::Buttons, buttonsLoop>();
#endif
    runTask<Task::Wifi, wifiLoop>();
    runTask<Task::Audio, audioLoop>();
    runTask<Task::Web, webserverLoop>();
#ifndef RADIO_TEST_URL
    runTask<Task::Stations, stationsLoop>(); // Never persist the temporary test stream.
#endif
#else
    step<Task::Buttons, buttonsLoop>();
    step<Task::Display, displayLoop>();
    step<Task::Web, webserverLoop>();
    step<Task::Wifi, wifiLoop>();
    step<Task::Stations, stationsLoop>();
#endif
#if RADIO_SCHEDULER_TEST
    reportScheduler();
#endif
    reportPlayback();
    monitorMemory();
#if RADIO_AUDIO_ONLY && defined(RADIO_FLASH_TEST)
    flashTestStep();
#endif
    measureLoop(begin);
}
