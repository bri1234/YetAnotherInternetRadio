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

#include "stations.h"
#include "playback_mode.h"
#include "audio.h"

Station station{};
uint8_t stationCount, stationNumber;
bool english, storageOK;
ListState listState;
constexpr const char *BackupPath = "/stations.bak";

const char *activeListPath() {
    return listState == ListState::Backup ? BackupPath : ListPath;
}

namespace {
uint16_t offsets[MaxStations];
bool validLine(const char *line);
uint32_t lastSaved;
bool dirty;
uint32_t changedAt;

/// Hash a stream URL so the selection survives a change in list order.
uint32_t identity(const char *url) {
    if (!*url) {
        return 0;
    }
    uint32_t hash = 2166136261U;
    while (*url) {
        hash = (hash ^ uint8_t(*url++)) * 16777619U;
    }
    return hash;
}

/// Write a preference to a temporary file before renaming it into place.
bool replaceFile(const char *path, const uint8_t *bytes, size_t count) {
    File file = LittleFS.open("/prefs.tmp", "w");
    if (!file || file.write(bytes, count) != count) {
        return false;
    }
    file.close();
    return LittleFS.rename("/prefs.tmp", path);
}

/// Read and validate one newline-terminated TSV row into a MaxLine-byte buffer.
bool readLine(File &file, char *line) {
    size_t n = 0;
    while (n < MaxLine) {
        int c = file.read();
        if (c < 0 || !c) {
            return false;
        }
        if (c == '\n') {
            line[n] = 0;
            return validLine(line);
        }
        line[n++] = c;
    }
    return false;
}

/// Load a one-based station number (zero clears it) and restart audio if the URL changed.
bool selectNumber(uint8_t n) {
    char line[MaxLine] = {};
    if (n) {
        File f = LittleFS.open(activeListPath(), "r");
        if (!f || !f.seek(offsets[n - 1]) || !readLine(f, line)) {
            return false;
        }
    }
    char *url = strchr(line, '\t');
    if (url) {
        *url++ = 0;
    } else {
        url = line;
    }
    bool different = strcmp(station.url, url) != 0;
    strcpy(station.name, line);
    strcpy(station.url, url);
    stationNumber = n;
    dirty = identity(url) != lastSaved;
    changedAt = millis();
    if (different) {
        audioSelect();
    }
    return true;
}

/// Publish new row offsets and select the preferred URL hash or the first station.
bool applyIndex(const ListIndex &index, uint32_t preferred) {
    stationCount = index.count;
    uint8_t number = stationCount ? 1 : 0;
    for (uint8_t i = 0; i < stationCount; ++i) {
        offsets[i] = index.offset[i];
        if (index.key[i] == preferred) {
            number = i + 1;
        }
    }
    return selectNumber(number);
}

/// Check the TSV field lengths, control characters and HTTP(S) URL prefix.
bool validLine(const char *line) {
    const char *tab = strchr(line, '\t');
    if (!tab || tab == line || size_t(tab - line) > MaxName) {
        return false;
    }
    for (auto p = line; p < tab; ++p) {
        if (uint8_t(*p) < 32) {
            return false;
        }
    }
    auto url = tab + 1;
    if (strlen(url) > MaxUrl) {
        return false;
    }
    for (auto p = url; *p; ++p) {
        if (uint8_t(*p) <= 32 || *p == 127) {
            return false;
        }
    }
    auto host = !strncmp(url, "http://", 7)    ? url + 7
                : !strncmp(url, "https://", 8) ? url + 8
                                               : nullptr;
    return host && *host && *host != '/' && *host != ':' && *host != '?';
}

} // namespace

bool ListIndex::add(size_t position, const char *line) {
    if (count >= MaxStations || !validLine(line)) {
        return false;
    }
    offset[count] = position;
    key[count] = identity(strchr(line, '\t') + 1);
    ++count;
    return true;
}

static bool loadList(const char *path, ListState state, uint32_t preferred) {
    ListIndex index{};
    File f = LittleFS.open(path, "r");
    if (!f || f.size() > MaxStations * MaxLine) {
        return false;
    }
    while (f.position() < f.size()) {
        char line[MaxLine];
        size_t pos = f.position();
        if (!readLine(f, line) || !index.add(pos, line)) {
            return false;
        }
        yield();
    }
    f.close();
    listState = state;
    return applyIndex(index, preferred);
}

static void restoreList(uint32_t preferred) {
    if (loadList(ListPath, ListState::Normal, preferred) ||
        loadList(BackupPath, ListState::Backup, preferred)) {
        return;
    }
    listState = LittleFS.exists(ListPath) || LittleFS.exists(BackupPath) ? ListState::Damaged
                                                                         : ListState::Normal;
    stationCount = 0;
    selectNumber(0);
    dirty = false;
}

void stationsBegin(void (*onFormat)()) {
    storageOK = false;
    if (!LittleFS.setConfig(LittleFSConfig(false))) {
        return;
    }
    // Disable the core's first-failure format and retry transient mount errors.
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        if (attempt) {
            delay(500);
        }
        if (LittleFS.begin()) {
            storageOK = true;
            break;
        }
    }
    if (!storageOK) {
#if RADIO_AUDIO_ONLY
        return; // Never format station storage during a playback test.
#endif
        if (onFormat) {
            onFormat();
        }
        if (!LittleFS.format() || !LittleFS.begin()) {
            return;
        }
        storageOK = true;
    }
    File f = LittleFS.open("/lang", "r");
    english = f && f.read() == 'e';
    f.close();
    f = LittleFS.open("/last", "r");
    if (f && f.size() == sizeof(lastSaved)) {
        f.read(reinterpret_cast<uint8_t *>(&lastSaved), sizeof(lastSaved));
    }
    f.close();
    restoreList(lastSaved);
}

bool installStations(const ListIndex &index) {
    const uint32_t preferred = identity(station.url);
    // Rotate only a known good primary. Keep the backup usable across power loss.
    if (listState == ListState::Normal && LittleFS.exists(ListPath)) {
        if (!LittleFS.rename(ListPath, BackupPath)) {
            return false;
        }
        listState = ListState::Backup;
    }
    if (!LittleFS.rename(UploadPath, ListPath)) {
        return false;
    }
    listState = ListState::Normal;
    if (!applyIndex(index, preferred)) {
        restoreList(preferred);
        return false;
    }
    return true;
}

bool setLanguage(bool en) {
    if (en == english) {
        return true;
    }
    const uint8_t code = en ? 'e' : 'd';
    if (!replaceFile("/lang", &code, 1)) {
        return false;
    }
    english = en;
    return true;
}

void changeStation(int direction) {
    if (stationCount > 1) {
        selectNumber(1 + (stationNumber - 1 + direction + stationCount) % stationCount);
    }
}

void stationsLoop() {
    // Coalesce rapid button presses into a single flash write.
    if (!dirty || millis() - changedAt < 3000) {
        return;
    }
    uint32_t key = identity(station.url);
    if (replaceFile("/last", reinterpret_cast<uint8_t *>(&key), sizeof(key))) {
        lastSaved = key;
        dirty = false;
    }
    changedAt = millis();
}
