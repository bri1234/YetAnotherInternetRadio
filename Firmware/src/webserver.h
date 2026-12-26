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

#include <stdint.h>

// Used only before playback, sharing the upload index's storage.
struct WifiSetup {
    enum State : uint8_t { Idle, Scan, Scanning, Ready, Pending, Connecting, Failed, Saved };
    char networks[7][33];
    char ssid[33], password[65];
    uint8_t count;
    State state;
};

/// The editor and the setup portal never listen at the same time.
bool webBegin(uint32_t address = 0);
WifiSetup *webBeginSetup(uint32_t address);
void webEnd();
void webserverLoop();
