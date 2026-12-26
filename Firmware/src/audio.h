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
#include "playback_mode.h"

/// Stream states exposed to the display and scheduler.
enum class Playback {
    Idle,
    Connecting,
    Buffering,
    Playing,
    TestLeft,
    TestRight,
    TestMp3,
    Retry,
    Memory,
    SecureError
};

extern Playback playback;
extern bool muted;
extern char title[161];
extern uint32_t underruns;
// The full UI reserves additional RAM for the OLED and synthesis filter.
constexpr size_t StreamBufferBytes = RADIO_AUDIO_ONLY ? 16384 : 8192;
extern size_t lowWater;
struct AudioStats {
    uint32_t retries, decodeErrors, dnsMs, connectMs;
    const __FlashStringHelper *lastError;
};
extern AudioStats audioStats;

/// Cumulative measurements from MP3 playback, sampled by GET /diagnose.
struct AudioMeasurements {
    uint32_t rate, frames, pairs, syncSkips, lastMadError;
    uint32_t maxDecodeUs, maxBlockGapUs, dmaLow, dmaAfterDecode;
    uint32_t delta, swappedDelta, loopPct;
    uint32_t wifiMaxUs, displayMaxUs, webMaxUs, tcpMaxUs;
};
extern AudioMeasurements measurements;
int describeStream(char *dest, size_t capacity, unsigned part);
/// Stop the current stream so the next audio pass opens the selected station.
void audioSelect();

/// Advance connection, buffering, decoding and I²S output by one pass.
void audioLoop();

/// Emit alternating network and decoder statistics without waiting for the UART.
void reportPlayback();

/// Start the standalone I²S output test at the MDR JUMP sample rate.
bool testToneBegin();

/// Feed the sine wave to the same stereo output used by the decoder.
void testToneLoop();

/// Play direct channel tones or a local MP3 through the normal decoder.
bool startChannelTest(Playback channel);

inline bool channelTestActive() {
    return playback == Playback::TestLeft || playback == Playback::TestRight ||
           playback == Playback::TestMp3;
}

enum class StreamTest : uint8_t { Off, Network, Standard, Small, Yield };
StreamTest activeStreamTest();
bool startStreamTest(StreamTest mode);
int describeTest(char *dest, size_t capacity, unsigned index);
void recordLoopTime(uint32_t duration);
