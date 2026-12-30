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
#include "audio.h"

Station station{};
uint8_t stationCount, stationNumber;
bool english, storageOK, showTitles;
constexpr uint32_t TitlesBit = 1U << 25;
Equalizer equalizer{};
uint8_t buttonMap = DefaultButtons;

bool validButtonMap(uint8_t map) {
    unsigned seen = 0;
    for (unsigned i = 0; i < 8; i += 2) seen |= 1U << ((map >> i) & 3);
    return seen == 15;
}

ListState listState;
namespace {
// 4 MiB NodeMCU, eagle.flash.4m2m.ld. Keep the sketch, OTA, EEPROM and SDK sectors clear.
constexpr uint32_t Sector = 4096, Slot = 6 * Sector, Base = 0x210000;
constexpr uint32_t Prefs = Base + 2 * Slot;
constexpr uint32_t Magic = 0x31524159; // YAR1, little endian
struct Header { uint32_t magic, generation, length, crc; };
struct Preference { uint32_t generation, key, settings, crc; };
static_assert(sizeof(Header) == 16 && sizeof(Preference) == 16);
static_assert(MaxLine * MaxStations + sizeof(Header) <= Slot);
static_assert(Base >= 0x200000 && Prefs + 2 * Sector <= 0x3fa000);
uint32_t activeBase, activeGeneration, length, prefAddress, prefGeneration;

// CRC-32/ISO-HDLC. Store the complemented result, compatible with zlib.crc32.
uint32_t update(uint32_t crc, const void *data, size_t n) {
    auto p = static_cast<const uint8_t *>(data);
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; ++i)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0U);
    }
    return crc;
}

bool newer(uint32_t a, uint32_t b) {
    return int32_t(a - b) > 0;
}

bool readBytes(uint32_t address, void *out, size_t n) {
    auto dst = static_cast<uint8_t *>(out);
    unsigned skip = address & 3;
    if (skip) {
        uint32_t word;
        if (!ESP.flashRead(address - skip, &word, 4)) return false;
        size_t first = std::min(n, size_t(4 - skip));
        memcpy(dst, reinterpret_cast<uint8_t *>(&word) + skip, first);
        dst += first;
        address += first;
        n -= first;
    }
    return !n || ESP.flashRead(address, dst, n);
}

template<class T> bool writeRecord(uint32_t address, const T &value) {
    T check;
    return ESP.flashWrite(address, reinterpret_cast<const uint32_t *>(&value), sizeof(T)) &&
           readBytes(address, &check, sizeof(T)) && !memcmp(&value, &check, sizeof(T));
}

uint16_t offsets[MaxStations];
bool validLine(const char *line);
uint32_t lastSaved;
bool dirty;
uint16_t savedEq;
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

// Append one record per change. Erase only the other sector when rotating.
bool loadPreferences() {
    prefAddress = prefGeneration = lastSaved = 0;
    equalizer = {};
    english = showTitles = false;
    buttonMap = DefaultButtons;
    for (uint32_t addr = Prefs; addr < Prefs + 2 * Sector; addr += sizeof(Preference)) {
        Preference record;
        if (!readBytes(addr, &record, sizeof(record))) return false;
        Equalizer eq;
        if (!eq.unpack((record.settings & ~TitlesBit) >> 9)) continue;
        uint8_t map = record.settings >> 1;
        if ((!map || validButtonMap(map)) && record.crc == ~update(~0U, &record, 12) &&
            (!prefAddress || newer(record.generation, prefGeneration))) {
            prefAddress = addr;
            prefGeneration = record.generation;
            lastSaved = record.key;
            equalizer = eq;
            english = record.settings & 1;
            showTitles = record.settings & TitlesBit;
            buttonMap = map ? map : DefaultButtons;
        }
    }
    return true;
}

bool savePreferences(uint32_t key, bool en, uint8_t map, bool titles) {
    uint32_t addr = prefAddress ? prefAddress + sizeof(Preference) : Prefs;
    while (addr % Sector) {
        Preference probe;
        if (!readBytes(addr, &probe, sizeof(probe))) return false;
        if ((probe.generation & probe.key & probe.settings & probe.crc) == ~0U) break;
        addr += sizeof(probe);  // skip a torn write
    }
    if (addr == Prefs + 2 * Sector) addr = Prefs;
    if (addr % Sector == 0 && !ESP.flashEraseSector(addr / Sector)) return false;
    uint32_t settings = en | (uint32_t(equalizer.pack()) << 9);
    if (titles) settings |= TitlesBit;
    if (map != DefaultButtons) settings |= uint32_t(map) << 1;
    Preference record{prefGeneration + 1, key, settings, 0};
    record.crc = ~update(~0U, &record, 12);
    if (!writeRecord(addr, record)) return false;
    savedEq = equalizer.pack();
    prefAddress = addr;
    prefGeneration = record.generation;
    return true;
}

size_t readRow(uint32_t base, size_t pos, size_t total, char *line) {
    if (pos >= total) return 0;
    size_t n = std::min(MaxLine, total - pos);
    if (!readBytes(base + sizeof(Header) + pos, line, n)) return 0;
    for (size_t i = 0; i < n && line[i]; ++i) {
        if (line[i] == '\n') {
            line[i] = 0;
            return i + 1;
        }
    }
    return 0;
}

/// Load a one-based station number (zero clears it) and restart audio if the URL changed.
bool selectNumber(uint8_t n) {
    char line[MaxLine] = {};
    if (n && (!readRow(activeBase, offsets[n - 1], length, line) || !validLine(line)))
        return false;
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

size_t stationListSize() { return length; }

bool readStations(size_t pos, char *out, size_t count) {
    return pos <= length && count <= length - pos &&
           readBytes(activeBase + sizeof(Header) + pos, out, count);
}

static bool loadList(uint32_t base, const Header &h) {
    if (h.magic != Magic || h.length > MaxStations * MaxLine) return false;
    ListIndex index{};
    uint32_t crc = update(~0U, &h, 12);
    for (size_t pos = 0; pos < h.length;) {
        char line[MaxLine];
        size_t n = readRow(base, pos, h.length, line);
        if (!n || !index.add(pos, line)) return false;
        line[n - 1] = '\n';
        crc = update(crc, line, n);
        pos += n;
        yield();
    }
    if (~crc != h.crc) return false;
    activeBase = base;
    length = h.length;
    activeGeneration = h.generation;
    return applyIndex(index, lastSaved);
}

void stationsBegin() {
    storageOK = false;
    activeBase = length = activeGeneration = 0;
    listState = ListState::Normal;
    Header h[2];
    if (ESP.getFlashChipRealSize() < 0x400000 || !loadPreferences() ||
        !readBytes(Base, &h[0], sizeof(Header))) return;
    if (!readBytes(Base + Slot, &h[1], sizeof(Header))) return;
    savedEq = equalizer.pack();
    subbandFilter.configure(equalizer);
    storageOK = true;
    unsigned first = h[1].magic == Magic &&
                     (h[0].magic != Magic || newer(h[1].generation, h[0].generation));
    if (loadList(Base + first * Slot, h[first])) return;
    if (loadList(Base + (1 - first) * Slot, h[1 - first])) {
        listState = ListState::Backup;
        return;
    }
    if (h[0].magic != ~0U || h[1].magic != ~0U) listState = ListState::Damaged;
    activeBase = length = activeGeneration = stationCount = 0;
    selectNumber(0);
    dirty = false;
}

bool StationUpload::begin(size_t n) {
    if (!storageOK || n > MaxStations * MaxLine) return false;
    index.count = written = checked = 0;
    size = n;
    base = activeBase == Base ? Base + Slot : Base;
    generation = activeGeneration + 1;
    Header h{Magic, generation, size, 0};
    crc = readback = update(~0U, &h, 12);
    partial = ~0U;
    return ESP.flashEraseSector(base / Sector);
}

// A row may straddle a sector. Carry up to three bytes into the next row.
bool StationUpload::append(const char *data, size_t n) {
    if (!n || n > MaxLine || n > size - written) return false;
    alignas(4) uint8_t buf[MaxLine + 6];
    size_t tail = written & 3;
    memcpy(buf, &partial, tail);
    memcpy(buf + tail, data, n);
    uint32_t address = base + sizeof(Header) + written - tail;
    crc = update(crc, data, n);
    written += n;
    size_t bytes = (tail + n) & ~size_t(3);
    partial = ~0U;
    memcpy(&partial, buf + bytes, written & 3);
    if (written == size && (written & 3)) {
        memcpy(buf + bytes, &partial, 4);
        bytes += 4;
    }
    size_t boundary = (address + Sector - 1) & ~(Sector - 1);
    if (address + bytes > boundary && !ESP.flashEraseSector(boundary / Sector)) return false;
    return !bytes || ESP.flashWrite(address, buf, bytes);
}

bool StationUpload::verifyStep(char *scratch, size_t room) {
    size_t n = std::min(room, size_t(size - checked));
    if (!readBytes(base + sizeof(Header) + checked, scratch, n)) return false;
    readback = update(readback, scratch, n);
    checked += n;
    return true;
}

bool StationUpload::commit() {
    if (written != size || checked != size || readback != crc) return false;
    Header h{Magic, generation, size, ~crc};
    if (!writeRecord(base, h)) return false;
    activeBase = base;
    activeGeneration = generation;
    length = size;
    listState = ListState::Normal;
    return applyIndex(index, identity(station.url));
}

bool setButtonMap(uint8_t map) {
    if (map == buttonMap) return true;
    if (!validButtonMap(map) || !storageOK || !savePreferences(lastSaved, english, map, showTitles)) return false;
    buttonMap = map;
    return true;
}

bool setShowTitles(bool enabled) {
    if (enabled == showTitles) return true;
    if (!storageOK || !savePreferences(lastSaved, english, buttonMap, enabled)) return false;
    showTitles = enabled;
    // ICY is negotiated at connection time. Tests reconnect on completion.
    if (stationCount && !channelTestActive() && activeStreamTest() == StreamTest::Off)
        audioSelect();
    return true;
}

bool setLanguage(bool en) {
    if (en == english) {
        return true;
    }
    if (!storageOK || !savePreferences(lastSaved, en, buttonMap, showTitles)) return false;
    english = en;
    return true;
}

void changeStation(int direction) {
    if (stationCount > 1) {
        selectNumber(1 + (stationNumber - 1 + direction + stationCount) % stationCount);
    }
}

void setEqualizer(Equalizer value) {
    if (value.pack() == equalizer.pack()) return;
    equalizer = value;
    subbandFilter.configure(value);
    changedAt = millis();
}

void stationsLoop() {
    // Coalesce rapid button presses into a single flash write.
    if (!storageOK || (!dirty && savedEq == equalizer.pack()) || millis() - changedAt < 3000) {
        return;
    }
    uint32_t key = dirty ? identity(station.url) : lastSaved;
    if (savePreferences(key, english, buttonMap, showTitles)) {
        lastSaved = key;
        dirty = false;
    }
    changedAt = millis();
}
