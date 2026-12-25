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
#include <LittleFS.h>

constexpr size_t MaxStations = 50;
constexpr size_t MaxName = 64;
constexpr size_t MaxUrl = 384;
constexpr size_t MaxLine = MaxName + MaxUrl + 2;
constexpr const char *ListPath = "/stations.tsv";
constexpr const char *UploadPath = "/incoming.tmp";

/// Display name and MP3 stream URL of the selected station.
struct Station {
    char name[MaxName + 1];
    char url[MaxUrl + 1];
};

extern Station station;
extern uint8_t stationCount, stationNumber;
extern bool english;
extern bool storageOK;
enum class ListState { Normal, Backup, Damaged };
extern ListState listState;
const char *activeListPath();

/// Mount LittleFS and restore the language, station list and last selection.
void stationsBegin(void (*onFormat)() = nullptr);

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

/// Install the validated upload and preserve the selected URL when possible.
bool installStations(const ListIndex &index);
