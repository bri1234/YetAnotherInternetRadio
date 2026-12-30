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

#include <ESP8266WiFi.h>
#include "display.h"
#include "ssd1315.h"
#include "audio.h"
#include "network.h"
#include "stations.h"
#include "memory_monitor.h"

#define TR(de, en) (english ? F(en) : F(de))

namespace {
bool present, address;
uint32_t shownAt, refreshAt;
uint8_t cells[4][21]; // Six text groups or seven clock groups.
uint8_t dirty[8];     // One bit per group on each 8-pixel page.

// Consume one UTF-8 character. Unsupported glyphs occupy one cell.
uint8_t nextGlyph(const char *&s) {
    const uint8_t c = *s++;
    if (c >= ' ' && c <= '~') return c;
    if (c == 0xc3 && (uint8_t(*s) & 0xc0) == 0x80) {
        switch (uint8_t(*s++)) {
        case 0x84: return 127; // Ä
        case 0x96: return 128; // Ö
        case 0x9c: return 129; // Ü
        case 0xa4: return 130; // ä
        case 0xb6: return 131; // ö
        case 0xbc: return 132; // ü
        case 0x9f: return 133; // ß
        }
    }
    while ((uint8_t(*s) & 0xc0) == 0x80) ++s;
    return '?';
}

void cell(unsigned row, unsigned x, uint8_t c) {
    if (cells[row][x] == c) return;
    cells[row][x] = c;
    dirty[row * 2] |= 1U << (x / 3);
    dirty[row * 2 + 1] |= 1U << (x / 3);
}

// The two layouts use different group widths. Repaint the full row on a switch.
void layout(unsigned row, bool clock) {
    if ((cells[row][0] == ssd1315::ClockGlyph) != clock)
        dirty[row * 2] = dirty[row * 2 + 1] = clock ? 0x7f : 0x3f;
}

void largeClock(const char *text) {
    for (unsigned row = 2; row < 4; ++row) {
        layout(row, true);
        for (unsigned group = 0; group < 7; ++group) {
            cell(row, 3 * group, ssd1315::ClockGlyph);
            cell(row, 3 * group + 1, group && group < 6 ? text[group - 1] : ' ');
            cell(row, 3 * group + 2, ' ');
        }
    }
}

void line(unsigned row, const char *text, const char *end = nullptr, int level = -1) {
    layout(row, false);
    for (unsigned x = 0; x < 18; ++x) {
        uint8_t c = ' ';
        if (level >= 0 && x >= 16) c = x == 16 ? 'W' : '0' + level;
        else if (text && text != end && *text) c = nextGlyph(text);
        cell(row, x, c);
    }
}

// Retry a failed transfer on the next pass. A missing panel must not stall audio.
bool flushOne() {
    static uint8_t failures;
    for (unsigned page = 0; page < 8; ++page) {
        if (!dirty[page]) continue;
        const unsigned group = __builtin_ctz(dirty[page]);
        if (ssd1315::write(page, group, &cells[page / 2][group * 3])) {
            dirty[page] &= ~(1U << group);
            failures = 0;
        } else if (++failures >= 3) {
            present = false;
            radioReport(PSTR("oled write failed\n"));
        }
        return true;
    }
    return false;
}

/// Choose the localized status label for storage, Wi-Fi or playback.
const __FlashStringHelper *label() {
    switch (activeStreamTest()) {
    case StreamTest::Network: return TR("Empfangstest", "Network test");
    case StreamTest::Standard: return F("I2S 6 KiB");
    case StreamTest::Small: return F("I2S 4 KiB");
    case StreamTest::Yield: return TR("WLAN-Pausen", "Wi-Fi yield");
    default: break;
    }
    if (playback == Playback::TestMp3) {
        return F("MP3 1 kHz");
    }
    if (playback == Playback::TestLeft) {
        return TR("Test links", "Test left");
    }
    if (playback == Playback::TestRight) {
        return TR("Test rechts", "Test right");
    }
    if (!storageOK) {
        return TR("Flash-Fehler", "Storage error");
    }
    if (WiFi.status() != WL_CONNECTED) {
        return TR("WLAN verbinden", "Joining Wi-Fi");
    }
    if (listState == ListState::Damaged) {
        return TR("Liste defekt", "List damaged");
    }
    if (!stationCount) {
        return TR("Sender hinzufügen", "Add stations");
    }
    switch (playback) {
    case Playback::Playing:
        return nullptr;
    case Playback::Buffering:
        return TR("Laden", "Buffering");
    case Playback::Retry:
        return TR("Neuer Versuch", "Retrying");
    case Playback::Memory:
        return TR("RAM knapp", "Low RAM");
    case Playback::SecureError:
        return TR("HTTPS inaktiv", "HTTPS disabled");
    default:
        return TR("Verbinden", "Connecting");
    }
}

void redraw(uint32_t now) {
    if (now - shownAt >= 4500) address = false;
    const bool online = networkReady();
    const bool showIP = !channelTestActive() && online && (address || !stationCount);
    char status[32];
    static char clockText[6] = "--:--";
    static time_t lastMinute;
    const time_t seconds = radioTime();
    if (seconds / 60 != lastMinute) {
        struct tm local;
        if (seconds && localtime_r(&seconds, &local))
            snprintf_P(clockText, sizeof(clockText), PSTR("%02d:%02d"), local.tm_hour, local.tm_min);
        else
            strcpy_P(clockText, PSTR("--:--"));
        lastMinute = seconds / 60;
    }
    static uint32_t sampled;
    static int level = -1;
    if (!online || level < 0 || now - sampled >= 1000) {
        level = online ? wifiLevel(true, WiFi.RSSI()) : 0;
        sampled = online ? now : now - 1000;
    }
    const auto *state = showIP && stationCount ? TR("Verbunden", "Connected") : label();
    if (showIP) {
        strcpy_P(status, reinterpret_cast<PGM_P>(state));
        line(0, status, nullptr, level);
        const auto ip = WiFi.localIP();
        char buffer[16];
        strcpy_P(buffer, PSTR("radio.local"));
        line(1, buffer);
        snprintf_P(buffer, sizeof(buffer), PSTR("%u.%u.%u.%u"), ip[0], ip[1], ip[2], ip[3]);
        line(2, buffer);
        line(3, nullptr);
    } else {
        line(0, station.name);
        // Keep the clock centered and the WLAN level at the right edge.
        if (muted || !volumeLevel())
            strcpy_P(status, reinterpret_cast<PGM_P>(TR("Stumm", "Muted")));
        else
            snprintf_P(status, sizeof(status), PSTR("%d dB"), volumeLevel() - MaxVolume);
        if (showTitles) {
            const size_t n = strlen(status);
            memset(status + n, ' ', 8 - n);
            strcpy(status + 8, clockText);
        }
        line(1, status, nullptr, level);
        if (state) {
            strcpy_P(status, reinterpret_cast<PGM_P>(state));
            line(2, status);
            line(3, nullptr);
            return;
        }
        if (!showTitles) {
            largeClock(clockText);
            return;
        }
        const char *split = strstr(title, " - ");
        line(2, title, split);
        line(3, split ? split + 3 : nullptr);
    }
}
} // namespace

void displayBegin() {
    const uint8_t panel = ssd1315::begin();
    present = panel != 0;
    memset(cells, ' ', sizeof(cells));
    radioReport(PSTR("oled addr=0x%02x\n"), panel);
}

void displaySetup(const char *code) {
    if (!present) return;
    if (code) {
        char buffer[22];
        strcpy_P(buffer, reinterpret_cast<PGM_P>(TR("WLAN einrichten", "Wi-Fi setup")));
        line(0, buffer);
        strcpy_P(buffer, PSTR("Radio-Setup"));
        line(1, buffer);
        line(2, code);
        strcpy_P(buffer, PSTR("http://192.168.4.1"));
        line(3, buffer);
    } else {
        for (unsigned row = 0; row < 4; ++row) line(row, nullptr);
    }
    // The setup portal runs before audio. Erase the key before leaving it.
    while (present && flushOne()) yield();
}

void displayAddress() {
    shownAt = millis();
    address = true;
}

void displayLoop() {
    if (!present || flushOne()) return;
    const uint32_t now = millis();
    if (now - refreshAt < 150) return;
    refreshAt = now;
    redraw(now);
}
