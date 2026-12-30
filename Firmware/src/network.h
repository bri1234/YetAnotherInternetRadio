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

#include "buttons.h"
#include <stdint.h>
#include <time.h>
extern uint32_t wifiDrops;

/// Connected networks use levels 1..9, with 5 dB between steps.
inline unsigned wifiLevel(bool connected, int dbm) {
    if (!connected || dbm <= -95 || dbm >= 0) return 0;
    if (dbm < -90) return 1;
    return dbm >= -50 ? 9 : 1 + (dbm + 90) / 5;
}
/// Configure station mode and connect using saved credentials or the setup portal.
void networkBegin(StartMode mode);

/// Maintain Wi-Fi, mDNS and the web server as the local IP address changes.
void wifiLoop();

/// Return whether Wi-Fi is connected and an IP address has been registered.
bool networkReady();

/// UTC Unix time, or zero before the first SNTP synchronization.
time_t radioTime();
