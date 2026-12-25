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

#include "playback_mode.h"
#if !RADIO_AUDIO_ONLY
#include <U8g2lib.h>
#include <Wire.h>
#include <ESP8266WiFi.h>
#include "display.h"
#include "audio.h"
#include "network.h"

namespace {
U8G2_SSD1315_128X64_NONAME_F_HW_I2C oled(U8G2_R0, U8X8_PIN_NONE, D1, D2);
bool present;
uint32_t shownAt, refreshAt, previous;
bool address;
uint8_t tile = 64;

/// Draw up to 21 characters without splitting a UTF-8 sequence.
void drawLine(uint8_t baseline, const char *text, unsigned limit = 21) {
    char visible[21 * 4 + 1];
    size_t bytes = 0;
    for (unsigned count = 0; count < limit && text[bytes]; ++count) {
        ++bytes;
        while ((uint8_t(text[bytes]) & 0xc0) == 0x80) {
            ++bytes;
        }
        if (bytes >= sizeof(visible)) {
            return;
        }
    }
    memcpy(visible, text, bytes);
    visible[bytes] = 0;
    oled.drawUTF8(1, baseline, visible);
}

void drawSignal(int level) {
    const char signal[] = {'W', char('0' + level), 0};
    oled.drawUTF8(115, 12, signal);
}

/// Compose the four display rows in the OLED framebuffer.
void lines(const char *a, const char *b, const char *c, const char *d, int level = -1) {
    oled.clearBuffer();
    drawLine(12, a, level < 0 ? 21 : 19);
    if (level >= 0) {
        drawSignal(level);
    }
    drawLine(29, b);
    drawLine(45, c);
    drawLine(60, d);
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
        return muted ? TR("Stumm", "Muted") : F("Live");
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

/// Rebuild the framebuffer when the address or playback screen changes.
void redraw() {
    if (address && millis() - shownAt >= 4500) {
        address = false;
    }
    const bool showIP = !channelTestActive() && WiFi.status() == WL_CONNECTED &&
                        (address || !stationCount);
    char status[48], ip[18];
    IPAddress local = WiFi.localIP();
    snprintf_P(ip, sizeof(ip), PSTR("%u.%u.%u.%u"), local[0], local[1], local[2], local[3]);
    const auto *state = showIP && stationCount ? TR("Verbunden", "Connected") : label();
    int prefix = 0;
    if (!showIP && stationNumber) {
        prefix =
            snprintf_P(status, sizeof(status), PSTR("%02u/%02u "), stationNumber, stationCount);
    }
    strncpy_P(status + prefix, reinterpret_cast<PGM_P>(state), sizeof(status) - prefix - 1);
    status[sizeof(status) - 1] = 0;
    static uint32_t sampled;
    static int level = -1;
    if (level < 0 || millis() - sampled >= 1000) {
        level = wifiLevel(WiFi.status() == WL_CONNECTED, WiFi.RSSI());
        sampled = millis();
    }
    static int displayed = -1;
    uint32_t hash = showIP;
    for (const char *s : {status, station.name, title, ip}) {
        while (*s) {
            hash = hash * 33U + uint8_t(*s++);
        }
    }
    if (hash == previous) {
        if (displayed != level) {
            // Only the two top-right tiles in each of the first two rows changed.
            oled.setDrawColor(0);
            oled.drawBox(115, 0, 13, 16);
            oled.setDrawColor(1);
            drawSignal(level);
            oled.updateDisplayArea(14, 0, 2, 2);
            displayed = level;
        }
        return;
    }
    displayed = level;
    previous = hash;
    if (showIP) {
        lines(status, "radio.local", ip, "", level);
    } else {
        char artist[sizeof(title)];
        strlcpy(artist, title, sizeof(artist));
        char *song = strstr(artist, " - ");
        if (song) {
            *song = 0;
            song += 3;
        }
        lines(status, station.name, artist, song ? song : "", level);
    }
    tile = 0;
}
} // namespace

void displayBegin() {
    Wire.begin(D2, D1);
    Wire.setClock(200000);
    for (uint8_t addr : {0x3c, 0x3d}) {
        Wire.beginTransmission(addr);
        if (Wire.endTransmission() != 0) {
            continue;
        }
        oled.setI2CAddress(addr << 1);
        oled.setBusClock(200000);
        oled.begin();
        oled.setFont(u8g2_font_6x12_tf);
        present = true;
        break;
    }
}

void displayMessage(const String &a, const String &b, const String &c, const String &d) {
    if (!present) {
        return;
    }
    lines(a.c_str(), b.c_str(), c.c_str(), d.c_str());
    oled.sendBuffer(); // Only during setup, before audio starts.
}

void displayAddress() {
    shownAt = millis();
    address = true;
    previous = 0;
}

void displayLoop() {
    if (!present) {
        return;
    }
    if (tile < 64) {
        oled.updateDisplayArea(2 * (tile % 8), tile / 8, 2, 1);
        ++tile;
    } else if (millis() - refreshAt >= 150) {
        refreshAt = millis();
        redraw();
    }
}

#endif
