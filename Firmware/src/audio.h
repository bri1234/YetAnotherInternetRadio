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

/// Stream states exposed to the display and scheduler.
enum class Playback {
    Idle,
    Connecting,
    Buffering,
    Playing,
    Retry,
    Memory,
    SecureError
};

extern Playback playback;
extern bool muted;
extern char title[161];
extern uint32_t underruns;
extern size_t lowWater;
/// Stop the current stream so the next audio pass opens the selected station.
void audioSelect();

/// Advance connection, buffering, decoding and I²S output by one pass.
void audioLoop();
