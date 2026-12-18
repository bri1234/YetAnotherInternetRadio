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
/// Configure station mode and connect using saved credentials, WPS or the setup portal.
void networkBegin(StartMode mode);

/// Maintain Wi-Fi, mDNS and the web server as the local IP address changes.
void wifiLoop();

/// Return whether Wi-Fi is connected and an IP address has been registered.
bool networkReady();
