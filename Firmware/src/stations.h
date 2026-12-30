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

#pragma once

#include <Arduino.h>
#include "equalizer.h"

constexpr size_t MaxStations = 50;
constexpr size_t MaxName = 64;
constexpr size_t MaxUrl = 384;
constexpr size_t MaxLine = MaxName + MaxUrl + 2;
/// Display name and MP3 stream URL of the selected station.
struct Station {
    char name[MaxName + 1];
    char url[MaxUrl + 1];
};

extern Station station;
extern uint8_t stationCount, stationNumber;
extern bool english, showTitles;
bool setShowTitles(bool enabled);
/// Two bits per pin (D3, D5, D6, D7), low bits first. Actions are
/// 0 previous, 1 next, 2 louder, 3 quieter.
constexpr uint8_t DefaultButtons = 0 | (3 << 2) | (2 << 4) | (1 << 6);
extern uint8_t buttonMap;
bool validButtonMap(uint8_t map);
bool setButtonMap(uint8_t map);
extern bool storageOK;
enum class ListState { Normal, Backup, Damaged };
extern ListState listState;
size_t stationListSize();
bool readStations(size_t offset, char *out, size_t count);
void stationsBegin();

/// Save a pending station selection after three seconds without a change.
void stationsLoop();

/// Select the previous (-1) or next (+1) station, wrapping around the list.
void changeStation(int direction);

/// Persist the language selection. Return false if the write fails.
bool setLanguage(bool en);

/// Byte offsets and URL hashes for a validated TSV station list.
struct ListIndex {
    uint16_t offset[MaxStations];
    uint32_t key[MaxStations];
    uint8_t count;

    /// Validate and index one TSV row. Return false for an invalid row or a full list.
    bool add(size_t position, const char *line);
};

/// Stream TSV into the inactive slot. Publish only after a complete readback.
struct StationUpload {
    ListIndex index;
    uint32_t base, generation, size, written, checked, crc, readback;
    uint32_t partial;
    bool begin(size_t length);
    bool append(const char *data, size_t length);
    bool verifyStep(char *scratch, size_t room);
    bool commit();
};
